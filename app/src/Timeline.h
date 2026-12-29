#pragma once

#include <QWidget>

// All frames as a line, with the current one and the marked range.
class Timeline : public QWidget {
    Q_OBJECT

public:
    explicit Timeline(QWidget *parent = nullptr);
    void setCount(qint64 count);
    void setFrame(qint64 frame);
    void setRange(qint64 first, qint64 last);
    void setFrameRate(double fps) { m_fps = fps; }
    QSize sizeHint() const override { return {400, 30}; }
    QSize minimumSizeHint() const override { return {120, 30}; }

signals:
    void seekRequested(qint64 frame);
    void rangeEdited(qint64 first, qint64 last);

protected:
    void paintEvent(QPaintEvent *) override;
    void mousePressEvent(QMouseEvent *) override;
    void mouseMoveEvent(QMouseEvent *) override;
    void mouseReleaseEvent(QMouseEvent *) override;

private:
    double xOf(double frame) const;
    qint64 frameAt(double x) const;
    qint64 m_count = 0, m_frame = 0, m_first = 0, m_last = 0;
    double m_fps = 25;
    int m_drag = 0; // 1 position, 2 first, 3 last
};
