#pragma once

#include "XvPicture.h"
#include "XvPixelExport.h"
#include "XvProcessor.h"

#include <cstddef>
#include <cstdint>
#include <memory>

namespace xv {

enum class XvChannel { Color, Y, U, V, Alpha };

struct XvRenderSettings {
    XvChannel channel = XvChannel::Color;
    bool showHdrAsSdr = true; // tone mapping; otherwise the PQ or HLG signal is shown as it is
    XvToneMapping tone;
    bool operator==(const XvRenderSettings &) const = default;
};

// Part of a picture in fractions of a pixel
struct XvRectF {
    double x = 0, y = 0, width = 0, height = 0;
};

// Draws pictures for an sRGB monitor.
class XVPIXEL_API XvRenderer {
public:
    XvRenderer();
    ~XvRenderer();
    // Draws `part` of the picture into width x height pixels of 4 bytes: blue, green, red, 255
    void render(const XvPicture &picture, const XvRenderSettings &settings, const XvRectF &part, int width, int height,
                uint8_t *bgra, ptrdiff_t stride);

private:
    struct Cache;
    std::unique_ptr<Cache> m_cache;
};

} // namespace xv
