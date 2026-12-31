#include "Dialogs.h"

#include "Theme.h"

#include <XvPixel/XvRender.h>

#include <QCloseEvent>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QDir>
#include <QDoubleSpinBox>
#include <QEventLoop>
#include <QFileDialog>
#include <QFileInfo>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QProgressBar>
#include <QPushButton>
#include <QSet>
#include <QSlider>
#include <QSpinBox>
#include <QStorageInfo>
#include <QStyle>
#include <QTimer>
#include <QVBoxLayout>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <mutex>
#include <thread>

using namespace xv;

namespace {

class TaskDialog : public QDialog {
public:
    TaskDialog(QWidget *parent, const QString &title, const QString &stopText) : QDialog(parent)
    {
        setWindowTitle(title);
        setMinimumWidth(420);
        text = new QLabel(title);
        bar = new QProgressBar;
        bar->setRange(0, 0);
        bar->setTextVisible(false);
        auto *buttons = new QHBoxLayout;
        buttons->addStretch();
        if (!stopText.isEmpty()) {
            stop = new QPushButton(stopText);
            stop->setEnabled(false);
            buttons->addWidget(stop);
            connect(stop, &QPushButton::clicked, this, [this] { answer = int(XvContinue::Stop); });
        }
        cancel = new QPushButton(tr("Cancel"));
        buttons->addWidget(cancel);
        connect(cancel, &QPushButton::clicked, this, &TaskDialog::reject);
        auto *layout = new QVBoxLayout(this);
        layout->setSpacing(12);
        layout->addWidget(text);
        layout->addWidget(bar);
        layout->addLayout(buttons);
    }
    void reject() override // only asks; the window closes when the work has ended
    {
        answer = int(XvContinue::Cancel);
        cancel->setEnabled(false);
        text->setText(tr("Canceling..."));
    }

    QLabel *text;
    QProgressBar *bar;
    QPushButton *stop = nullptr, *cancel;
    std::atomic<int> answer{int(XvContinue::Yes)};
};

} // namespace

void runTask(QWidget *parent, const QString &title, const QString &stopText, const std::function<void(const XvProgressFunction &)> &work)
{
    TaskDialog dialog(parent, title, stopText);
    dialog.setWindowModality(Qt::WindowModal);
    std::mutex mutex;
    XvProgress progress;
    bool fresh = false;
    QEventLoop loop;
    std::atomic<bool> done{false};
    std::thread thread([&] {
        work([&](const XvProgress &p) {
            const std::lock_guard lock(mutex);
            progress = p;
            fresh = true;
            return XvContinue(dialog.answer.load());
        });
        done = true;
    });
    QTimer poll;
    QObject::connect(&poll, &QTimer::timeout, &dialog, [&] {
        if (done) {
            loop.quit();
            return;
        }
        const std::lock_guard lock(mutex);
        if (!fresh || dialog.answer != int(XvContinue::Yes))
            return;
        fresh = false;
        QString s = QString::fromStdString(progress.text.empty() ? title.toStdString() : progress.text);
        if (progress.frames > 0)
            s += QObject::tr("  -  %1 frames").arg(progress.frames);
        dialog.text->setText(s);
        dialog.bar->setRange(0, progress.part >= 0 ? 1000 : 0);
        if (progress.part >= 0)
            dialog.bar->setValue(int(std::clamp(progress.part, 0.0, 1.0) * 1000));
        if (dialog.stop)
            dialog.stop->setEnabled(progress.frames > 0);
    });
    poll.start(30);
    // Most files are open at once: no window that only flashes
    QTimer::singleShot(400, &dialog, [&] {
        if (!done)
            dialog.open();
    });
    if (parent)
        parent->setEnabled(false);
    loop.exec();
    thread.join();
    if (parent)
        parent->setEnabled(true);
}

namespace {

QDoubleSpinBox *seconds(const QString &special = {})
{
    auto *box = new QDoubleSpinBox;
    box->setRange(0, 1e6);
    box->setDecimals(2);
    box->setSuffix(QObject::tr(" s"));
    box->setSpecialValueText(special);
    return box;
}

QDoubleSpinBox *bytes()
{
    auto *box = new QDoubleSpinBox; // larger than an int
    box->setRange(0, 1e15);
    box->setDecimals(0);
    box->setSuffix(QObject::tr(" bytes"));
    return box;
}

QLabel *hint(const QString &text)
{
    auto *l = new QLabel(text);
    l->setObjectName(QStringLiteral("dim"));
    l->setWordWrap(true);
    return l;
}

void arrange(QFormLayout *form)
{
    form->setHorizontalSpacing(14);
    form->setVerticalSpacing(8);
    form->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
}

} // namespace

// ----- Raw files --------------------------------------------------------------------------------

RawDialog::RawDialog(const QString &path, const XvRawOptions &o, QWidget *parent) : QDialog(parent), m_path(path), m_start(o)
{
    setWindowTitle(tr("Size and format of %1").arg(QFileInfo(path).fileName()));
    const auto pixels = [](int value, int low, const QString &special = {}) {
        auto *box = new QSpinBox;
        box->setRange(low, 65536);
        box->setSpecialValueText(special);
        box->setValue(value);
        return box;
    };
    m_width = pixels(o.width, 1);
    m_height = pixels(o.height, 1);
    m_size = new QComboBox;
    m_size->addItem(tr("Usual sizes..."), QSize());
    for (const auto &[w, h] : {std::pair{176, 144}, {352, 288}, {416, 240}, {640, 360}, {640, 480}, {704, 576}, {720, 480}, {720, 576}, {832, 480}, {854, 480}, {1024, 768},
                               {1280, 720}, {1920, 1080}, {1920, 1088}, {2560, 1440}, {2560, 1600}, {3840, 2160}, {4096, 2160}, {7680, 4320}})
        m_size->addItem(QStringLiteral("%1 x %2").arg(w).arg(h), QSize(w, h));
    m_format = new FormatBox(false);
    m_format->setFormat(o.format);
    m_fps = new QDoubleSpinBox;
    m_fps->setRange(0.001, 1000);
    m_fps->setDecimals(3);
    m_fps->setValue(o.frameRate.value());
    m_offset = bytes();
    m_offset->setValue(double(o.offset));
    m_gap = bytes();
    m_gap->setValue(double(o.gap));
    m_stride = pixels(o.rows.stride, 0, tr("Automatic"));
    m_stride->setToolTip(tr("Bytes from one row of the first plane to the next"));
    m_slice = pixels(o.rows.sliceHeight, 0, tr("Automatic"));
    m_slice->setToolTip(tr("Rows of the first plane in the file, if there are more than those of the picture"));

    auto *fields = new QWidget;
    auto *form = new QFormLayout(fields);
    arrange(form);
    form->setContentsMargins(0, 0, 0, 0);
    form->addRow(tr("Width"), m_width);
    form->addRow(tr("Height"), m_height);
    form->addRow(QString(), m_size);
    form->addRow(tr("Format"), m_format);
    form->addRow(tr("Frames per second"), m_fps);
    form->addRow(hint(tr("For files with additional data:")));
    form->addRow(tr("Header of the file"), m_offset);
    form->addRow(tr("Between frames"), m_gap);
    form->addRow(tr("Bytes per row"), m_stride);
    form->addRow(tr("Rows per plane"), m_slice);
    fields->setFixedWidth(420);

    m_preview = new QLabel;
    m_preview->setFixedSize(560, 340);
    m_preview->setAlignment(Qt::AlignCenter);
    m_preview->setStyleSheet(QStringLiteral("background: #111112; border-radius: 4px;"));
    m_frame = new QSlider(Qt::Horizontal);
    m_status = new QLabel;
    m_status->setWordWrap(true);
    m_status->setMinimumHeight(36);
    auto *right = new QVBoxLayout;
    right->addWidget(m_preview);
    right->addWidget(m_frame);
    right->addWidget(m_status);
    right->addStretch();
    auto *top = new QHBoxLayout;
    top->setSpacing(18);
    top->addWidget(fields, 0, Qt::AlignTop);
    top->addLayout(right);
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Open | QDialogButtonBox::Cancel);
    m_open = buttons->button(QDialogButtonBox::Open);
    m_open->setObjectName(QStringLiteral("primary"));
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(16, 16, 16, 16);
    layout->addLayout(top);
    layout->addWidget(buttons);
    connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    for (QSpinBox *box : {m_width, m_height, m_stride, m_slice})
        connect(box, &QSpinBox::valueChanged, this, &RawDialog::refresh);
    for (QDoubleSpinBox *box : {m_fps, m_offset, m_gap})
        connect(box, &QDoubleSpinBox::valueChanged, this, &RawDialog::refresh);
    connect(m_format, &FormatBox::formatChanged, this, &RawDialog::refresh);
    connect(m_frame, &QSlider::valueChanged, this, &RawDialog::refresh);
    connect(m_size, &QComboBox::activated, this, [this] {
        const QSize s = m_size->currentData().toSize();
        m_size->setCurrentIndex(0);
        if (s.isValid()) {
            m_width->setValue(s.width());
            m_height->setValue(s.height());
        }
    });
    refresh();
}

XvRawOptions RawDialog::options() const
{
    XvRawOptions o = m_start;
    o.width = m_width->value();
    o.height = m_height->value();
    o.format = m_format->format();
    if (std::fabs(m_fps->value() - o.frameRate.value()) > 0.0006)
        o.frameRate = xvFrameRate(m_fps->value());
    o.offset = int64_t(m_offset->value());
    o.gap = int64_t(m_gap->value());
    o.rows.stride = m_stride->value();
    o.rows.sliceHeight = m_slice->value();
    if (m_format->isFullRange())
        o.color.range = XvRange::Full;
    return o;
}

void RawDialog::refresh()
{
    std::string error;
    const auto source = xvOpenRaw(m_path.toStdString(), options(), error);
    m_open->setEnabled(source != nullptr);
    m_status->setObjectName(source && source->info().note.empty() ? QStringLiteral("dim") : QStringLiteral("warning"));
    m_status->style()->unpolish(m_status);
    m_status->style()->polish(m_status);
    if (!source) {
        m_status->setText(QString::fromStdString(error));
        m_preview->setPixmap({});
        return;
    }
    const XvSourceInfo &info = source->info();
    m_status->setText(tr("%1 frames.").arg(info.frameCount) + QLatin1Char(' ')
                      + (info.color.range == XvRange::Full ? tr("Full range.") + QLatin1Char(' ') : QString()) + QString::fromStdString(info.note));
    {
        const QSignalBlocker block(m_frame);
        m_frame->setRange(0, int(std::min<int64_t>(info.frameCount - 1, 1 << 30)));
    }
    const XvPicture picture = source->read(m_frame->value(), error);
    if (!picture.isValid())
        return;
    const double dpr = devicePixelRatioF(), k = std::min(m_preview->width() * dpr / info.width, m_preview->height() * dpr / info.height);
    QImage image(std::max(1, int(info.width * k)), std::max(1, int(info.height * k)), QImage::Format_RGB32);
    XvRenderer().render(picture, {}, {0, 0, double(info.width), double(info.height)}, image.width(), image.height(), image.bits(), image.bytesPerLine());
    image.setDevicePixelRatio(dpr);
    m_preview->setPixmap(QPixmap::fromImage(image));
}

// ----- libVLC -----------------------------------------------------------------------------------

VlcDialog::VlcDialog(QWidget *parent) : QDialog(parent)
{
    setWindowTitle(tr("Import with libVLC"));
    setMinimumWidth(560);
    m_location = new QLineEdit;
    m_location->setPlaceholderText(tr("File, folder or address"));
    auto *file = new QPushButton(tr("File...")), *folder = new QPushButton(tr("Folder..."));
    connect(file, &QPushButton::clicked, this, [this] {
        if (const QString path = QFileDialog::getOpenFileName(this, tr("Import with libVLC")); !path.isEmpty())
            m_location->setText(QDir::toNativeSeparators(path));
    });
    connect(folder, &QPushButton::clicked, this, [this] {
        if (const QString path = QFileDialog::getExistingDirectory(this, tr("Folder of a disc")); !path.isEmpty())
            m_location->setText(QDir::toNativeSeparators(path));
    });
    auto *line = new QHBoxLayout;
    line->addWidget(m_location, 1);
    line->addWidget(file);
    line->addWidget(folder);
    m_start = seconds(tr("The beginning"));
    m_duration = seconds(tr("Until the end"));
    m_speed = new QComboBox;
    m_speed->addItem(tr("Real time, every frame"), 1.0);
    for (const int x : {2, 4, 8, 16})
        m_speed->addItem(tr("%1 times faster, frames may be missing").arg(x), double(x));
    m_extra = new QLineEdit;
    m_extra->setPlaceholderText(QStringLiteral(":network-caching=3000 :dvdread-angle=1"));
    auto *form = new QFormLayout;
    arrange(form);
    form->addRow(tr("Open"), line);
    form->addRow(QString(), hint(tr("Examples: dvd:///dev/sr0, dvd:///D:/, rtsp://camera/stream, screen://, v4l2:///dev/video0, dshow://")));
    form->addRow(tr("Start at"), m_start);
    form->addRow(tr("Length"), m_duration);
    form->addRow(tr("Speed"), m_speed);
    form->addRow(tr("Options of VLC"), m_extra);
    form->addRow(QString(), hint(tr("libVLC plays the video once and all pictures are stored in a temporary file, so that every frame can be reached "
                                    "afterwards. Files that FFmpeg can read do not need this.")));
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
    QPushButton *import = buttons->button(QDialogButtonBox::Ok);
    import->setText(tr("Import"));
    import->setObjectName(QStringLiteral("primary"));
    import->setEnabled(false);
    connect(m_location, &QLineEdit::textChanged, this, [this, import] { import->setEnabled(!location().isEmpty()); });
    connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(16, 16, 16, 16);
    layout->setSpacing(14);
    layout->addLayout(form);
    layout->addWidget(buttons);
}

QString VlcDialog::location() const { return m_location->text().trimmed(); }

XvVlcOptions VlcDialog::options() const
{
    XvVlcOptions o;
    o.start = m_start->value();
    o.duration = m_duration->value();
    o.speed = m_speed->currentData().toDouble();
    o.extraOptions = m_extra->text().toStdString();
    return o;
}

// ----- Export -----------------------------------------------------------------------------------

ExportDialog::ExportDialog(const XvSourceInfo &info, const XvProcessSettings &settings, const XvColorInfo &color, qint64 current, qint64 first, qint64 last,
                           const QString &directory, QWidget *parent)
    : QDialog(parent), m_info(info), m_settings(settings), m_directory(directory)
{
    m_info.color = color; // with what the user has changed
    setWindowTitle(tr("Export"));
    setMinimumWidth(600);
    const int end = int(std::min<qint64>(info.frameCount - 1, 2147483647));
    const auto frame = [&](qint64 value) {
        auto *box = new QSpinBox;
        box->setRange(0, end);
        box->setValue(int(std::clamp<qint64>(value, 0, end)));
        box->setMinimumWidth(90);
        return box;
    };
    m_first = frame(first);
    m_last = frame(last);
    auto *one = new QPushButton(tr("Current frame")), *marked = new QPushButton(tr("Marked range")), *all = new QPushButton(tr("All"));
    const auto range = [this](qint64 a, qint64 b) {
        m_first->setValue(int(a));
        m_last->setValue(int(b));
    };
    connect(one, &QPushButton::clicked, this, [=] { range(current, current); });
    connect(marked, &QPushButton::clicked, this, [=] { range(first, last); });
    connect(all, &QPushButton::clicked, this, [=] { range(0, end); });
    marked->setEnabled(first > 0 || last < end);
    auto *frames = new QHBoxLayout;
    frames->setSpacing(6);
    frames->addWidget(m_first);
    frames->addWidget(new QLabel(tr("to")));
    frames->addWidget(m_last);
    frames->addSpacing(8);
    frames->addWidget(one);
    frames->addWidget(marked);
    frames->addWidget(all);
    frames->addStretch();

    m_format = new FormatBox(false);
    m_format->setFormat(settings.format);
    m_kind = new QComboBox;
    m_kind->addItem(tr("One file with all frames (.yuv)"), int(XvExportKind::Raw));
    m_kind->addItem(tr("Y4M, with size and format in the file (.y4m)"), int(XvExportKind::Y4m));
    m_kind->addItem(tr("One file per frame (_000001.yuv)"), int(XvExportKind::FilePerFrame));
    m_path = new QLineEdit;
    auto *browse = new QPushButton(tr("Browse..."));
    connect(browse, &QPushButton::clicked, this, [this] {
        const bool y4m = m_kind->currentData().toInt() == int(XvExportKind::Y4m);
        const QString path = QFileDialog::getSaveFileName(this, tr("Export"), m_path->text(), y4m ? tr("Y4M (*.y4m)") : tr("YUV (*.yuv);;All files (*)"), nullptr,
                                                          QFileDialog::DontConfirmOverwrite); // accept() asks
        if (!path.isEmpty()) {
            m_path->setText(QDir::toNativeSeparators(path));
            m_named = true;
        }
    });
    connect(m_path, &QLineEdit::textEdited, this, [this] {
        m_named = true;
        refresh();
    });
    auto *file = new QHBoxLayout;
    file->addWidget(m_path, 1);
    file->addWidget(browse);
    m_summary = new QLabel;
    m_problem = new QLabel;
    m_problem->setObjectName(QStringLiteral("warning"));
    m_problem->setWordWrap(true);

    auto *form = new QFormLayout;
    arrange(form);
    form->addRow(tr("Frames"), frames);
    form->addRow(tr("Format"), m_format);
    form->addRow(tr("Save as"), m_kind);
    form->addRow(tr("File"), file);
    form->addRow(QString(), m_summary);
    form->addRow(QString(), m_problem);
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Save | QDialogButtonBox::Cancel);
    m_export = buttons->button(QDialogButtonBox::Save);
    m_export->setText(tr("Export"));
    m_export->setObjectName(QStringLiteral("primary"));
    connect(buttons, &QDialogButtonBox::accepted, this, &ExportDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(16, 16, 16, 16);
    layout->setSpacing(14);
    layout->addLayout(form);
    layout->addWidget(buttons);
    for (QSpinBox *box : {m_first, m_last})
        connect(box, &QSpinBox::valueChanged, this, &ExportDialog::refresh);
    connect(m_format, &FormatBox::formatChanged, this, &ExportDialog::refresh);
    connect(m_kind, &QComboBox::currentIndexChanged, this, &ExportDialog::refresh);
    refresh();
}

QString ExportDialog::suggestedName() const
{
    const XvExportOptions o = options();
    const XvOutputDescription out = xvDescribeOutput(m_info.width, m_info.height, m_info.color, o.settings);
    QString base = QFileInfo(QString::fromStdString(m_info.path)).completeBaseName();
    // A raw file has these parts in its name already
    const QString old = QString::fromStdString(xvRawNameFor(m_info.width, m_info.height, m_info.frameRate, *m_info.format, m_info.color));
    base.remove(QLatin1Char('_') + old);
    static const QString bad = QStringLiteral("<>:\"/\\|?*");
    for (QChar &c : base)
        if (bad.contains(c) || c < QLatin1Char(' '))
            c = QLatin1Char('_');
    if (base.isEmpty())
        base = QStringLiteral("video");
    QString frames;
    if (o.first == o.last && o.kind != XvExportKind::FilePerFrame)
        frames = QStringLiteral("_frame%1").arg(o.first);
    else if (o.first > 0 || o.last < m_info.frameCount - 1)
        frames = QStringLiteral("_frames%1-%2").arg(o.first).arg(o.last);
    return base + frames + QLatin1Char('_') + QString::fromStdString(xvRawNameFor(out.width, out.height, m_info.frameRate, *o.settings.format, out.color))
        + (o.kind == XvExportKind::Y4m ? QStringLiteral(".y4m") : QStringLiteral(".yuv"));
}

void ExportDialog::refresh()
{
    if (!m_named)
        m_path->setText(QDir::toNativeSeparators(QDir(m_directory).filePath(suggestedName())));
    const XvExportOptions o = options();
    const XvOutputDescription out = xvDescribeOutput(m_info.width, m_info.height, m_info.color, o.settings);
    const quint64 size = xvExportSize(m_info, o);
    const QStorageInfo disk(QFileInfo(m_path->text()).absolutePath());
    m_summary->setText(tr("%n frame(s), %1 x %2, %3, %4", nullptr, int(std::max<int64_t>(o.last - o.first + 1, 0)))
                           .arg(out.width)
                           .arg(out.height)
                           .arg(QString::fromStdString(xvDescribe(out.color)), fileSize(size)));
    QString problem;
    if (o.last < o.first)
        problem = tr("The last frame is before the first one.");
    else if (o.kind == XvExportKind::Y4m && !xvFitsY4m(*o.settings.format))
        problem = tr("Y4M can only store planar formats, for example %1.")
                      .arg(QString::fromStdString(xvPlanarFormat(o.settings.format->log2ChromaW, o.settings.format->log2ChromaH, o.settings.format->hasChroma(), false,
                                                                 o.settings.format->depth)
                                                      ->id));
    else if (m_path->text().trimmed().isEmpty())
        problem = tr("The file needs a name.");
    else if (disk.isValid() && size > quint64(std::max<qint64>(disk.bytesAvailable(), 0)))
        problem = tr("Only %1 are free on this disk.").arg(fileSize(quint64(disk.bytesAvailable())));
    m_problem->setText(problem);
    m_export->setEnabled(problem.isEmpty());
}

XvExportOptions ExportDialog::options() const
{
    XvExportOptions o;
    o.path = QDir::fromNativeSeparators(m_path->text().trimmed()).toStdString();
    o.kind = XvExportKind(m_kind->currentData().toInt());
    o.first = m_first->value();
    o.last = m_last->value();
    o.settings = m_settings;
    o.settings.format = m_format->format();
    if (m_format->isFullRange())
        o.settings.color.range = XvRange::Full;
    o.frameRate = m_info.frameRate;
    return o;
}

void ExportDialog::accept()
{
    const XvExportOptions o = options();
    QStringList existing;
    if (o.kind == XvExportKind::FilePerFrame) {
#ifdef Q_OS_WIN
        const auto key = [](const QString &name) { return name.toCaseFolded(); };
#else
        const auto key = [](const QString &name) { return name; };
#endif
        QSet<QString> there;
        for (const QString &name : QFileInfo(QString::fromStdString(o.path)).absoluteDir().entryList(QDir::Files | QDir::Hidden | QDir::System))
            there.insert(key(name));
        for (int64_t frame = o.first; frame <= o.last && !there.isEmpty(); ++frame)
            if (const QString name = QFileInfo(QString::fromStdString(xvFramePath(o.path, frame))).fileName(); there.contains(key(name)))
                existing << name;
    } else if (QFileInfo::exists(QString::fromStdString(o.path))) {
        existing << QFileInfo(QString::fromStdString(o.path)).fileName();
    }
    const QString question = existing.size() == 1 ? tr("%1 exists already. Replace it?").arg(existing.first())
                                                  : tr("%1 of the files exist already, for example %2. Replace them?").arg(existing.size()).arg(existing.value(0));
    if (!existing.isEmpty() && QMessageBox::question(this, tr("Export"), question) != QMessageBox::Yes)
        return;
    QDialog::accept();
}
