#pragma once

#include <QColor>
#include <QIcon>
#include <QString>

class QApplication;

// Greys without a tint, so that they do not change how the colours of the video look
namespace Theme {
inline const QColor window{0x1e, 0x1e, 0x1f}, panel{0x27, 0x27, 0x29}, field{0x17, 0x17, 0x18}, line{0x3a, 0x3a, 0x3d}, raised{0x36, 0x36, 0x39},
    text{0xdc, 0xdc, 0xde}, dim{0x96, 0x96, 0x9b}, accent{0x35, 0xb5, 0xa7}, canvas{0x11, 0x11, 0x12};
void apply(QApplication &app);
}

enum class Symbol { Play, Pause, Back, Forward, Start, End, Loop, MarkIn, MarkOut, Open, Export, Fit };
QIcon symbol(Symbol s);
QIcon appIcon();
QString fileSize(quint64 bytes);   // "1.4 GB"
QString timeText(double seconds);  // "0:01:23.480"
