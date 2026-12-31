#include "MainWindow.h"

#include "Canvas.h"
#include "Dialogs.h"
#include "Panel.h"
#include "Theme.h"
#include "Timeline.h"

#include <QActionGroup>
#include <QApplication>
#include <QCloseEvent>
#include <QComboBox>
#include <QDesktopServices>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QMenuBar>
#include <QMessageBox>
#include <QMimeData>
#include <QPushButton>
#include <QSettings>
#include <QSpinBox>
#include <QStatusBar>
#include <QToolButton>
#include <QUrl>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>

using namespace xv;

namespace {

QToolButton *button(QAction *action, const QString &name = {})
{
    auto *b = new QToolButton;
    b->setDefaultAction(action);
    b->setObjectName(name);
    b->setFocusPolicy(Qt::NoFocus);
    if (name.isEmpty())
        b->setIconSize({20, 20});
    else
        b->setToolButtonStyle(Qt::ToolButtonTextOnly);
    return b;
}

} // namespace

MainWindow::MainWindow(QWidget *parent) : QMainWindow(parent), m_player(new Player(this))
{
    setAcceptDrops(true);
    setWindowTitle(QStringLiteral("XvYuvEditor"));
    m_canvas = new Canvas;
    m_canvas->setMessage(tr("Open a video or a YUV file with Ctrl+O, or drop it here"));
    m_panel = new Panel;
    m_timeline = new Timeline;
    buildActions();
    buildLayout();

    connect(m_canvas, &Canvas::viewChanged, m_player, &Player::setView);
    connect(m_canvas, &Canvas::cropEdited, m_panel, &Panel::setCrop);
    connect(m_canvas, &Canvas::hovered, this, &MainWindow::showPixel);
    connect(m_canvas, &Canvas::zoomChanged, this, &MainWindow::updateZoomText);
    connect(m_panel, &Panel::changed, this, &MainWindow::applySettings);
    connect(m_panel, &Panel::cropToggled, this, [this](bool on) { setMode(on ? ViewMode::Source : ViewMode::Result); });
    connect(m_panel, &Panel::rawFormatRequested, this, [this] { askRaw(QString::fromStdString(m_info.path)); });
    connect(m_player, &Player::frameShown, this, &MainWindow::showFrame);
    connect(m_player, &Player::playingChanged, this, [this](bool playing) {
        m_play->setIcon(symbol(playing ? Symbol::Pause : Symbol::Play));
        m_play->setText(playing ? tr("Pause") : tr("Play"));
        if (!playing)
            m_speedText->clear();
    });
    connect(m_player, &Player::measured, this, [this](double fps, int dropped) {
        m_speedText->setText(dropped ? tr("%1 fps shown, %2 frames left out").arg(fps, 0, 'f', 1).arg(dropped) : tr("%1 fps").arg(fps, 0, 'f', 1));
    });
    connect(m_timeline, &Timeline::seekRequested, this, [this](qint64 frame) { m_frame->setValue(int(frame)); });
    connect(m_timeline, &Timeline::rangeEdited, this, &MainWindow::setRange);

    // Enter gives the keyboard back to the picture, so that Space plays and is not typed into a field
    for (QAbstractSpinBox *box : findChildren<QAbstractSpinBox *>())
        connect(box->findChild<QLineEdit *>(), &QLineEdit::returnPressed, m_canvas, [this] { m_canvas->setFocus(); });
    for (FormatBox *box : findChildren<FormatBox *>())
        connect(box, &FormatBox::finished, m_canvas, [this] { m_canvas->setFocus(); }, Qt::QueuedConnection);

    QSettings s;
    resize(1360, 840);
    restoreGeometry(s.value(QStringLiteral("geometry")).toByteArray());
    updateRecent();
    setSource(nullptr);
    m_canvas->setFocus(); // otherwise the first field gets what is typed
}

MainWindow::~MainWindow() = default;

QAction *MainWindow::action(QMenu *menu, const QString &text, const QKeySequence &key, const std::function<void()> &run, bool needsVideo)
{
    auto *a = new QAction(text, this);
    a->setShortcut(key);
    connect(a, &QAction::triggered, this, run);
    if (needsVideo)
        m_videoActions << a;
    menu->addAction(a);
    return a;
}

void MainWindow::buildActions()
{
    QMenu *file = menuBar()->addMenu(tr("&File"));
    action(file, tr("&Open..."), QKeySequence::Open, [this] { askOpen(); }, false)->setIcon(symbol(Symbol::Open));
    action(file, tr("Open as &raw YUV..."), tr("Ctrl+R"), [this] {
        const QString path = QFileDialog::getOpenFileName(this, tr("Open as raw YUV"), QSettings().value(QStringLiteral("openDirectory")).toString());
        if (!path.isEmpty())
            askRaw(path);
    }, false);
    action(file, tr("Import with lib&VLC..."), tr("Ctrl+Shift+O"), [this] { askVlc(); }, false);
    m_recent = file->addMenu(tr("Open re&cent"));
    file->addSeparator();
    action(file, tr("&Export..."), tr("Ctrl+E"), [this] { askExport(); })->setIcon(symbol(Symbol::Export));
    file->addSeparator();
    action(file, tr("&Close video"), QKeySequence::Close, [this] { setSource(nullptr); });
    action(file, tr("&Quit"), QKeySequence::Quit, [this] { close(); }, false);

    QMenu *edit = menuBar()->addMenu(tr("&Edit"));
    action(edit, tr("Mark &start of the range"), tr("I"), [this] { setRange(m_frame->value(), std::max<qint64>(m_last, m_frame->value())); })->setIcon(symbol(Symbol::MarkIn));
    action(edit, tr("Mark &end of the range"), tr("O"), [this] { setRange(std::min<qint64>(m_first, m_frame->value()), m_frame->value()); })->setIcon(symbol(Symbol::MarkOut));
    action(edit, tr("&Remove the marks"), tr("X"), [this] { setRange(0, m_info.frameCount - 1); });
    edit->addSeparator();
    action(edit, tr("Reset a&ll settings"), tr("Ctrl+0"), [this] { m_panel->reset(); });

    QMenu *play = menuBar()->addMenu(tr("&Playback"));
    m_play = action(play, tr("Play"), Qt::Key_Space, [this] { m_player->isPlaying() ? m_player->pause() : m_player->play(); });
    m_play->setIcon(symbol(Symbol::Play));
    action(play, tr("Next frame"), Qt::Key_Right, [this] { step(1); })->setIcon(symbol(Symbol::Forward));
    action(play, tr("Previous frame"), Qt::Key_Left, [this] { step(-1); })->setIcon(symbol(Symbol::Back));
    action(play, tr("10 frames forward"), tr("Shift+Right"), [this] { step(10); });
    action(play, tr("10 frames back"), tr("Shift+Left"), [this] { step(-10); });
    action(play, tr("First frame"), Qt::Key_Home, [this] { step(-(qint64(1) << 40)); })->setIcon(symbol(Symbol::Start));
    action(play, tr("Last frame"), Qt::Key_End, [this] { step(qint64(1) << 40); })->setIcon(symbol(Symbol::End));
    play->addSeparator();
    m_loop = action(play, tr("Repeat the range"), tr("L"), [this] { m_player->setLoop(m_loop->isChecked()); }, false);
    m_loop->setCheckable(true);
    m_loop->setIcon(symbol(Symbol::Loop));
    QAction *every = action(play, tr("Show every frame, even if it gets slow"), {}, [] {}, false);
    every->setCheckable(true);
    connect(every, &QAction::toggled, this, [this](bool on) { m_player->setDropping(!on); });
    QMenu *speed = play->addMenu(tr("Speed"));
    auto *speeds = new QActionGroup(this);
    for (const double v : {0.1, 0.25, 0.5, 1.0, 2.0, 4.0}) {
        QAction *a = action(speed, tr("%1 x").arg(v), {}, [this, v] { m_player->setSpeed(v); }, false);
        a->setCheckable(true);
        a->setChecked(v == 1);
        speeds->addAction(a);
    }

    QMenu *view = menuBar()->addMenu(tr("&View"));
    auto *modes = new QActionGroup(this);
    const std::tuple<QString, QKeySequence, ViewMode> modeList[] = {
        {tr("Source"), tr("F1"), ViewMode::Source}, {tr("Split"), tr("F2"), ViewMode::Split}, {tr("Result"), tr("F3"), ViewMode::Result}};
    for (int i = 0; i < 3; ++i) {
        const auto &[text, key, mode] = modeList[i];
        m_modes[i] = action(view, text, key, [this, mode = mode] { setMode(mode); });
        m_modes[i]->setCheckable(true);
        modes->addAction(m_modes[i]);
    }
    m_modes[2]->setChecked(true);
    view->addSeparator();
    auto *channels = new QActionGroup(this);
    const std::tuple<QString, QKeySequence, XvChannel> channelList[] = {{tr("Colour"), tr("C"), XvChannel::Color}, {tr("Y"), tr("Y"), XvChannel::Y},
                                                                         {tr("U"), tr("U"), XvChannel::U}, {tr("V"), tr("V"), XvChannel::V},
                                                                         {tr("Alpha"), tr("A"), XvChannel::Alpha}};
    for (int i = 0; i < 5; ++i) {
        const auto &[text, key, channel] = channelList[i];
        m_channels[i] = action(view, text, key, [this, channel = channel] {
            XvRenderSettings r = m_canvas->render();
            r.channel = channel;
            m_canvas->setRender(r);
        });
        m_channels[i]->setCheckable(true);
        channels->addAction(m_channels[i]);
    }
    m_channels[0]->setChecked(true);
    view->addSeparator();
    m_tonemap = action(view, tr("Show HDR with tone mapping"), tr("H"), [this] { applySettings(); }, false);
    m_tonemap->setCheckable(true);
    m_tonemap->setChecked(true);
    view->addSeparator();
    action(view, tr("Fit into the window"), tr("F"), [this] { m_canvas->setZoom(0); })->setIcon(symbol(Symbol::Fit));
    action(view, tr("Original size"), tr("1"), [this] { m_canvas->setZoom(1); });
    action(view, tr("Larger"), QKeySequence::ZoomIn, [this] { m_canvas->zoomBy(1.5); });
    action(view, tr("Smaller"), QKeySequence::ZoomOut, [this] { m_canvas->zoomBy(1 / 1.5); });
    action(view, tr("Values of the pixels"), tr("P"), [this] { m_canvas->setZoom(m_canvas->zoom() >= 44 ? 0 : 64 * devicePixelRatioF()); });
    view->addSeparator();
    action(view, tr("Full screen"), Qt::Key_F11, [this] { isFullScreen() ? showNormal() : showFullScreen(); }, false);

    QMenu *help = menuBar()->addMenu(tr("&Help"));
    action(help, tr("&About"), {}, [this] {
        QMessageBox::about(this, tr("About XvYuvEditor"),
                           tr("<h3>XvYuvEditor %1</h3><p>Plays, converts and exports YUV video in %2 formats.</p><p>%3, Qt %4</p>")
                               .arg(QApplication::applicationVersion())
                               .arg(xvFormats().size())
                               .arg(QString::fromStdString(xvMediaVersions()), QString::fromLatin1(qVersion())));
    }, false);
}

void MainWindow::buildLayout()
{
    const auto find = [this](const QString &text) {
        for (QAction *a : findChildren<QAction *>())
            if (a->text() == text)
                return a;
        return static_cast<QAction *>(nullptr);
    };

    // Above the picture: what is shown of it
    auto *top = new QWidget;
    auto *bar = new QHBoxLayout(top);
    bar->setContentsMargins(10, 6, 10, 6);
    bar->setSpacing(0);
    for (QAction *a : m_modes)
        bar->addWidget(button(a, QStringLiteral("choice")));
    bar->addSpacing(14);
    for (QAction *a : m_channels)
        bar->addWidget(button(a, QStringLiteral("choice")));
    bar->addStretch();
    m_zoom = new QComboBox;
    m_zoom->setEditable(true);
    m_zoom->setInsertPolicy(QComboBox::NoInsert);
    m_zoom->setFixedWidth(108);
    m_zoom->addItem(tr("Fit"), 0.0);
    for (const int percent : {25, 50, 100, 200, 400, 800, 1600, 6400})
        m_zoom->addItem(QStringLiteral("%1 %").arg(percent), percent / 100.0);
    connect(m_zoom, &QComboBox::activated, this, [this](int i) {
        m_canvas->setZoom(m_zoom->itemData(i).toDouble());
        m_canvas->setFocus();
    });
    connect(m_zoom->lineEdit(), &QLineEdit::returnPressed, this, [this] {
        const double percent = m_zoom->currentText().remove(QLatin1Char('%')).trimmed().toDouble();
        m_canvas->setZoom(percent / 100); // anything else fits into the window
        m_canvas->setFocus();
    });
    bar->addWidget(new QLabel(tr("Zoom")));
    bar->addSpacing(8);
    bar->addWidget(m_zoom);

    // Below: position and playing
    auto *bottom = new QWidget;
    auto *lines = new QVBoxLayout(bottom);
    lines->setContentsMargins(10, 6, 10, 8);
    lines->setSpacing(4);
    lines->addWidget(m_timeline);
    auto *controls = new QHBoxLayout;
    controls->setSpacing(3);
    m_frame = new QSpinBox;
    m_frame->setKeyboardTracking(false);
    m_frame->setMinimumWidth(96);
    m_frame->setToolTip(tr("Number of the frame, from 0"));
    connect(m_frame, &QSpinBox::valueChanged, this, [this](int frame) { m_player->seek(frame); });
    m_time = new QLabel;
    m_time->setObjectName(QStringLiteral("dim"));
    m_range = new QLabel;
    m_range->setObjectName(QStringLiteral("dim"));
    for (const char *name : {"First frame", "Previous frame"})
        controls->addWidget(button(find(tr(name))));
    controls->addWidget(button(m_play));
    for (const char *name : {"Next frame", "Last frame"})
        controls->addWidget(button(find(tr(name))));
    controls->addWidget(button(m_loop));
    controls->addSpacing(8);
    controls->addWidget(m_frame);
    controls->addSpacing(8);
    controls->addWidget(m_time);
    controls->addStretch();
    controls->addWidget(m_range);
    controls->addSpacing(8);
    controls->addWidget(button(find(tr("Mark &start of the range"))));
    controls->addWidget(button(find(tr("Mark &end of the range"))));
    lines->addLayout(controls);

    auto *left = new QWidget;
    auto *column = new QVBoxLayout(left);
    column->setContentsMargins(0, 0, 0, 0);
    column->setSpacing(0);
    column->addWidget(top);
    column->addWidget(m_canvas, 1);
    column->addWidget(bottom);

    auto *right = new QWidget;
    auto *side = new QVBoxLayout(right);
    side->setContentsMargins(0, 0, 0, 0);
    side->setSpacing(0);
    side->addWidget(m_panel, 1);
    QAction *exportAction = find(tr("&Export..."));
    auto *exportButton = new QPushButton(tr("Export..."));
    exportButton->setObjectName(QStringLiteral("primary"));
    exportButton->setMinimumHeight(32);
    exportButton->setToolTip(tr("Ctrl+E"));
    connect(exportButton, &QPushButton::clicked, exportAction, &QAction::trigger);
    connect(exportAction, &QAction::changed, exportButton, [=] { exportButton->setEnabled(exportAction->isEnabled()); });
    auto *foot = new QHBoxLayout;
    foot->setContentsMargins(8, 4, 8, 8);
    foot->addWidget(exportButton);
    side->addLayout(foot);
    right->setFixedWidth(334);

    auto *central = new QWidget;
    auto *all = new QHBoxLayout(central);
    all->setContentsMargins(0, 0, 0, 0);
    all->setSpacing(0);
    all->addWidget(left, 1);
    all->addWidget(right);
    setCentralWidget(central);

    m_pixelText = new QLabel;
    m_speedText = new QLabel;
    statusBar()->setSizeGripEnabled(false);
    statusBar()->addWidget(m_pixelText, 1);
    statusBar()->addPermanentWidget(m_speedText);
    statusBar()->setContentsMargins(6, 0, 6, 0);
}

// ----- Opening ------------------------------------------------------------------------------------

void MainWindow::askOpen()
{
    // The video files, playlists and archives that VLC knows, and what FFmpeg has besides. "All files" is the first
    // choice, because the content decides, not the name.
    const auto patterns = [](const char *extensions) { return QStringLiteral("*.") + QString::fromLatin1(extensions).split(QLatin1Char(' ')).join(QStringLiteral(" *.")); };
    const QString video = patterns("3g2 3gp 3gp2 3gpp 264 265 amv apng asf av1 avc avi avs bik bin crf dav divx drc dv dvr-ms evo f4v flc fli flv gif gvi gxf h261 "
                                   "h263 h264 h265 hevc iso ivf jsv m1v m2t m2ts m2v m4v mjpeg mjpg mk3d mkv mov mp2v mp4 mp4v mpe mpeg mpeg1 mpeg2 mpeg4 mpg "
                                   "mpv2 mts mtv mxf mxg nsv nut nuv obu ogg ogm ogv ogx ps qt rec rm rmvb rpl thp tod tp ts tts txd vc1 vob vp6 vro webm wm "
                                   "wmv wtv xesc y4m"),
                  lists = patterns("asx b4s cue ifo m3u m3u8 mpd pls ram sdp vlc wax wvx xspf 7z gz rar tar tgz xz zip"),
                  raw = patterns("yuv y4m raw nv12 nv21 yuy2 uyvy v210 p010 i420 yv12"),
                  pictures = patterns("bmp dpx exr hdr heic avif j2k jp2 jpeg jpg jxl pbm pcx pgm png pnm ppm psd sgi tga tif tiff webp");
    QSettings s;
    const QString path = QFileDialog::getOpenFileName(this, tr("Open"), s.value(QStringLiteral("openDirectory")).toString(),
                                                      tr("All files (*);;YUV files (%1);;Video files (%2);;Pictures (%3);;Playlists and archives (%4)")
                                                          .arg(raw, video, pictures, lists));
    if (!path.isEmpty())
        openPath(path);
}

void MainWindow::openPath(const QString &path)
{
    if (!xvLooksRaw(path.toStdString()) || path.contains(QStringLiteral("://"))) {
        openMedia(path);
        return;
    }
    // Nothing to ask if the name says everything and the size of the file agrees
    const XvRawGuess guess = xvGuessRaw(path.toStdString());
    if (guess.sizeKnown && guess.formatKnown) {
        std::string error;
        const auto source = xvOpenRaw(path.toStdString(), guess.options, error);
        if (source && source->info().note.empty()) {
            openRaw(path, guess.options);
            return;
        }
    }
    askRaw(path);
}

void MainWindow::askRaw(const QString &path)
{
    const bool same = m_source && m_info.engine == XvEngine::Raw && QString::fromStdString(m_info.path) == path;
    RawDialog dialog(path, same ? m_raw : xvGuessRaw(path.toStdString()).options, this);
    if (dialog.exec() == QDialog::Accepted)
        openRaw(path, dialog.options());
}

bool MainWindow::openRaw(const QString &path, const XvRawOptions &options)
{
    std::string error;
    std::shared_ptr<XvSource> source = xvOpenRaw(path.toStdString(), options, error);
    if (!source) {
        QMessageBox::warning(this, tr("Open"), QString::fromStdString(error));
        return false;
    }
    m_raw = options;
    setSource(std::move(source));
    remember(path);
    return true;
}

bool MainWindow::openMedia(const QString &path)
{
    std::shared_ptr<XvSource> source;
    std::string error;
    runTask(this, tr("Opening %1").arg(QFileInfo(path).fileName()), tr("Use what is there"),
            [&](const XvProgressFunction &progress) { source = xvOpenMedia(path.toStdString(), {}, progress, error); });
    if (!source) {
        if (error != "Canceled") {
            QMessageBox box(QMessageBox::Warning, tr("Open"), tr("%1 cannot be opened.").arg(QFileInfo(path).fileName()), QMessageBox::Ok, this);
            box.setInformativeText(QString::fromStdString(error));
            QPushButton *raw = QFileInfo(path).isFile() ? box.addButton(tr("Open as raw YUV..."), QMessageBox::ActionRole) : nullptr;
            box.exec();
            if (raw && box.clickedButton() == raw)
                askRaw(path);
        }
        return false;
    }
    setSource(std::move(source));
    remember(path);
    return true;
}

void MainWindow::askVlc()
{
    VlcDialog dialog(this);
    if (dialog.exec() != QDialog::Accepted)
        return;
    const QString location = dialog.location();
    const XvVlcOptions options = dialog.options();
    std::shared_ptr<XvSource> source;
    std::string error;
    runTask(this, tr("Importing with libVLC"), tr("Use what is there"),
            [&](const XvProgressFunction &progress) { source = xvOpenVlc(location.toStdString(), options, progress, error); });
    if (source)
        setSource(std::move(source));
    else if (error != "Canceled")
        QMessageBox::warning(this, tr("Import with libVLC"), QString::fromStdString(error));
}

void MainWindow::setSource(std::shared_ptr<XvSource> source)
{
    m_player->setSource(nullptr); // stops playing
    m_canvas->clear();
    const bool sameFile = source && m_source && source->info().path == m_info.path;
    m_source = std::move(source);
    m_info = m_source ? m_source->info() : XvSourceInfo{};
    m_panel->setSource(m_source ? &m_info : nullptr);
    for (QAction *a : m_videoActions)
        a->setEnabled(m_source != nullptr);
    m_channels[4]->setEnabled(m_source && m_info.format && m_info.format->hasAlpha());
    const bool on = m_source != nullptr;
    for (QWidget *w : {static_cast<QWidget *>(m_timeline), static_cast<QWidget *>(m_frame), static_cast<QWidget *>(m_zoom)})
        w->setEnabled(on);
    {
        const QSignalBlocker block(m_frame);
        m_frame->setRange(0, int(std::clamp<int64_t>(m_info.frameCount - 1, 0, 2147483647)));
        if (!sameFile)
            m_frame->setValue(0);
    }
    m_timeline->setCount(m_info.frameCount);
    m_timeline->setFrameRate(std::max(m_info.frameRate.value(), 0.001));
    m_timeline->setFrame(m_frame->value());
    m_time->clear();
    m_pixelText->clear();
    m_speedText->clear();
    setWindowTitle(on ? tr("%1 - XvYuvEditor").arg(QFileInfo(QString::fromStdString(m_info.path)).fileName()) : QStringLiteral("XvYuvEditor"));
    if (!on) {
        setRange(0, 0);
        return;
    }
    m_player->setSource(m_source);
    setRange(0, m_info.frameCount - 1);
    applySettings();
    m_canvas->setZoom(m_canvas->zoom() > 0 && sameFile ? m_canvas->zoom() : 0);
    m_player->seek(m_frame->value());
    m_canvas->setFocus();
}

// ----- Editing ------------------------------------------------------------------------------------

void MainWindow::applySettings()
{
    if (!m_source)
        return;
    const XvProcessSettings s = m_panel->settings();
    const XvColorInfo tags = m_panel->tags(), color = xvOverrideColor(m_info.color, tags);
    const XvOutputDescription out = xvDescribeOutput(m_info.width, m_info.height, color, s);
    m_player->setSettings(s, tags);
    m_canvas->setSizes({m_info.width, m_info.height}, {out.width, out.height});
    m_canvas->setCrop(m_panel->cropEnabled() ? s.crop : XvRect{}, m_panel->cropEnabled(), m_panel->cropGrid());
    XvRenderSettings r = m_canvas->render();
    r.showHdrAsSdr = m_tonemap->isChecked();
    // The preview of HDR uses the same curve, but the peak only belongs to the source
    r.tone.curve = s.tone.curve;
    r.tone.sdrWhite = s.tone.sdrWhite;
    if (!(r == m_canvas->render()))
        m_canvas->setRender(r);
    const bool sourceMode = m_canvas->mode() == ViewMode::Source;
    const bool hdr = sourceMode ? xvResolveColor(color, m_info.width, m_info.height).isHdr() : out.color.isHdr();
    m_canvas->setNote(!hdr ? QString() : r.showHdrAsSdr ? tr("HDR, tone mapped for this monitor") : tr("HDR signal without conversion"));
}

void MainWindow::setMode(ViewMode mode)
{
    m_modes[int(mode)]->setChecked(true);
    m_canvas->setMode(mode);
    applySettings();
    updateZoomText();
}

void MainWindow::setRange(qint64 first, qint64 last)
{
    m_first = first;
    m_last = last;
    m_timeline->setRange(first, last);
    m_player->setRange(first, last);
    const bool marked = m_source && (first > 0 || last < m_info.frameCount - 1);
    m_range->setText(marked ? tr("Range %1 to %2  (%n frame(s))", nullptr, int(last - first + 1)).arg(first).arg(last) : QString());
}

void MainWindow::step(qint64 by)
{
    if (m_player->isPlaying())
        m_player->pause();
    m_frame->setValue(int(std::clamp<qint64>(m_frame->value() + by, 0, m_frame->maximum())));
}

void MainWindow::showFrame()
{
    const ShownFrame &f = m_player->shown();
    if (!m_source)
        return;
    if (f.frameCount > 0 && f.frameCount < m_info.frameCount) { // the end came earlier than expected
        const bool all = m_last == m_info.frameCount - 1;
        m_info.frameCount = f.frameCount;
        const QSignalBlocker block(m_frame);
        m_frame->setMaximum(int(f.frameCount - 1));
        m_timeline->setCount(f.frameCount);
        const qint64 end = m_info.frameCount - 1;
        setRange(std::min(m_first, end), all ? end : std::min(m_last, end));
    }
    if (f.source.isValid()) {
        m_canvas->setFrame(f);
    } else {
        statusBar()->showMessage(f.error, 5000);
        return;
    }
    if (m_player->isPlaying()) { // otherwise the number is ahead of the picture while a key is held down
        const QSignalBlocker block(m_frame);
        m_frame->setValue(int(f.frame));
        m_timeline->setFrame(f.frame);
    } else {
        m_timeline->setFrame(m_frame->value());
    }
    m_time->setText(tr("of %1     %2").arg(m_info.frameCount - 1).arg(timeText(m_source->timeOf(f.frame))));
    showPixel(m_pixel, m_pixelInside);
}

void MainWindow::showPixel(QPoint at, bool inside)
{
    m_pixel = at;
    m_pixelInside = inside;
    const ShownFrame &f = m_player->shown();
    const bool source = m_canvas->mode() == ViewMode::Source;
    const XvPicture &p = source ? f.source : f.result;
    const QSize size = source ? QSize(p.width(), p.height()) : f.whole;
    if (!inside || !p.isValid() || !QRect(QPoint(), size).contains(at)) {
        m_pixelText->clear();
        return;
    }
    QString text = QStringLiteral("x %1  y %2     ").arg(at.x()).arg(at.y());
    const std::optional<QPoint> s = source ? at : f.inResult(at.x(), at.y());
    if (!s) {
        m_pixelText->setText(text + tr("(values when paused)"));
        return;
    }
    text += QStringLiteral("Y %1").arg(p.sample(0, s->x(), s->y()));
    if (p.hasChroma())
        text += QStringLiteral("  U %1  V %2").arg(p.sample(1, s->x(), s->y())).arg(p.sample(2, s->x(), s->y()));
    if (p.hasAlpha())
        text += QStringLiteral("  A %1").arg(p.sample(3, s->x(), s->y()));
    m_pixelText->setText(text + tr("     (%1 bit)").arg(p.depth()));
}

void MainWindow::updateZoomText()
{
    const QString percent = QStringLiteral("%1 %").arg(std::round(m_canvas->effectiveZoom() * 100));
    m_zoom->setEditText(m_canvas->zoom() > 0 ? percent : tr("Fit  (%1)").arg(percent));
}

// ----- Export -------------------------------------------------------------------------------------

void MainWindow::askExport()
{
    if (!m_source)
        return;
    m_player->pause();
    QSettings s;
    const QString usual = QFileInfo(QString::fromStdString(m_info.path)).absolutePath();
    const QString directory = s.value(QStringLiteral("exportDirectory"), QDir(usual).exists() ? usual : QDir::homePath()).toString();
    ExportDialog dialog(m_info, m_panel->settings(), xvOverrideColor(m_info.color, m_panel->tags()), m_frame->value(), m_first, m_last, directory, this);
    if (dialog.exec() != QDialog::Accepted)
        return;
    const XvExportOptions options = dialog.options();
    s.setValue(QStringLiteral("exportDirectory"), QFileInfo(QString::fromStdString(options.path)).absolutePath());
    if (options.settings.format != m_panel->outputFormat())
        m_panel->setOutputFormat(options.settings.format);
    const QString error = exportTo(options);
    if (error.isEmpty()) {
        QMessageBox box(QMessageBox::Information, tr("Export"), tr("The export is finished."), QMessageBox::Ok, this);
        box.setInformativeText(QDir::toNativeSeparators(QString::fromStdString(options.path)));
        QPushButton *show = box.addButton(tr("Show folder"), QMessageBox::ActionRole);
        box.exec();
        if (box.clickedButton() == show)
            QDesktopServices::openUrl(QUrl::fromLocalFile(QFileInfo(QString::fromStdString(options.path)).absolutePath()));
    } else if (error != QStringLiteral("Canceled")) {
        QMessageBox::warning(this, tr("Export"), error);
    }
}

QString MainWindow::exportTo(const XvExportOptions &options)
{
    XvExportResult result;
    XvExportOptions all = options;
    all.tags = m_panel->tags();
    runTask(this, tr("Exporting"), {}, [&](const XvProgressFunction &progress) {
        std::string error;
        const auto source = m_source->clone(error); // the window keeps its own
        if (!source) {
            result.error = error;
            return;
        }
        result = xvExport(*source, all, [&](int64_t done, int64_t total) {
            return progress({"Exporting", double(done) / double(total), done}) == XvContinue::Yes;
        });
    });
    if (result.ok)
        statusBar()->showMessage(tr("%n frame(s) exported, %1", nullptr, int(result.frames)).arg(fileSize(result.bytes)), 15000);
    return QString::fromStdString(result.error);
}

// ----- Window -------------------------------------------------------------------------------------

void MainWindow::remember(const QString &path)
{
    QSettings s;
    QStringList recent = s.value(QStringLiteral("recent")).toStringList();
    recent.removeAll(path);
    recent.prepend(path);
    s.setValue(QStringLiteral("recent"), QStringList(recent.mid(0, 10)));
    if (QFileInfo::exists(path))
        s.setValue(QStringLiteral("openDirectory"), QFileInfo(path).absolutePath());
    updateRecent();
}

void MainWindow::updateRecent()
{
    m_recent->clear();
    for (const QString &path : QSettings().value(QStringLiteral("recent")).toStringList())
        connect(m_recent->addAction(QDir::toNativeSeparators(path)), &QAction::triggered, this, [this, path] { openPath(path); });
    m_recent->setEnabled(!m_recent->isEmpty());
}

void MainWindow::closeEvent(QCloseEvent *e)
{
    if (!isEnabled()) { // a task is running
        e->ignore();
        return;
    }
    QSettings().setValue(QStringLiteral("geometry"), saveGeometry());
    m_player->pause();
    e->accept();
}

void MainWindow::dragEnterEvent(QDragEnterEvent *e)
{
    if (e->mimeData()->hasUrls())
        e->acceptProposedAction();
}

void MainWindow::dropEvent(QDropEvent *e)
{
    const QList<QUrl> urls = e->mimeData()->urls();
    if (urls.isEmpty())
        return;
    const QString path = urls.first().isLocalFile() ? urls.first().toLocalFile() : urls.first().toString();
    // The program that the file comes from waits until this function has returned
    QMetaObject::invokeMethod(this, [this, path] { openPath(path); }, Qt::QueuedConnection);
}
