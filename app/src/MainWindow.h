#pragma once

#include "Player.h"

#include <XvMedia/XvExporter.h>
#include <XvMedia/XvSource.h>

#include <QMainWindow>

class Canvas;
class Panel;
class QAction;
class QActionGroup;
class QComboBox;
class QLabel;
class QMenu;
class QSpinBox;
class Timeline;

class MainWindow : public QMainWindow {
    Q_OBJECT

public:
    explicit MainWindow(QWidget *parent = nullptr);
    ~MainWindow() override;

    // Media with FFmpeg or libVLC, files without a header with a question for their format
    void openPath(const QString &path);
    bool openRaw(const QString &path, const xv::XvRawOptions &options);
    bool openMedia(const QString &path);
    // Exports without asking; an error text if it fails
    QString exportTo(const xv::XvExportOptions &options);
    bool isOpen() const { return m_source != nullptr; }

    Player *player() const { return m_player; }
    Panel *panel() const { return m_panel; }
    Canvas *canvas() const { return m_canvas; }

protected:
    void closeEvent(QCloseEvent *) override;
    void dragEnterEvent(QDragEnterEvent *) override;
    void dropEvent(QDropEvent *) override;

private:
    void buildActions();
    void buildLayout();
    QAction *action(QMenu *menu, const QString &text, const QKeySequence &key, const std::function<void()> &run, bool needsVideo = true);
    void askOpen();
    void askRaw(const QString &path);
    void askVlc();
    void askExport();
    void setSource(std::shared_ptr<xv::XvSource> source);
    void setMode(ViewMode mode);
    void setRange(qint64 first, qint64 last);
    void applySettings();
    void showFrame();
    void showPixel(QPoint at, bool inside);
    void updateZoomText();
    void step(qint64 by);
    void remember(const QString &path);
    void updateRecent();

    std::shared_ptr<xv::XvSource> m_source;
    xv::XvSourceInfo m_info;
    xv::XvRawOptions m_raw;
    qint64 m_first = 0, m_last = 0;
    QPoint m_pixel;
    bool m_pixelInside = false;

    Player *m_player;
    Canvas *m_canvas;
    Panel *m_panel;
    Timeline *m_timeline;
    QSpinBox *m_frame;
    QLabel *m_time, *m_range, *m_pixelText, *m_speedText;
    QComboBox *m_zoom;
    QMenu *m_recent;
    QAction *m_play, *m_loop, *m_tonemap, *m_modes[3], *m_channels[5];
    QList<QAction *> m_videoActions;
};
