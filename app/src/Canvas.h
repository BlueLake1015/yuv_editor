#pragma once

#include "Player.h"

#include <QWidget>

// Shows the picture: zoom and move, crop rectangle, line between source and result, values of pixels.
class Canvas : public QWidget {
    Q_OBJECT

public:
    explicit Canvas(QWidget *parent = nullptr);

    void setFrame(const ShownFrame &frame);
    void clear();
    void setMessage(const QString &text); // instead of a picture
    // Size of the source and of the result, for knowing what to ask for before a picture is there
    void setSizes(QSize source, QSize result);
    void setMode(ViewMode mode);
    ViewMode mode() const { return m_view.mode; }
    void setRender(const xv::XvRenderSettings &render);
    const xv::XvRenderSettings &render() const { return m_view.render; }

    // The rectangle is only visible in the source. Its corners stay on multiples of the grid.
    void setCrop(const xv::XvRect &crop, bool enabled, QSize grid);
    // Pixels of the screen per pixel of the picture, 0 = as large as possible
    void setZoom(double zoom);
    double zoom() const { return m_zoom; }
    double effectiveZoom() const;
    void zoomBy(double factor);
    void setNote(const QString &text) { m_note = text; update(); } // in the corner

    QSize minimumSizeHint() const override { return {320, 200}; }
    QSize sizeHint() const override { return {960, 600}; }

signals:
    void viewChanged(const ViewRequest &view);
    void cropEdited(const xv::XvRect &crop);
    void hovered(QPoint pixel, bool inside);
    void zoomChanged();

protected:
    void paintEvent(QPaintEvent *) override;
    void resizeEvent(QResizeEvent *) override;
    void wheelEvent(QWheelEvent *) override;
    void mousePressEvent(QMouseEvent *) override;
    void mouseMoveEvent(QMouseEvent *) override;
    void mouseReleaseEvent(QMouseEvent *) override;
    void mouseDoubleClickEvent(QMouseEvent *) override;
    void leaveEvent(QEvent *) override;

private:
    enum class Drag { None, Pan, Split, CropNew, CropMove, CropEdge };
    QSizeF pictureSize() const;
    QPointF origin() const; // of the picture in pixels of the screen
    QPointF toPicture(QPointF widget) const;
    QPointF toWidget(QPointF picture) const;
    void requestView();
    bool cropVisible() const { return m_cropOn && m_view.mode == ViewMode::Source && !m_crop.isEmpty(); }
    int edgesAt(QPointF widget) const; // 1 left, 2 right, 4 top, 8 bottom
    bool onSplit(QPointF widget) const;
    void updateCursor(QPointF widget);
    void drawValues(QPainter &p);

    ShownFrame m_frame;
    QString m_message, m_note;
    QSize m_source, m_result;
    ViewRequest m_view;
    double m_zoom = 0;
    QPointF m_center;

    xv::XvRect m_crop;
    bool m_cropOn = false;
    QSize m_grid{1, 1};

    Drag m_drag = Drag::None;
    int m_edges = 0;
    QPointF m_pressed, m_pressedCenter;
    xv::XvRect m_pressedCrop;
};
