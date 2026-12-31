#include "Canvas.h"

#include "Theme.h"

#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QWheelEvent>

#include <algorithm>
#include <cmath>

using namespace xv;

Canvas::Canvas(QWidget *parent) : QWidget(parent)
{
    setMouseTracking(true);
    setAttribute(Qt::WA_OpaquePaintEvent);
    setFocusPolicy(Qt::ClickFocus);
}

void Canvas::setFrame(const ShownFrame &frame)
{
    m_frame = frame;
    update();
}

void Canvas::clear()
{
    m_frame = {};
    m_source = m_result = {};
    update();
}

void Canvas::setMessage(const QString &text)
{
    m_message = text;
    update();
}

void Canvas::setSizes(QSize source, QSize result)
{
    if (m_source == source && m_result == result)
        return;
    const QSizeF before = pictureSize();
    m_source = source;
    m_result = result;
    const QSizeF now = pictureSize();
    m_center = before.isEmpty() ? QPointF(now.width() / 2, now.height() / 2)
                                : QPointF(m_center.x() * now.width() / before.width(), m_center.y() * now.height() / before.height());
    requestView();
}

void Canvas::setMode(ViewMode mode)
{
    if (m_view.mode == mode)
        return;
    const QSizeF before = pictureSize();
    m_view.mode = mode;
    const QSizeF now = pictureSize();
    if (!before.isEmpty())
        m_center = {m_center.x() * now.width() / before.width(), m_center.y() * now.height() / before.height()};
    requestView();
}

void Canvas::setRender(const XvRenderSettings &render)
{
    m_view.render = render;
    requestView();
}

void Canvas::setCrop(const XvRect &crop, bool enabled, QSize grid)
{
    m_crop = crop;
    m_cropOn = enabled;
    m_grid = grid;
    update();
}

QSizeF Canvas::pictureSize() const { return m_view.mode == ViewMode::Source ? m_source : m_result; }

double Canvas::effectiveZoom() const
{
    if (m_zoom > 0)
        return m_zoom;
    const QSizeF s = pictureSize();
    if (s.isEmpty())
        return 1;
    const double dpr = devicePixelRatioF();
    return std::min(width() * dpr / s.width(), height() * dpr / s.height());
}

void Canvas::setZoom(double zoom)
{
    m_zoom = zoom > 0 ? std::clamp(zoom, 1.0 / 64, 128.0) : 0;
    requestView();
    emit zoomChanged();
}

void Canvas::zoomBy(double factor)
{
    const double now = effectiveZoom();
    setZoom(now * factor);
}

QPointF Canvas::origin() const
{
    const double dpr = devicePixelRatioF(), z = effectiveZoom();
    const QSizeF s = pictureSize();
    const auto along = [&](double view, double size, double center) {
        if (size * z <= view + 0.5) // fits: always in the middle
            return std::round((view - size * z) / 2);
        return std::round(std::clamp(view / 2 - center * z, view - size * z, 0.0));
    };
    return {along(width() * dpr, s.width(), m_center.x()), along(height() * dpr, s.height(), m_center.y())};
}

QPointF Canvas::toPicture(QPointF w) const { return (w * devicePixelRatioF() - origin()) / effectiveZoom(); }
QPointF Canvas::toWidget(QPointF p) const { return (p * effectiveZoom() + origin()) / devicePixelRatioF(); }

void Canvas::requestView()
{
    update();
    const QSizeF s = pictureSize();
    if (s.isEmpty() || width() <= 0 || height() <= 0)
        return;
    const double dpr = devicePixelRatioF(), z = effectiveZoom();
    const QPointF o = origin();
    const int left = std::max(0, int(o.x())), top = std::max(0, int(o.y()));
    const int right = std::min(int(std::ceil(width() * dpr)), int(std::ceil(o.x() + s.width() * z - 0.01)));
    const int bottom = std::min(int(std::ceil(height() * dpr)), int(std::ceil(o.y() + s.height() * z - 0.01)));
    m_view.pixels = QSize(std::max(right - left, 1), std::max(bottom - top, 1));
    m_view.part = {(left - o.x()) / z, (top - o.y()) / z, m_view.pixels.width() / z, m_view.pixels.height() / z};
    emit viewChanged(m_view);
}

void Canvas::resizeEvent(QResizeEvent *)
{
    requestView();
    emit zoomChanged();
}

void Canvas::paintEvent(QPaintEvent *)
{
    QPainter p(this);
    p.fillRect(rect(), Theme::canvas);
    if (m_frame.image.isNull()) {
        p.setPen(Theme::dim);
        p.drawText(rect().adjusted(20, 20, -20, -20), Qt::AlignCenter | Qt::TextWordWrap, m_message);
        return;
    }
    const double dpr = devicePixelRatioF(), z = effectiveZoom();
    // The image may still belong to the view before the last change; it is put where it belongs
    const bool sameMode = (m_frame.view.mode == ViewMode::Source) == (m_view.mode == ViewMode::Source);
    if (sameMode) {
        const XvRectF &part = m_frame.view.part;
        const QPointF at = origin() + QPointF(part.x, part.y) * z;
        const QRectF target(at / dpr, QSizeF(part.width, part.height) * z / dpr);
        p.drawImage(target, m_frame.image);
    } else {
        p.drawImage(QRectF(toWidget({0, 0}), pictureSize() * z / dpr), m_frame.image);
    }
    if (z / dpr >= 44 && m_frame.view.sameAs(m_view))
        drawValues(p);

    if (cropVisible()) {
        const QRectF r(toWidget(QPointF(m_crop.x, m_crop.y)), toWidget(QPointF(m_crop.x + m_crop.width, m_crop.y + m_crop.height)));
        QPainterPath outside;
        outside.addRect(QRectF(toWidget({0, 0}), pictureSize() * z / dpr));
        QPainterPath inside;
        inside.addRect(r);
        p.fillPath(outside.subtracted(inside), QColor(0, 0, 0, 150));
        p.setRenderHint(QPainter::Antialiasing, false);
        p.setPen(QPen(Theme::accent, 1));
        p.setBrush(Qt::NoBrush);
        p.drawRect(r);
        p.setPen(QPen(QColor(255, 255, 255, 60), 1));
        for (int i = 1; i < 3; ++i) {
            p.drawLine(QPointF(r.left() + r.width() * i / 3, r.top()), QPointF(r.left() + r.width() * i / 3, r.bottom()));
            p.drawLine(QPointF(r.left(), r.top() + r.height() * i / 3), QPointF(r.right(), r.top() + r.height() * i / 3));
        }
        p.setPen(Qt::NoPen);
        p.setBrush(Theme::accent);
        for (const double x : {r.left(), r.center().x(), r.right()})
            for (const double y : {r.top(), r.center().y(), r.bottom()})
                if (x != r.center().x() || y != r.center().y())
                    p.drawRect(QRectF(x - 3.5, y - 3.5, 7, 7));
    }

    const auto label = [&](const QString &text, bool right) {
        const QRect box = p.fontMetrics().boundingRect(text).adjusted(-8, -4, 8, 4);
        const QRect at(right ? width() - box.width() - 10 : 10, 10, box.width(), box.height());
        p.setPen(Qt::NoPen);
        p.setBrush(QColor(0, 0, 0, 215));
        p.drawRoundedRect(at, 3, 3);
        p.setPen(Theme::text);
        p.drawText(at, Qt::AlignCenter, text);
    };
    if (m_view.mode == ViewMode::Split) {
        const double x = toWidget({m_view.split * pictureSize().width(), 0}).x();
        p.setPen(QPen(QColor(255, 255, 255, 220), 1));
        p.drawLine(QPointF(x, 0), QPointF(x, height()));
        p.setPen(Qt::NoPen);
        p.setBrush(Qt::white);
        p.drawEllipse(QPointF(x, height() / 2.0), 5, 5);
        label(tr("Source"), false);
        label(tr("Result"), true);
    } else if (!m_note.isEmpty()) {
        label(m_note, true);
    }
}

// Y, U and V of every pixel, when there is enough space
void Canvas::drawValues(QPainter &p)
{
    const bool source = m_view.mode == ViewMode::Source;
    const XvPicture &picture = source ? m_frame.source : m_frame.result;
    if (!picture.isValid() || m_view.mode == ViewMode::Split)
        return;
    QFont font = p.font();
    const double size = effectiveZoom() / devicePixelRatioF();
    font.setPixelSize(std::clamp(int(size / 5), 9, 16));
    p.setFont(font);
    const QSize all = source ? QSize(picture.width(), picture.height()) : m_frame.whole;
    const QPointF first = toPicture({0, 0}), last = toPicture(QPointF(width(), height()));
    for (int y = std::max(0, int(first.y())); y <= std::min(all.height() - 1, int(last.y())); ++y)
        for (int x = std::max(0, int(first.x())); x <= std::min(all.width() - 1, int(last.x())); ++x) {
            const std::optional<QPoint> at = source ? QPoint(x, y) : m_frame.inResult(x, y);
            if (!at)
                continue;
            QString text = QString::number(picture.sample(0, at->x(), at->y()));
            if (picture.hasChroma())
                text += QStringLiteral("\n%1\n%2").arg(picture.sample(1, at->x(), at->y())).arg(picture.sample(2, at->x(), at->y()));
            const QRectF box(toWidget(QPointF(x, y)), QSizeF(size, size));
            p.setPen(picture.sample(0, at->x(), at->y()) > picture.maxValue() / 2 ? Qt::black : Qt::white);
            p.drawText(box, Qt::AlignCenter, text);
        }
}

void Canvas::wheelEvent(QWheelEvent *e)
{
    if (pictureSize().isEmpty() || e->angleDelta().y() == 0)
        return;
    const QPointF at = e->position(), fixed = toPicture(at);
    const double z = std::clamp(effectiveZoom() * std::pow(1.25, e->angleDelta().y() / 120.0), 1.0 / 64, 128.0);
    m_zoom = z;
    // The pixel under the mouse stays there
    m_center = fixed - (at * devicePixelRatioF() - QPointF(width(), height()) * devicePixelRatioF() / 2) / z;
    requestView();
    emit zoomChanged();
}

int Canvas::edgesAt(QPointF w) const
{
    if (!cropVisible())
        return 0;
    const QRectF r(toWidget(QPointF(m_crop.x, m_crop.y)), toWidget(QPointF(m_crop.x + m_crop.width, m_crop.y + m_crop.height)));
    constexpr double Near = 7;
    if (!r.adjusted(-Near, -Near, Near, Near).contains(w))
        return 0;
    int edges = 0;
    if (std::fabs(w.x() - r.left()) <= Near)
        edges |= 1;
    else if (std::fabs(w.x() - r.right()) <= Near)
        edges |= 2;
    if (std::fabs(w.y() - r.top()) <= Near)
        edges |= 4;
    else if (std::fabs(w.y() - r.bottom()) <= Near)
        edges |= 8;
    return edges;
}

bool Canvas::onSplit(QPointF w) const
{
    return m_view.mode == ViewMode::Split && std::fabs(toWidget({m_view.split * pictureSize().width(), 0}).x() - w.x()) < 8;
}

void Canvas::updateCursor(QPointF w)
{
    const int e = edgesAt(w);
    const QPointF at = toPicture(w);
    if (onSplit(w) || e == 1 || e == 2)
        setCursor(Qt::SizeHorCursor);
    else if (e == 4 || e == 8)
        setCursor(Qt::SizeVerCursor);
    else if (e == 5 || e == 10)
        setCursor(Qt::SizeFDiagCursor);
    else if (e)
        setCursor(Qt::SizeBDiagCursor);
    else if (cropVisible() && QRectF(m_crop.x, m_crop.y, m_crop.width, m_crop.height).contains(at))
        setCursor(Qt::SizeAllCursor);
    else if (cropVisible())
        setCursor(Qt::CrossCursor);
    else
        unsetCursor();
}

void Canvas::mousePressEvent(QMouseEvent *e)
{
    if (pictureSize().isEmpty())
        return;
    m_pressed = e->position();
    m_pressedCenter = m_center;
    m_pressedCrop = m_crop;
    m_edges = edgesAt(m_pressed);
    const QPointF at = toPicture(m_pressed);
    if (e->button() == Qt::MiddleButton || e->button() == Qt::RightButton)
        m_drag = Drag::Pan;
    else if (onSplit(m_pressed))
        m_drag = Drag::Split;
    else if (m_edges)
        m_drag = Drag::CropEdge;
    else if (cropVisible() && QRectF(m_crop.x, m_crop.y, m_crop.width, m_crop.height).contains(at)
             && (m_crop.width < m_source.width() || m_crop.height < m_source.height()))
        m_drag = Drag::CropMove;
    else if (cropVisible())
        m_drag = Drag::CropNew;
    else
        m_drag = Drag::Pan;
    if (m_drag == Drag::Pan)
        setCursor(Qt::ClosedHandCursor);
}

void Canvas::mouseMoveEvent(QMouseEvent *e)
{
    const QPointF w = e->position(), at = toPicture(w);
    const QSizeF s = pictureSize();
    emit hovered(QPoint(int(std::floor(at.x())), int(std::floor(at.y()))), QRectF(QPointF(), s).contains(at) && !s.isEmpty());
    const auto snap = [](double v, int grid, int limit) { return std::clamp(int(std::lround(v / grid)) * grid, 0, limit); };
    const QPointF moved = (w - m_pressed) * devicePixelRatioF() / effectiveZoom();
    const int gx = m_grid.width(), gy = m_grid.height();
    switch (m_drag) {
    case Drag::None: updateCursor(w); return;
    case Drag::Pan:
        m_center = m_pressedCenter - moved;
        requestView();
        return;
    case Drag::Split:
        m_view.split = std::clamp(at.x() / s.width(), 0.0, 1.0);
        requestView();
        return;
    case Drag::CropMove: {
        XvRect r = m_pressedCrop;
        r.x = snap(r.x + moved.x(), gx, m_source.width() - r.width);
        r.y = snap(r.y + moved.y(), gy, m_source.height() - r.height);
        m_crop = r;
        break;
    }
    case Drag::CropNew: {
        const QPointF from = toPicture(m_pressed);
        const int x0 = snap(std::min(from.x(), at.x()), gx, m_source.width()), x1 = snap(std::max(from.x(), at.x()), gx, m_source.width());
        const int y0 = snap(std::min(from.y(), at.y()), gy, m_source.height()), y1 = snap(std::max(from.y(), at.y()), gy, m_source.height());
        if (x1 - x0 < gx || y1 - y0 < gy || (w - m_pressed).manhattanLength() < 5)
            return;
        m_crop = {x0, y0, x1 - x0, y1 - y0};
        break;
    }
    case Drag::CropEdge: {
        int x0 = m_pressedCrop.x, x1 = x0 + m_pressedCrop.width, y0 = m_pressedCrop.y, y1 = y0 + m_pressedCrop.height;
        if (m_edges & 1)
            x0 = std::min(snap(x0 + moved.x(), gx, m_source.width()), x1 - gx);
        if (m_edges & 2)
            x1 = std::max(snap(x1 + moved.x(), gx, m_source.width()), x0 + gx);
        if (m_edges & 4)
            y0 = std::min(snap(y0 + moved.y(), gy, m_source.height()), y1 - gy);
        if (m_edges & 8)
            y1 = std::max(snap(y1 + moved.y(), gy, m_source.height()), y0 + gy);
        m_crop = {std::max(x0, 0), std::max(y0, 0), x1 - std::max(x0, 0), y1 - std::max(y0, 0)};
        break;
    }
    }
    update();
    emit cropEdited(m_crop);
}

void Canvas::mouseReleaseEvent(QMouseEvent *e)
{
    m_drag = Drag::None;
    updateCursor(e->position());
}

void Canvas::mouseDoubleClickEvent(QMouseEvent *e)
{
    if (e->button() != Qt::LeftButton || cropVisible() || pictureSize().isEmpty())
        return;
    m_center = toPicture(e->position());
    setZoom(m_zoom > 0 ? 0 : 1);
}

void Canvas::leaveEvent(QEvent *) { emit hovered({}, false); }
