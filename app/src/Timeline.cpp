#include "Timeline.h"

#include "Theme.h"

#include <QMouseEvent>
#include <QPainter>
#include <QToolTip>

#include <algorithm>
#include <cmath>

namespace {
constexpr double Margin = 9;
}

Timeline::Timeline(QWidget *parent) : QWidget(parent)
{
    setMouseTracking(true);
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
}

void Timeline::setCount(qint64 count)
{
    m_count = count;
    update();
}

void Timeline::setFrame(qint64 frame)
{
    m_frame = frame;
    update();
}

void Timeline::setRange(qint64 first, qint64 last)
{
    m_first = first;
    m_last = last;
    update();
}

double Timeline::xOf(double frame) const { return Margin + (width() - 2 * Margin) * (m_count > 1 ? frame / double(m_count - 1) : 0); }

qint64 Timeline::frameAt(double x) const
{
    return m_count < 2 ? 0 : std::clamp<qint64>(std::llround((x - Margin) / (width() - 2 * Margin) * double(m_count - 1)), 0, m_count - 1);
}

void Timeline::paintEvent(QPaintEvent *)
{
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    const double y = 15;
    p.setPen(Qt::NoPen);
    p.setBrush(Theme::field);
    p.drawRoundedRect(QRectF(Margin - 3, y - 3, width() - 2 * Margin + 6, 6), 3, 3);
    if (m_count < 1)
        return;
    const double a = xOf(double(m_first)), b = xOf(double(m_last));
    const bool marked = m_first > 0 || m_last < m_count - 1;
    p.setBrush(marked ? Theme::accent.darker(190) : Theme::line);
    p.drawRoundedRect(QRectF(a - 3, y - 3, b - a + 6, 6), 3, 3);
    p.setBrush(Theme::accent);
    if (m_frame >= m_first && m_frame <= m_last)
        p.drawRoundedRect(QRectF(a - 3, y - 3, xOf(double(m_frame)) - a + 3, 6), 3, 3);
    if (marked) { // brackets
        p.setPen(QPen(Theme::accent, 2, Qt::SolidLine, Qt::FlatCap, Qt::MiterJoin));
        p.setBrush(Qt::NoBrush);
        p.drawPolyline(QPolygonF({{a, 3}, {a - 5, 3}, {a - 5, 27}, {a, 27}}));
        p.drawPolyline(QPolygonF({{b, 3}, {b + 5, 3}, {b + 5, 27}, {b, 27}}));
    }
    p.setPen(QPen(QColor(0, 0, 0, 120), 1));
    p.setBrush(QColor(0xf2, 0xf2, 0xf4));
    p.drawRoundedRect(QRectF(xOf(double(m_frame)) - 3, 5, 6, 20), 2.5, 2.5);
}

void Timeline::mousePressEvent(QMouseEvent *e)
{
    if (e->button() != Qt::LeftButton || m_count < 1)
        return;
    const double x = e->position().x(), y = e->position().y();
    const bool marked = m_first > 0 || m_last < m_count - 1, high = y < 9 || y > 21; // the brackets are above and below
    if (marked && high && std::fabs(x - xOf(double(m_first)) + 4) < 6)
        m_drag = 2;
    else if (marked && high && std::fabs(x - xOf(double(m_last)) - 4) < 6)
        m_drag = 3;
    else
        m_drag = 1;
    mouseMoveEvent(e);
}

void Timeline::mouseMoveEvent(QMouseEvent *e)
{
    if (m_count < 1)
        return;
    const qint64 frame = frameAt(e->position().x());
    QToolTip::showText(e->globalPosition().toPoint() + QPoint(8, -40), tr("Frame %1  %2").arg(frame).arg(timeText(double(frame) / m_fps)), this);
    if (m_drag == 1) {
        if (frame != m_frame || e->type() == QEvent::MouseButtonPress) {
            setFrame(frame);
            emit seekRequested(frame);
        }
    } else if (m_drag == 2) {
        emit rangeEdited(std::min(frame, m_last), m_last);
    } else if (m_drag == 3) {
        emit rangeEdited(m_first, std::max(frame, m_first));
    }
}

void Timeline::mouseReleaseEvent(QMouseEvent *) { m_drag = 0; }
