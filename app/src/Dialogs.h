#pragma once

#include "FormatBox.h"

#include <XvMedia/XvExporter.h>
#include <XvMedia/XvSource.h>

#include <QDialog>

#include <functional>
#include <memory>

class QCheckBox;
class QComboBox;
class QDoubleSpinBox;
class QLabel;
class QLineEdit;
class QPushButton;
class QSlider;
class QSpinBox;

// Runs something in another thread, with a window for the progress if it takes a while.
// `stopText` is for a button that ends the work but keeps what is there; empty = no such button.
void runTask(QWidget *parent, const QString &title, const QString &stopText, const std::function<void(const xv::XvProgressFunction &)> &work);

// Asks for the size and the format of a file that has no header, and shows how it looks
class RawDialog : public QDialog {
    Q_OBJECT

public:
    RawDialog(const QString &path, const xv::XvRawOptions &options, QWidget *parent = nullptr);
    xv::XvRawOptions options() const;

private:
    void refresh();
    QString m_path;
    xv::XvRawOptions m_start;
    QSpinBox *m_width, *m_height, *m_stride, *m_slice;
    QComboBox *m_size;
    FormatBox *m_format;
    QDoubleSpinBox *m_fps, *m_offset, *m_gap;
    QLabel *m_preview, *m_status;
    QSlider *m_frame;
    QPushButton *m_open;
};

// A location and options for libVLC
class VlcDialog : public QDialog {
    Q_OBJECT

public:
    explicit VlcDialog(QWidget *parent = nullptr);
    QString location() const;
    xv::XvVlcOptions options() const;

private:
    QLineEdit *m_location, *m_extra;
    QDoubleSpinBox *m_start, *m_duration;
    QComboBox *m_speed;
};

class ExportDialog : public QDialog {
    Q_OBJECT

public:
    ExportDialog(const xv::XvSourceInfo &info, const xv::XvProcessSettings &settings, const xv::XvColorInfo &color, qint64 current, qint64 first,
                 qint64 last, const QString &directory, QWidget *parent = nullptr);
    xv::XvExportOptions options() const;

protected:
    void accept() override;

private:
    void refresh();
    QString suggestedName() const;
    xv::XvSourceInfo m_info;
    xv::XvProcessSettings m_settings;
    QString m_directory;
    bool m_named = false; // by the user
    QSpinBox *m_first, *m_last;
    QComboBox *m_kind;
    FormatBox *m_format;
    QLineEdit *m_path;
    QLabel *m_summary, *m_problem;
    QPushButton *m_export;
};
