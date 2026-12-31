#include "Panel.h"

#include "Theme.h"

#include <QButtonGroup>
#include <QCheckBox>
#include <QDoubleSpinBox>
#include <QEvent>
#include <QFileInfo>
#include <QFormLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QPushButton>
#include <QScrollArea>
#include <QSpinBox>
#include <QToolButton>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>

using namespace xv;

namespace {

enum Convert { Keep, Sdr709, Sdr601, Sdr2020, Hdr10, Hlg, Custom };

QFormLayout *formIn(QWidget *parent)
{
    auto *form = new QFormLayout(parent);
    form->setContentsMargins(0, 0, 0, 0);
    form->setHorizontalSpacing(10);
    form->setVerticalSpacing(7);
    form->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
    form->setLabelAlignment(Qt::AlignLeft | Qt::AlignVCenter);
    return form;
}

QSpinBox *number(int low, int high)
{
    auto *box = new QSpinBox;
    box->setRange(low, high);
    box->setKeyboardTracking(false);
    box->setMinimumWidth(62);
    return box;
}

QDoubleSpinBox *nits(double low, double high, const QString &special = {})
{
    auto *box = new QDoubleSpinBox;
    box->setRange(low, high);
    box->setDecimals(0);
    box->setSuffix(QObject::tr(" nits"));
    box->setSpecialValueText(special);
    box->setKeyboardTracking(false);
    return box;
}

QComboBox *narrow()
{
    auto *box = new QComboBox;
    box->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    box->setMinimumContentsLength(8);
    return box;
}

template <class T>
QComboBox *names(std::initializer_list<T> values, const QString &unknown = {})
{
    QComboBox *box = narrow();
    if constexpr (requires { T::Unknown; })
        box->addItem(unknown, int(T::Unknown));
    for (const T v : values)
        box->addItem(QString::fromLatin1(xvName(v)), int(v));
    return box;
}

QComboBox *matrixBox(const QString &unknown)
{
    return names({XvMatrix::BT601, XvMatrix::BT709, XvMatrix::BT2020, XvMatrix::SMPTE240M, XvMatrix::FCC, XvMatrix::YCgCo}, unknown);
}
QComboBox *primariesBox(const QString &unknown)
{
    return names({XvPrimaries::BT709, XvPrimaries::BT601_525, XvPrimaries::BT601_625, XvPrimaries::BT2020, XvPrimaries::DciP3,
                  XvPrimaries::DisplayP3, XvPrimaries::BT470M, XvPrimaries::Film},
                 unknown);
}
QComboBox *transferBox(const QString &unknown)
{
    return names({XvTransfer::BT709, XvTransfer::SRGB, XvTransfer::Gamma22, XvTransfer::Gamma28, XvTransfer::Linear, XvTransfer::PQ, XvTransfer::HLG},
                 unknown);
}

template <class T>
T chosen(const QComboBox *box)
{
    return T(box->currentData().toInt());
}

// A group with a check box whose content is only there when it is on
QGridLayout *foldingGrid(QGroupBox *group)
{
    group->setCheckable(true);
    group->setChecked(false);
    auto *content = new QWidget;
    content->hide();
    auto *layout = new QVBoxLayout(group);
    layout->setContentsMargins(10, 0, 10, 0);
    layout->setSpacing(0);
    layout->addWidget(content);
    QObject::connect(group, &QGroupBox::toggled, content, &QWidget::setVisible);
    auto *grid = new QGridLayout(content);
    grid->setContentsMargins(0, 2, 0, 9);
    return grid;
}

QLabel *dimLabel(const QString &text = {})
{
    auto *l = new QLabel(text);
    l->setObjectName(QStringLiteral("dim"));
    l->setWordWrap(true);
    return l;
}

} // namespace

Panel::Panel(QWidget *parent) : QWidget(parent)
{
    auto *content = new QWidget;
    auto *sections = new QVBoxLayout(content);
    sections->setContentsMargins(8, 8, 8, 8);
    sections->setSpacing(8);
    for (QWidget *section : {buildSource(), buildCrop(), buildScale(), buildColor(), buildFormat()})
        sections->addWidget(section);
    sections->addStretch();

    auto *scroll = new QScrollArea;
    scroll->setWidgetResizable(true);
    scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    scroll->setWidget(content);
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->addWidget(scroll);

    // The mouse wheel scrolls the panel and does not change a value by accident
    struct NoWheel : QObject {
        using QObject::QObject;
        bool eventFilter(QObject *, QEvent *e) override
        {
            if (e->type() != QEvent::Wheel)
                return false;
            e->ignore();
            return true;
        }
    };
    auto *filter = new NoWheel(this);
    for (QWidget *w : content->findChildren<QWidget *>())
        if (qobject_cast<QComboBox *>(w) || qobject_cast<QAbstractSpinBox *>(w))
            w->setFocusPolicy(Qt::StrongFocus), w->installEventFilter(filter);
    setSource(nullptr);
}

QWidget *Panel::buildSource()
{
    auto *group = new QGroupBox(tr("Source"));
    auto *layout = new QVBoxLayout(group);
    layout->setContentsMargins(10, 0, 10, 10);
    layout->setSpacing(7);
    m_file = new QLabel;
    m_file->setTextInteractionFlags(Qt::TextSelectableByMouse);
    m_facts = dimLabel();
    m_noteLabel = new QLabel;
    m_noteLabel->setObjectName(QStringLiteral("warning"));
    m_noteLabel->setWordWrap(true);
    m_rawButton = new QPushButton(tr("Change size and format..."));
    connect(m_rawButton, &QPushButton::clicked, this, &Panel::rawFormatRequested);
    layout->addWidget(m_file);
    layout->addWidget(m_facts);
    layout->addWidget(m_noteLabel);
    layout->addWidget(m_rawButton);

    // Rarely needed: most files say what they are, or the usual guess is right
    m_tagsButton = new QToolButton;
    m_tagsButton->setObjectName(QStringLiteral("link"));
    m_tagsButton->setCheckable(true);
    layout->addWidget(m_tagsButton);
    auto *tagsWidget = new QWidget;
    tagsWidget->hide();
    connect(m_tagsButton, &QToolButton::toggled, tagsWidget, &QWidget::setVisible);
    connect(m_tagsButton, &QToolButton::toggled, this, &Panel::updateState);
    QFormLayout *form = formIn(tagsWidget);
    const QString automatic = tr("Automatic");
    m_transfer = transferBox(automatic);
    m_primaries = primariesBox(automatic);
    m_matrix = matrixBox(automatic);
    m_range = names({XvRange::Limited, XvRange::Full}, automatic);
    m_site = names({XvChromaSite::Left, XvChromaSite::Center, XvChromaSite::TopLeft, XvChromaSite::Top, XvChromaSite::BottomLeft, XvChromaSite::Bottom},
                   automatic);
    m_site->setToolTip(tr("Where the chroma samples are between the luma samples"));
    form->addRow(tr("Transfer"), m_transfer);
    form->addRow(tr("Primaries"), m_primaries);
    form->addRow(tr("Matrix"), m_matrix);
    form->addRow(tr("Range"), m_range);
    form->addRow(tr("Chroma position"), m_site);
    layout->addWidget(tagsWidget);
    for (QComboBox *box : {m_transfer, m_primaries, m_matrix, m_range, m_site})
        connect(box, &QComboBox::activated, this, &Panel::edited);
    return group;
}

QWidget *Panel::buildCrop()
{
    m_crop = new QGroupBox(tr("Crop"));
    QGridLayout *grid = foldingGrid(m_crop);
    grid->setSpacing(7);
    m_cropX = number(0, 65535);
    m_cropY = number(0, 65535);
    m_cropW = number(1, 65536);
    m_cropH = number(1, 65536);
    m_aspect = narrow();
    for (const auto &[text, value] : {std::pair{tr("Free"), 0.0}, {QStringLiteral("16:9"), 16 / 9.0}, {QStringLiteral("9:16"), 9 / 16.0},
                                      {QStringLiteral("4:3"), 4 / 3.0}, {QStringLiteral("1:1"), 1.0}, {QStringLiteral("1.85:1"), 1.85},
                                      {QStringLiteral("2.39:1"), 2.39}})
        m_aspect->addItem(text, value);
    grid->addWidget(new QLabel(tr("Left, top")), 0, 0);
    grid->addWidget(m_cropX, 0, 1);
    grid->addWidget(m_cropY, 0, 2);
    grid->addWidget(new QLabel(tr("Size")), 1, 0);
    grid->addWidget(m_cropW, 1, 1);
    grid->addWidget(m_cropH, 1, 2);
    grid->addWidget(new QLabel(tr("Aspect ratio")), 2, 0);
    grid->addWidget(m_aspect, 2, 1, 1, 2);
    grid->setColumnStretch(1, 1);
    grid->setColumnStretch(2, 1);
    connect(m_crop, &QGroupBox::toggled, this, [this](bool on) {
        if (m_updating)
            return;
        emit cropToggled(on);
        followCrop();
        edited();
    });
    for (QSpinBox *box : {m_cropX, m_cropY, m_cropW, m_cropH})
        connect(box, &QSpinBox::valueChanged, this, [this] {
            if (m_updating)
                return;
            followCrop();
            edited();
        });
    connect(m_aspect, &QComboBox::activated, this, [this] {
        applyAspect();
        followCrop();
        edited();
    });
    return m_crop;
}

QWidget *Panel::buildScale()
{
    m_scale = new QGroupBox(tr("Scale"));
    QGridLayout *grid = foldingGrid(m_scale);
    grid->setSpacing(7);
    m_width = number(1, 32768);
    m_height = number(1, 32768);
    m_keepAspect = new QCheckBox(tr("Keep the aspect ratio"));
    m_keepAspect->setChecked(true);
    m_preset = narrow();
    m_preset->addItem(tr("Choose..."), QSize());
    for (const int percent : {25, 50, 200})
        m_preset->addItem(QStringLiteral("%1 %").arg(percent), QSize(percent, -1));
    for (const auto &[name, w, h] : {std::tuple{"8K UHD", 7680, 4320}, {"4K UHD", 3840, 2160}, {"QHD", 2560, 1440}, {"Full HD", 1920, 1080}, {"HD", 1280, 720},
                                     {"PAL", 720, 576}, {"NTSC", 720, 480}, {"nHD", 640, 360}, {"CIF", 352, 288}, {"QCIF", 176, 144}})
        m_preset->addItem(QStringLiteral("%1  %2 x %3").arg(QLatin1String(name)).arg(w).arg(h), QSize(w, h));
    m_filter = names({XvFilter::Lanczos, XvFilter::Bicubic, XvFilter::Bilinear, XvFilter::Area, XvFilter::Nearest});
    m_filter->setCurrentIndex(1);
    grid->addWidget(new QLabel(tr("Size")), 0, 0);
    grid->addWidget(m_width, 0, 1);
    grid->addWidget(m_height, 0, 2);
    grid->addWidget(m_keepAspect, 1, 1, 1, 2);
    grid->addWidget(new QLabel(tr("Preset")), 2, 0);
    grid->addWidget(m_preset, 2, 1, 1, 2);
    grid->addWidget(new QLabel(tr("Filter")), 3, 0);
    grid->addWidget(m_filter, 3, 1, 1, 2);
    grid->setColumnStretch(1, 1);
    grid->setColumnStretch(2, 1);
    connect(m_scale, &QGroupBox::toggled, this, &Panel::edited);
    connect(m_width, &QSpinBox::valueChanged, this, [this](int w) {
        if (m_updating)
            return;
        if (m_keepAspect->isChecked()) {
            const XvRect c = cropRect();
            const QSignalBlocker block(m_height);
            m_height->setValue(std::max(1, int(std::lround(double(w) * c.height / std::max(c.width, 1) / 2)) * 2));
        }
        edited();
    });
    connect(m_height, &QSpinBox::valueChanged, this, [this](int h) {
        if (m_updating)
            return;
        if (m_keepAspect->isChecked()) {
            const XvRect c = cropRect();
            const QSignalBlocker block(m_width);
            m_width->setValue(std::max(1, int(std::lround(double(h) * c.width / std::max(c.height, 1) / 2)) * 2));
        }
        edited();
    });
    connect(m_keepAspect, &QCheckBox::toggled, this, [this](bool on) {
        if (m_updating)
            return;
        if (on)
            followCrop();
        edited();
    });
    connect(m_preset, &QComboBox::activated, this, [this] {
        applyScalePreset();
        edited();
    });
    connect(m_filter, &QComboBox::activated, this, &Panel::edited);
    return m_scale;
}

QWidget *Panel::buildColor()
{
    auto *group = new QGroupBox(tr("Colour, SDR and HDR"));
    auto *layout = new QVBoxLayout(group);
    layout->setContentsMargins(10, 0, 10, 10);
    layout->setSpacing(7);
    auto *top = new QWidget;
    QFormLayout *form = formIn(top);
    m_convert = narrow();
    m_convert->addItem(tr("Nothing (as the source)"), Keep);
    m_convert->addItem(tr("SDR  BT.709"), Sdr709);
    m_convert->addItem(tr("SDR  BT.601"), Sdr601);
    m_convert->addItem(tr("SDR  BT.2020"), Sdr2020);
    m_convert->addItem(tr("HDR10  PQ, BT.2020"), Hdr10);
    m_convert->addItem(tr("HDR  HLG, BT.2020"), Hlg);
    m_convert->addItem(tr("Custom..."), Custom);
    form->addRow(tr("Convert to"), m_convert);
    m_toRange = names({XvRange::Limited, XvRange::Full}, tr("As the source"));
    form->addRow(tr("Range"), m_toRange);
    layout->addWidget(top);

    m_custom = new QWidget;
    form = formIn(m_custom);
    const QString same = tr("As the source");
    m_toTransfer = transferBox(same);
    m_toPrimaries = primariesBox(same);
    m_toMatrix = matrixBox(same);
    form->addRow(tr("Transfer"), m_toTransfer);
    form->addRow(tr("Primaries"), m_toPrimaries);
    form->addRow(tr("Matrix"), m_toMatrix);
    layout->addWidget(m_custom);

    m_toneRow = new QWidget;
    form = formIn(m_toneRow);
    m_curve = names({XvToneCurve::BT2390, XvToneCurve::Mobius, XvToneCurve::Hable, XvToneCurve::Reinhard, XvToneCurve::Clip});
    m_peak = nits(0, 10000, tr("From the file"));
    m_peak->setToolTip(tr("The brightest pixel of the HDR video. It becomes white."));
    form->addRow(tr("Tone mapping"), m_curve);
    form->addRow(tr("HDR peak"), m_peak);
    layout->addWidget(m_toneRow);

    m_whiteRow = new QWidget;
    form = formIn(m_whiteRow);
    m_white = nits(50, 1000);
    m_white->setValue(203);
    m_white->setToolTip(tr("How bright white of SDR is within HDR. ITU-R BT.2408 recommends 203 nits. Lower values make HDR to SDR brighter."));
    form->addRow(tr("SDR white"), m_white);
    layout->addWidget(m_whiteRow);

    m_expandRow = new QWidget;
    form = formIn(m_expandRow);
    m_expand = nits(0, 10000, tr("Unchanged"));
    m_expand->setSingleStep(100);
    m_expand->setToolTip(tr("Raises highlights above SDR white, up to this brightness"));
    form->addRow(tr("Highlights to"), m_expand);
    layout->addWidget(m_expandRow);

    m_colorNote = dimLabel();
    layout->addWidget(m_colorNote);
    for (QComboBox *box : {m_convert, m_toRange, m_toTransfer, m_toPrimaries, m_toMatrix, m_curve})
        connect(box, &QComboBox::activated, this, &Panel::edited);
    for (QDoubleSpinBox *box : {m_peak, m_white, m_expand})
        connect(box, &QDoubleSpinBox::valueChanged, this, &Panel::edited);
    return group;
}

QWidget *Panel::buildFormat()
{
    auto *group = new QGroupBox(tr("Bit depth and format"));
    auto *layout = new QVBoxLayout(group);
    layout->setContentsMargins(10, 0, 10, 10);
    layout->setSpacing(7);
    auto *buttons = new QWidget;
    auto *line = new QHBoxLayout(buttons);
    line->setContentsMargins(0, 0, 0, 0);
    line->setSpacing(0);
    m_depth = new QButtonGroup(this);
    for (const int depth : {8, 10, 12, 14, 16}) {
        auto *b = new QToolButton;
        b->setObjectName(QStringLiteral("choice"));
        b->setText(depth == 8 ? tr("8 bit") : QString::number(depth));
        b->setCheckable(true);
        b->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
        b->setToolTip(tr("%1 bit per sample").arg(depth));
        m_depth->addButton(b, depth);
        line->addWidget(b);
    }
    layout->addWidget(buttons);
    auto *fields = new QWidget;
    QFormLayout *form = formIn(fields);
    m_format = new FormatBox(true);
    m_format->setToolTip(tr("Type a part of a name to find a format: nv12, 4:2:2 packed, v210"));
    m_rounding = names({XvRounding::Nearest, XvRounding::Ordered, XvRounding::ErrorDiffusion, XvRounding::Truncate});
    m_rounding->setToolTip(tr("How values are shortened to fewer bits. Dithering avoids visible steps in smooth areas."));
    form->addRow(tr("Format"), m_format);
    form->addRow(tr("Rounding"), m_rounding);
    layout->addWidget(fields);
    m_summary = dimLabel();
    layout->addWidget(m_summary);
    connect(m_depth, &QButtonGroup::idClicked, this, [this](int depth) {
        if (const XvFormat *f = outputFormat() ? xvFormatWithDepth(*outputFormat(), depth) : nullptr)
            m_format->setFormat(f == m_info.format ? nullptr : f);
        edited();
    });
    connect(m_format, &FormatBox::formatChanged, this, [this] {
        if (m_format->isFullRange())
            m_toRange->setCurrentIndex(m_toRange->findData(int(XvRange::Full)));
        edited();
    });
    connect(m_rounding, &QComboBox::activated, this, &Panel::edited);
    return group;
}

void Panel::setSource(const XvSourceInfo *info)
{
    m_updating = true;
    const bool sameSize = info && m_open && info->width == m_info.width && info->height == m_info.height;
    m_open = info != nullptr;
    m_info = info ? *info : XvSourceInfo{};
    setEnabled(m_open);
    for (QComboBox *box : {m_transfer, m_primaries, m_matrix, m_range, m_site})
        box->setCurrentIndex(0);
    m_format->setSource(m_info.format);
    if (m_open && !sameSize) {
        m_crop->setChecked(false);
        m_scale->setChecked(false);
        m_cropX->setValue(0);
        m_cropY->setValue(0);
        m_cropW->setValue(m_info.width);
        m_cropH->setValue(m_info.height);
        m_width->setValue(m_info.width);
        m_height->setValue(m_info.height);
        m_aspect->setCurrentIndex(0);
        m_preset->setCurrentIndex(0);
    }
    const bool raw = m_open && m_info.engine == XvEngine::Raw;
    m_rawButton->setVisible(raw);
    if (m_open) {
        const QString path = QString::fromStdString(m_info.path);
        const QString name = path.contains(QStringLiteral("://")) ? path : QFileInfo(path).fileName();
        m_file->setText(m_file->fontMetrics().elidedText(name, Qt::ElideMiddle, 260));
        m_file->setToolTip(path);
        const double fps = m_info.frameRate.value();
        QStringList facts;
        facts << QStringLiteral("%1 x %2, %3 fps%4").arg(m_info.width).arg(m_info.height).arg(QString::number(fps, 'g', 5),
                                                                                              m_info.variableFrameRate ? tr(" on average") : QString());
        facts << tr("%1 frames, %2").arg(m_info.frameCount).arg(timeText(double(m_info.frameCount) / std::max(fps, 0.001)));
        QString stored = QString::fromStdString(m_info.storedAs);
        if (m_info.format && m_info.storedAs != m_info.format->id && !stored.startsWith(QStringLiteral("yuvj")) && !xvFindFormat(m_info.storedAs))
            stored += tr(", imported as %1").arg(QString::fromStdString(m_info.format->id));
        facts << (raw ? stored : QStringLiteral("%1, %2").arg(QString::fromStdString(m_info.codec), stored));
        if (m_info.pixelAspect.num != m_info.pixelAspect.den)
            facts << tr("Pixel aspect ratio %1:%2 (shown as squares)").arg(m_info.pixelAspect.num).arg(m_info.pixelAspect.den);
        facts << (m_info.engine == XvEngine::FFmpeg ? tr("Read with FFmpeg") : m_info.engine == XvEngine::LibVlc ? tr("Imported with libVLC") : tr("Uncompressed file"));
        m_facts->setText(facts.join(QLatin1Char('\n')));
    } else {
        m_file->setText(tr("Nothing is open"));
        m_facts->clear();
    }
    m_noteLabel->setText(QString::fromStdString(m_info.note));
    m_noteLabel->setVisible(!m_info.note.empty());
    m_updating = false;
    updateState();
}

XvColorInfo Panel::tags() const
{
    XvColorInfo c;
    c.transfer = chosen<XvTransfer>(m_transfer);
    c.primaries = chosen<XvPrimaries>(m_primaries);
    c.matrix = chosen<XvMatrix>(m_matrix);
    c.range = chosen<XvRange>(m_range);
    c.site = chosen<XvChromaSite>(m_site);
    return c;
}

XvColorInfo Panel::sourceColor() const { return xvResolveColor(xvOverrideColor(m_info.color, tags()), m_info.width, m_info.height); }

XvColorInfo Panel::target() const
{
    XvColorInfo c;
    switch (m_convert->currentData().toInt()) {
    case Sdr709: c = xvColorSdr709(); break;
    case Sdr601: c = xvColorSdr601(m_scale->isChecked() ? m_height->value() == 576 : cropRect().height == 576); break;
    case Sdr2020: c = xvColorSdr2020(); break;
    case Hdr10: c = xvColorHdr10(); break;
    case Hlg: c = xvColorHlg(); break;
    case Custom:
        c.transfer = chosen<XvTransfer>(m_toTransfer);
        c.primaries = chosen<XvPrimaries>(m_toPrimaries);
        c.matrix = chosen<XvMatrix>(m_toMatrix);
        break;
    default: break;
    }
    // Video that already is SDR keeps its curve: sRGB to BT.709 would only change dark areas a little
    if (const int to = m_convert->currentData().toInt(); (to == Sdr709 || to == Sdr601 || to == Sdr2020)) {
        const XvTransfer from = sourceColor().transfer;
        if (from == XvTransfer::SRGB || from == XvTransfer::Gamma22)
            c.transfer = from;
    }
    c.range = chosen<XvRange>(m_toRange);
    return c;
}

XvRect Panel::cropRect() const
{
    if (!m_crop->isChecked())
        return {0, 0, m_info.width, m_info.height};
    XvRect r{m_cropX->value(), m_cropY->value(), m_cropW->value(), m_cropH->value()};
    r.x = std::clamp(r.x, 0, std::max(m_info.width - 1, 0));
    r.y = std::clamp(r.y, 0, std::max(m_info.height - 1, 0));
    r.width = std::clamp(r.width, 1, std::max(m_info.width - r.x, 1));
    r.height = std::clamp(r.height, 1, std::max(m_info.height - r.y, 1));
    return r;
}

XvProcessSettings Panel::settings() const
{
    XvProcessSettings s;
    if (!m_open)
        return s;
    if (m_crop->isChecked())
        s.crop = cropRect();
    if (m_scale->isChecked()) {
        s.width = m_width->value();
        s.height = m_height->value();
    }
    s.filter = chosen<XvFilter>(m_filter);
    s.format = outputFormat();
    s.color = target();
    s.tone.curve = chosen<XvToneCurve>(m_curve);
    s.tone.sourcePeak = m_peak->value();
    s.tone.sdrWhite = m_white->value();
    s.tone.expandedPeak = m_expand->value();
    s.rounding = chosen<XvRounding>(m_rounding);
    return s;
}

const XvFormat *Panel::outputFormat() const { return m_format->format() ? m_format->format() : m_info.format; }

void Panel::setOutputFormat(const XvFormat *format)
{
    m_format->setFormat(format == m_info.format ? nullptr : format);
    edited();
}

bool Panel::cropEnabled() const { return m_open && m_crop->isChecked(); }

QSize Panel::cropGrid() const { return m_info.format ? QSize(1 << m_info.format->log2ChromaW, 1 << m_info.format->log2ChromaH) : QSize(1, 1); }

void Panel::setCrop(const XvRect &r)
{
    m_updating = true;
    m_cropX->setValue(r.x);
    m_cropY->setValue(r.y);
    m_cropW->setValue(r.width);
    m_cropH->setValue(r.height);
    m_aspect->setCurrentIndex(0);
    m_updating = false;
    followCrop();
    edited();
}

void Panel::applyAspect()
{
    const double aspect = m_aspect->currentData().toDouble();
    if (aspect <= 0)
        return;
    // As large as possible, in the middle
    const QSize grid = cropGrid();
    double w = m_info.width, h = w / aspect;
    if (h > m_info.height)
        h = m_info.height, w = h * aspect;
    const auto snap = [](double v, int step) { return std::max(int(v / step + 0.001) * step, step); };
    const int width = snap(w, grid.width() * 2), height = snap(h, grid.height() * 2);
    m_updating = true;
    m_cropW->setValue(width);
    m_cropH->setValue(height);
    m_cropX->setValue(snap((m_info.width - width) / 2.0 + grid.width(), grid.width()) - grid.width());
    m_cropY->setValue(snap((m_info.height - height) / 2.0 + grid.height(), grid.height()) - grid.height());
    m_updating = false;
}

void Panel::followCrop()
{
    const XvRect c = cropRect();
    m_updating = true;
    if (!m_scale->isChecked()) { // where scaling begins when it is switched on
        m_width->setValue(c.width);
        m_height->setValue(c.height);
    } else if (m_keepAspect->isChecked()) { // otherwise the picture would be stretched
        m_height->setValue(std::max(1, int(std::lround(double(m_width->value()) * c.height / std::max(c.width, 1) / 2)) * 2));
    }
    m_updating = false;
}

void Panel::applyScalePreset()
{
    const QSize preset = m_preset->currentData().toSize();
    if (preset.width() <= 0)
        return;
    const XvRect c = cropRect();
    QSize size = preset;
    if (preset.height() < 0) { // percent
        size = QSize(std::max(2, int(std::lround(c.width * preset.width() / 200.0)) * 2), std::max(2, int(std::lround(c.height * preset.width() / 200.0)) * 2));
    } else if (m_keepAspect->isChecked()) { // fits into the size
        const double k = std::min(double(preset.width()) / c.width, double(preset.height()) / c.height);
        size = QSize(std::max(2, int(std::lround(c.width * k / 2)) * 2), std::max(2, int(std::lround(c.height * k / 2)) * 2));
    }
    m_updating = true;
    m_width->setValue(size.width());
    m_height->setValue(size.height());
    m_preset->setCurrentIndex(0);
    m_updating = false;
}

void Panel::edited()
{
    if (m_updating)
        return;
    updateState();
    emit changed();
}

void Panel::updateState()
{
    const bool custom = m_convert->currentData().toInt() == Custom;
    m_custom->setVisible(custom);
    const XvProcessSettings s = settings();
    const XvColorInfo from = sourceColor();
    const XvOutputDescription out = xvDescribeOutput(m_info.width, m_info.height, from, s);
    const bool down = m_open && from.isHdr() && out.toneMapped, up = m_open && !from.isHdr() && out.color.isHdr();
    m_toneRow->setVisible(down);
    m_expandRow->setVisible(up);
    m_whiteRow->setVisible(up || (m_open && from.isHdr() && !out.color.isHdr()));
    m_peak->setSpecialValueText(from.peakNits > 0 ? tr("From the file (%1)").arg(from.peakNits, 0, 'f', 0) : tr("1000 (usual)"));
    m_tagsButton->setText(m_tagsButton->isChecked() ? tr("Colours of the source:") : m_open ? tr("%1  -  change...").arg(QString::fromStdString(xvDescribe(from))) : QString());
    m_colorNote->setText(!m_open ? QString() : out.colorConverted
                             ? tr("%1\nbecomes %2").arg(QString::fromStdString(xvDescribe(from)), QString::fromStdString(xvDescribe(out.color)))
                             : QString());
    m_colorNote->setVisible(out.colorConverted);

    const XvFormat *format = outputFormat();
    for (QAbstractButton *b : m_depth->buttons()) {
        const int depth = m_depth->id(b);
        b->setEnabled(format && xvFormatWithDepth(*format, depth));
        b->setChecked(format && format->depth == depth);
    }
    if (!format) {
        m_summary->clear();
        return;
    }
    const double size = double(xvFrameLayout(*format, out.width, out.height).size);
    m_summary->setText(tr("%1 x %2, %3\n%4 bits per pixel, %5 per frame")
                           .arg(out.width)
                           .arg(out.height)
                           .arg(QString::fromStdString(format->name))
                           .arg(QString::number(format->bitsPerPixel(), 'g', 4), fileSize(quint64(size))));
}

void Panel::reset()
{
    m_updating = true;
    m_crop->setChecked(false);
    m_scale->setChecked(false);
    m_cropX->setValue(0);
    m_cropY->setValue(0);
    m_cropW->setValue(m_info.width);
    m_cropH->setValue(m_info.height);
    m_width->setValue(m_info.width);
    m_height->setValue(m_info.height);
    m_keepAspect->setChecked(true);
    m_filter->setCurrentIndex(1);
    m_peak->setValue(0);
    m_white->setValue(203);
    m_expand->setValue(0);
    for (QComboBox *box : {m_transfer, m_primaries, m_matrix, m_range, m_site, m_aspect, m_preset, m_convert, m_toRange, m_toTransfer, m_toPrimaries, m_toMatrix, m_curve,
                           m_rounding})
        box->setCurrentIndex(0);
    m_format->setFormat(nullptr);
    m_updating = false;
    emit cropToggled(false);
    edited();
}
