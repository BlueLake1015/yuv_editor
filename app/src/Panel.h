#pragma once

#include "FormatBox.h"

#include <XvMedia/XvSource.h>
#include <XvPixel/XvProcessor.h>

#include <QWidget>

class QButtonGroup;
class QCheckBox;
class QComboBox;
class QDoubleSpinBox;
class QGroupBox;
class QLabel;
class QPushButton;
class QSpinBox;
class QToolButton;

// The settings at the right side: what the source is, crop, scale, colours, format.
class Panel : public QWidget {
    Q_OBJECT

public:
    explicit Panel(QWidget *parent = nullptr);

    void setSource(const xv::XvSourceInfo *info); // nullptr: nothing is open
    xv::XvProcessSettings settings() const;
    xv::XvColorInfo tags() const; // replace what the file says
    // The format of the result, never nullptr while something is open
    const xv::XvFormat *outputFormat() const;
    void setOutputFormat(const xv::XvFormat *format);
    void setCrop(const xv::XvRect &crop); // from the picture
    bool cropEnabled() const;
    QSize cropGrid() const;
    void reset();

    QSize sizeHint() const override { return {318, 700}; }

signals:
    void changed();
    void rawFormatRequested();
    void cropToggled(bool on);

private:
    QWidget *buildSource();
    QWidget *buildCrop();
    QWidget *buildScale();
    QWidget *buildColor();
    QWidget *buildFormat();
    void edited(); // by the user
    void updateState();
    void applyAspect();
    void applyScalePreset();
    void followCrop(); // the size after scaling
    xv::XvColorInfo target() const;
    xv::XvColorInfo sourceColor() const;
    xv::XvRect cropRect() const;

    bool m_open = false, m_updating = false;
    xv::XvSourceInfo m_info;

    QLabel *m_file, *m_facts, *m_noteLabel;
    QPushButton *m_rawButton;
    QToolButton *m_tagsButton;
    QComboBox *m_matrix, *m_primaries, *m_transfer, *m_range, *m_site;

    QGroupBox *m_crop, *m_scale;
    QSpinBox *m_cropX, *m_cropY, *m_cropW, *m_cropH, *m_width, *m_height;
    QComboBox *m_aspect, *m_preset, *m_filter;
    QCheckBox *m_keepAspect;

    QComboBox *m_convert, *m_toMatrix, *m_toPrimaries, *m_toTransfer, *m_toRange, *m_curve;
    QWidget *m_custom, *m_toneRow, *m_expandRow, *m_whiteRow;
    QDoubleSpinBox *m_peak, *m_white, *m_expand;
    QLabel *m_colorNote;

    QButtonGroup *m_depth;
    FormatBox *m_format;
    QComboBox *m_rounding;
    QLabel *m_summary;
};
