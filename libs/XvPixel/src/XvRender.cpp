#include "XvPixel/XvRender.h"

#include "XvColorPipeline.h"
#include "XvPixel/XvParallel.h"
#include "XvResample.h"

#include <algorithm>
#include <cmath>

namespace xv {

// The tables of the last picture are kept, because usually the next one is the same kind
struct XvRenderer::Cache {
    int width = 0, height = 0, depth = 0, log2W = 0, log2H = 0;
    XvColorInfo color;
    XvRenderSettings settings;
    std::unique_ptr<XvColorPipeline> pipeline;
};

XvRenderer::XvRenderer() : m_cache(std::make_unique<Cache>()) {}
XvRenderer::~XvRenderer() = default;

void XvRenderer::render(const XvPicture &picture, const XvRenderSettings &settings, const XvRectF &part, int width, int height, uint8_t *bgra,
                        ptrdiff_t stride)
{
    if (!picture.isValid() || width <= 0 || height <= 0)
        return;
    const double scaleX = part.width / width, scaleY = part.height / height;
    // Pixels stay sharp when the picture is enlarged
    const auto axis = [](int size, double scale, double start, int log2, int count) {
        const double step = 1 << log2;
        const double a = scale / step, b = (start + scale / 2) / step - 0.5;
        return xvMakeAxis(size, a, b, 0, count - 1, a > 1 ? XvFilter::Area : XvFilter::Nearest);
    };
    const int plane = settings.channel == XvChannel::Y ? 0 : settings.channel == XvChannel::U ? 1 : settings.channel == XvChannel::V ? 2 : 3;
    const bool color = settings.channel == XvChannel::Color;
    const int first = color ? 0 : plane;
    const bool chromaFirst = first == 1 || first == 2;

    const XvAxis x = axis(width, scaleX, part.x, chromaFirst ? picture.log2ChromaW() : 0, picture.planeWidth(first));
    const XvAxis y = axis(height, scaleY, part.y, chromaFirst ? picture.log2ChromaH() : 0, picture.planeHeight(first));
    XvAxis cx, cy;
    if (color) {
        if (picture.hasChroma()) {
            cx = axis(width, scaleX, part.x, picture.log2ChromaW(), picture.planeWidth(1));
            cy = axis(height, scaleY, part.y, picture.log2ChromaH(), picture.planeHeight(1));
        }
        Cache &c = *m_cache;
        if (!c.pipeline || c.width != picture.width() || c.height != picture.height() || c.depth != picture.depth()
            || !(c.color == picture.color) || !(c.settings == settings)) {
            c.width = picture.width(), c.height = picture.height(), c.depth = picture.depth();
            c.color = picture.color;
            c.settings = settings;
            c.pipeline = std::make_unique<XvColorPipeline>(xvResolveColor(c.color, c.width, c.height), c.depth, settings);
        }
    }

    xvParallelFor(height, 8, [&](int begin, int end) {
        constexpr int Block = 8;
        std::vector<float> rows(size_t(width) * Block * 3);
        float *const planes[3] = {rows.data(), rows.data() + size_t(width) * Block, rows.data() + size_t(width) * Block * 2};
        for (int from = begin; from < end; from += Block) {
            const int to = std::min(from + Block, end);
            if (!color && !picture.hasPlane(first)) { // no alpha: opaque; no chroma: neutral
                std::ranges::fill(rows, first == 3 ? 255.0f : 128.0f);
            } else {
                xvResampleRows(picture.row(first, 0), picture.stride(first), x, y, from, to, planes[0], width);
            }
            if (color && picture.hasChroma()) {
                xvResampleRows(picture.row(1, 0), picture.stride(1), cx, cy, from, to, planes[1], width);
                xvResampleRows(picture.row(2, 0), picture.stride(2), cx, cy, from, to, planes[2], width);
            } else if (color) {
                std::fill_n(planes[1], size_t(width) * Block * 2, float(1 << (picture.depth() - 1)));
            }
            for (int i = from; i < to; ++i) {
                float *const r = planes[0] + size_t(i - from) * size_t(width), *g = planes[1] + size_t(i - from) * size_t(width),
                             *b = planes[2] + size_t(i - from) * size_t(width);
                if (color) {
                    m_cache->pipeline->run(r, g, b, width);
                } else {
                    if (picture.hasPlane(first)) {
                        const float k = 255.0f / float(picture.maxValue());
                        for (int n = 0; n < width; ++n)
                            r[n] *= k;
                    }
                    g = b = r;
                }
                uint8_t *out = bgra + ptrdiff_t(i) * stride;
                const auto byte = [](float v) { return uint8_t(std::clamp(v + 0.5f, 0.0f, 255.0f)); };
                for (int n = 0; n < width; ++n) {
                    out[4 * n] = byte(b[n]);
                    out[4 * n + 1] = byte(g[n]);
                    out[4 * n + 2] = byte(r[n]);
                    out[4 * n + 3] = 255;
                }
            }
        }
    });
}

} // namespace xv
