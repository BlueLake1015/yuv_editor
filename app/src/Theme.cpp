#include "Theme.h"

#include <QApplication>
#include <QPainter>
#include <QPainterPath>
#include <QPalette>
#include <QStyleFactory>

#include <algorithm>
#include <cmath>

static void initResources() { Q_INIT_RESOURCE(app); } // not possible within a namespace

void Theme::apply(QApplication &app)
{
    initResources(); // they are in a static library
    app.setStyle(QStyleFactory::create(QStringLiteral("Fusion")));
    QPalette p;
    p.setColor(QPalette::Window, window);
    p.setColor(QPalette::WindowText, text);
    p.setColor(QPalette::Base, field);
    p.setColor(QPalette::AlternateBase, panel);
    p.setColor(QPalette::Text, text);
    p.setColor(QPalette::Button, raised);
    p.setColor(QPalette::ButtonText, text);
    p.setColor(QPalette::ToolTipBase, raised);
    p.setColor(QPalette::ToolTipText, text);
    p.setColor(QPalette::PlaceholderText, dim);
    p.setColor(QPalette::Highlight, accent);
    p.setColor(QPalette::HighlightedText, Qt::black);
    p.setColor(QPalette::Link, accent);
    p.setColor(QPalette::Light, line);
    p.setColor(QPalette::Mid, line);
    p.setColor(QPalette::Dark, field);
    p.setColor(QPalette::Shadow, Qt::black);
    for (const auto role : {QPalette::WindowText, QPalette::Text, QPalette::ButtonText})
        p.setColor(QPalette::Disabled, role, QColor(0x66, 0x66, 0x6a));
    app.setPalette(p);
    app.setStyleSheet(QStringLiteral(R"(
        QMenuBar { background: #1e1e1f; } QMenuBar::item { padding: 5px 9px; } QMenuBar::item:selected { background: #363639; border-radius: 3px; }
        QMenu { background: #27272a; border: 1px solid #444448; padding: 4px 0; }
        QMenu::item { padding: 5px 30px 5px 26px; } QMenu::item:selected { background: #35b5a7; color: black; }
        QMenu::item:disabled { color: #66666a; background: transparent; }
        QMenu::separator { height: 1px; background: #3a3a3d; margin: 4px 8px; }
        QToolTip { background: #363639; color: #dcdcde; border: 1px solid #505055; padding: 3px 5px; }
        QStatusBar { background: #1e1e1f; color: #96969b; } QStatusBar::item { border: 0; }
        QLineEdit, QComboBox, QSpinBox, QDoubleSpinBox { background: #171718; border: 1px solid #3a3a3d; border-radius: 3px; padding: 3px 5px; min-height: 18px; }
        QLineEdit:focus, QComboBox:focus, QSpinBox:focus, QDoubleSpinBox:focus { border-color: #35b5a7; }
        QComboBox::drop-down { border: 0; width: 18px; } QComboBox::down-arrow { image: url(:/down.png); width: 9px; height: 6px; }
        QSpinBox::up-button, QSpinBox::down-button, QDoubleSpinBox::up-button, QDoubleSpinBox::down-button { width: 0; border: 0; }
        QComboBox QAbstractItemView { background: #27272a; border: 1px solid #444448; outline: 0; }
        QPushButton { background: #363639; border: 1px solid #454549; border-radius: 3px; padding: 5px 12px; }
        QPushButton:hover { background: #404044; } QPushButton:pressed { background: #2c2c2f; } QPushButton:disabled { background: #2a2a2c; }
        QPushButton:focus { border-color: #35b5a7; }
        QPushButton#primary { background: #35b5a7; border-color: #35b5a7; color: #06110f; font-weight: 600; }
        QPushButton#primary:hover { background: #48c7b9; } QPushButton#primary:disabled { background: #2a2a2c; border-color: #3a3a3d; color: #66666a; }
        QToolButton { border: 1px solid transparent; border-radius: 3px; padding: 4px; }
        QToolButton:hover { background: #363639; } QToolButton:checked { background: #35b5a7; color: #06110f; }
        QToolButton#choice { background: #2b2b2e; border: 1px solid #3a3a3d; border-radius: 0; padding: 4px 10px; }
        QToolButton#choice:hover { background: #3a3a3d; } QToolButton#choice:checked { background: #35b5a7; color: #06110f; border-color: #35b5a7; }
        QToolButton#choice:disabled { color: #55555a; } QToolButton#choice:checked:disabled { background: #3a3a3d; }
        QCheckBox::indicator, QGroupBox::indicator { width: 13px; height: 13px; border: 1px solid #5c5c62; border-radius: 2px; background: #171718; }
        QCheckBox::indicator:checked, QGroupBox::indicator:checked { background: #35b5a7; border-color: #35b5a7; image: url(:/check.png); }
        QGroupBox { background: #27272a; border: 1px solid #323235; border-radius: 5px; margin-top: 0; padding: 30px 10px 3px 10px; }
        QGroupBox::title { subcontrol-origin: border; subcontrol-position: top left; padding: 8px 10px; font-weight: 600; color: #dcdcde; background: transparent; }
        QScrollArea { border: 0; } QScrollBar:vertical { background: transparent; width: 9px; }
        QScrollBar::handle:vertical { background: #47474c; border-radius: 4px; min-height: 28px; margin: 1px; }
        QScrollBar::handle:vertical:hover { background: #5c5c62; }
        QScrollBar::add-line, QScrollBar::sub-line { height: 0; } QScrollBar::add-page, QScrollBar::sub-page { background: transparent; }
        QProgressBar { background: #171718; border: 1px solid #3a3a3d; border-radius: 3px; height: 8px; text-align: center; }
        QProgressBar::chunk { background: #35b5a7; border-radius: 2px; }
        QSlider::groove:horizontal { height: 4px; background: #111112; border-radius: 2px; }
        QSlider::sub-page:horizontal { background: #35b5a7; border-radius: 2px; }
        QSlider::handle:horizontal { width: 12px; height: 12px; margin: -4px 0; border-radius: 6px; background: #e6e6e8; }
        QToolButton#link { color: #35b5a7; padding: 1px 0; border: 0; } QToolButton#link:hover { background: transparent; color: #5ad6c8; } QToolButton#link:checked { background: transparent; color: #35b5a7; }
        QLabel#dim { color: #96969b; } QLabel#warning { color: #f0b45a; }
    )"));
}

namespace {

void drawSymbol(QPainter &p, Symbol s) // in a square of 20 x 20
{
    const auto triangle = [&](qreal x, qreal width) {
        p.drawPolygon(QPolygonF({{x, 4.5}, {x + width, 10}, {x, 15.5}}));
    };
    const auto line = [&](qreal x) { p.drawRect(QRectF(x, 4.5, 2, 11)); };
    QPen stroke(p.brush().color(), 1.8, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin);
    switch (s) {
    case Symbol::Play: triangle(5.5, 10); break;
    case Symbol::Pause: p.drawRect(QRectF(5.5, 4.5, 3, 11)); p.drawRect(QRectF(11.5, 4.5, 3, 11)); break;
    case Symbol::Forward: line(5); triangle(9, 7); break;
    case Symbol::Back: p.translate(20, 0); p.scale(-1, 1); line(5); triangle(9, 7); break;
    case Symbol::End: triangle(3.5, 5.5); triangle(8.5, 5.5); line(14.5); break;
    case Symbol::Start: p.translate(20, 0); p.scale(-1, 1); triangle(3.5, 5.5); triangle(8.5, 5.5); line(14.5); break;
    case Symbol::Loop: {
        p.setPen(stroke);
        p.setBrush(Qt::NoBrush);
        QPainterPath path;
        path.moveTo(4, 10);
        path.arcTo(QRectF(4, 5, 6, 6), 180, -90);
        path.lineTo(14, 5);
        path.moveTo(16, 10);
        path.arcTo(QRectF(10, 9, 6, 6), 0, -90);
        path.lineTo(6, 15);
        p.drawPath(path);
        p.drawPolyline(QPolygonF({{12, 2.5}, {14.6, 5}, {12, 7.5}}));
        p.drawPolyline(QPolygonF({{8, 12.5}, {5.4, 15}, {8, 17.5}}));
        break;
    }
    case Symbol::MarkIn:
    case Symbol::MarkOut:
        if (s == Symbol::MarkOut) {
            p.translate(20, 0);
            p.scale(-1, 1);
        }
        p.setPen(stroke);
        p.setBrush(Qt::NoBrush);
        p.drawPolyline(QPolygonF({{9, 4}, {5.5, 4}, {5.5, 16}, {9, 16}}));
        p.drawLine(QPointF(9.5, 10), QPointF(15.5, 10));
        break;
    case Symbol::Open:
        p.setPen(stroke);
        p.setBrush(Qt::NoBrush);
        p.drawPolyline(QPolygonF({{3, 15.5}, {3, 4.5}, {8, 4.5}, {9.7, 6.7}, {16, 6.7}, {16, 9}}));
        p.drawPolygon(QPolygonF({{3, 15.5}, {5.7, 9}, {18, 9}, {15.5, 15.5}}));
        break;
    case Symbol::Export:
        p.setPen(stroke);
        p.setBrush(Qt::NoBrush);
        p.drawLine(QPointF(10, 12), QPointF(10, 3.5));
        p.drawPolyline(QPolygonF({{6.5, 6.8}, {10, 3.4}, {13.5, 6.8}}));
        p.drawPolyline(QPolygonF({{3.5, 11.5}, {3.5, 16.5}, {16.5, 16.5}, {16.5, 11.5}}));
        break;
    case Symbol::Fit:
        p.setPen(stroke);
        p.setBrush(Qt::NoBrush);
        for (int i = 0; i < 4; ++i) {
            p.drawPolyline(QPolygonF({{3.5, 7.5}, {3.5, 3.5}, {7.5, 3.5}}));
            p.translate(20, 0);
            p.rotate(90);
        }
        break;
    }
}

} // namespace

QIcon symbol(Symbol s)
{
    QIcon icon;
    const std::pair<QIcon::Mode, QColor> modes[] = {{QIcon::Normal, Theme::text}, {QIcon::Disabled, QColor(0x5a, 0x5a, 0x5e)}};
    for (const auto &[mode, color] : modes)
        for (const int size : {20, 40}) {
            QPixmap pixmap(size, size);
            pixmap.fill(Qt::transparent);
            QPainter p(&pixmap);
            p.setRenderHint(QPainter::Antialiasing);
            p.scale(size / 20.0, size / 20.0);
            p.setPen(Qt::NoPen);
            p.setBrush(color);
            drawSymbol(p, s);
            p.end();
            icon.addPixmap(pixmap, mode);
        }
    return icon;
}

// A frame with a luma plane and the two smaller chroma planes
QIcon appIcon()
{
    QIcon icon;
    for (const int size : {16, 24, 32, 48, 64, 128, 256}) {
        QPixmap pixmap(size, size);
        pixmap.fill(Qt::transparent);
        QPainter p(&pixmap);
        p.setRenderHint(QPainter::Antialiasing);
        p.scale(size / 64.0, size / 64.0);
        p.setPen(Qt::NoPen);
        p.setBrush(QColor(0x2a, 0x2a, 0x2d));
        p.drawRoundedRect(QRectF(2, 2, 60, 60), 13, 13);
        QLinearGradient luma(11, 0, 53, 0);
        luma.setColorAt(0, QColor(0x55, 0x55, 0x58));
        luma.setColorAt(1, Qt::white);
        p.setBrush(luma);
        p.drawRoundedRect(QRectF(11, 11, 42, 24), 3, 3);
        p.setBrush(QColor(0x3d, 0x8b, 0xf0));
        p.drawRoundedRect(QRectF(11, 39, 19.5, 14), 3, 3);
        p.setBrush(QColor(0xec, 0x5a, 0x4c));
        p.drawRoundedRect(QRectF(33.5, 39, 19.5, 14), 3, 3);
        p.setBrush(QColor(0x1e, 0x1e, 0x1f));
        p.drawPolygon(QPolygonF({{28, 16.5}, {38.5, 23}, {28, 29.5}}));
        p.end();
        icon.addPixmap(pixmap);
    }
    return icon;
}

QString fileSize(quint64 bytes)
{
    const char *units[] = {"bytes", "KB", "MB", "GB", "TB"};
    double v = double(bytes);
    int unit = 0;
    while (v >= 1000 && unit < 4) {
        v /= 1024;
        ++unit;
    }
    return QStringLiteral("%1 %2").arg(v, 0, 'f', unit == 0 || v >= 100 ? 0 : v >= 10 ? 1 : 2).arg(QLatin1String(units[unit]));
}

QString timeText(double seconds)
{
    const qint64 ms = std::isfinite(seconds) ? qint64(std::llround(std::max(seconds, 0.0) * 1000)) : 0;
    return QStringLiteral("%1:%2:%3.%4")
        .arg(ms / 3600000)
        .arg(ms / 60000 % 60, 2, 10, QLatin1Char('0'))
        .arg(ms / 1000 % 60, 2, 10, QLatin1Char('0'))
        .arg(ms % 1000, 3, 10, QLatin1Char('0'));
}
