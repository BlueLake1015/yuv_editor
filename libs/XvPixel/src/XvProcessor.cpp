#include "XvPixel/XvProcessor.h"

#include "XvColorPipeline.h"
#include "XvPixel/XvParallel.h"
#include "XvResample.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <vector>

namespace xv {

const char *xvName(XvFilter v)
{
    switch (v) {
    case XvFilter::Nearest: return "Nearest";
    case XvFilter::Bilinear: return "Bilinear";
    case XvFilter::Bicubic: return "Bicubic";
    case XvFilter::Lanczos: return "Lanczos";
    case XvFilter::Area: return "Area average";
    }
    return "";
}

const char *xvName(XvRounding v)
{
    switch (v) {
    case XvRounding::Nearest: return "Round";
    case XvRounding::Truncate: return "Truncate (drop the low bits)";
    case XvRounding::Ordered: return "Ordered dither";
    case XvRounding::ErrorDiffusion: return "Error diffusion";
    }
    return "";
}

const char *xvName(XvToneCurve v)
{
    switch (v) {
    case XvToneCurve::BT2390: return "BT.2390";
    case XvToneCurve::Mobius: return "Mobius";
    case XvToneCurve::Hable: return "Hable";
    case XvToneCurve::Reinhard: return "Reinhard";
    case XvToneCurve::Clip: return "Clip";
    }
    return "";
}

namespace {

constexpr int RowsPerPart = 16;

XvRect cropOf(const XvRect &wanted, int width, int height)
{
    if (wanted.isEmpty())
        return {0, 0, width, height};
    XvRect r;
    r.x = std::clamp(wanted.x, 0, width - 1);
    r.y = std::clamp(wanted.y, 0, height - 1);
    r.width = std::clamp(wanted.width, 1, width - r.x);
    r.height = std::clamp(wanted.height, 1, height - r.y);
    return r;
}

struct Site {
    double x, y; // of the first chroma sample, in luma pixels
};

Site siteOf(XvChromaSite site, int log2W, int log2H)
{
    const double right = (1 << log2W) - 1, bottom = (1 << log2H) - 1;
    const bool left = site == XvChromaSite::Left || site == XvChromaSite::TopLeft || site == XvChromaSite::BottomLeft;
    const bool top = site == XvChromaSite::Top || site == XvChromaSite::TopLeft;
    const bool low = site == XvChromaSite::Bottom || site == XvChromaSite::BottomLeft;
    return {left ? 0 : right / 2, top ? 0 : low ? bottom : bottom / 2};
}

// Thresholds from -0.5 to 0.5 in an order that hides the pattern
float orderedThreshold(int x, int y)
{
    unsigned v = 0;
    for (int bit = 2; bit >= 0; --bit) {
        const unsigned a = unsigned(x >> (2 - bit)) & 1, b = unsigned(y >> (2 - bit)) & 1;
        v |= ((a ^ b) << 1 | b) << (2 * bit);
    }
    return (float(v) + 0.5f) / 64 - 0.5f;
}

struct Quantizer {
    int maximum;
    XvRounding rounding;
    float thresholds[8][8];

    Quantizer(int depth, XvRounding r) : maximum((1 << depth) - 1), rounding(r)
    {
        for (int y = 0; y < 8; ++y)
            for (int x = 0; x < 8; ++x)
                thresholds[y][x] = orderedThreshold(x, y);
    }

    void row(const float *in, uint16_t *out, int count, int y) const
    {
        const float top = float(maximum);
        if (rounding == XvRounding::Ordered) {
            const float *t = thresholds[y & 7];
            for (int i = 0; i < count; ++i)
                out[i] = uint16_t(std::clamp(in[i] + t[i & 7] + 0.5f, 0.0f, top + 0.5f));
            return;
        }
        // The small amount keeps integers that the arithmetic ends just below. 16 to 8 bit has steps of 1/256.
        const float add = rounding == XvRounding::Truncate ? 1.0f / 1024 : 0.5f;
        for (int i = 0; i < count; ++i)
            out[i] = uint16_t(std::clamp(in[i] + add, 0.0f, top + 0.5f));
    }

    // Floyd-Steinberg; needs all rows of a plane in order
    void diffuse(const float *in, ptrdiff_t stride, XvPicture &picture, int plane) const
    {
        const int width = picture.planeWidth(plane), height = picture.planeHeight(plane);
        std::vector<float> now(size_t(width) + 2, 0.0f), next(size_t(width) + 2, 0.0f);
        for (int y = 0; y < height; ++y, in += stride) {
            uint16_t *out = picture.row(plane, y);
            const bool back = y & 1;
            const int step = back ? -1 : 1;
            for (int n = 0; n < width; ++n) {
                const int x = back ? width - 1 - n : n;
                const float v = std::clamp(in[x] + now[size_t(x + 1)], 0.0f, float(maximum));
                const float q = std::floor(v + 0.5f), error = v - q;
                out[x] = uint16_t(q);
                now[size_t(x + 1 + step)] += error * (7.0f / 16);
                next[size_t(x + 1 - step)] += error * (3.0f / 16);
                next[size_t(x + 1)] += error * (5.0f / 16);
                next[size_t(x + 1 + step)] += error * (1.0f / 16);
            }
            now.swap(next);
            std::ranges::fill(next, 0.0f);
        }
    }
};

struct FloatPlane {
    FloatPlane(int width, int height) : stride((width + 15) / 16 * 16), samples(new float[size_t(stride) * size_t(height)]) {}
    float *row(int y) const { return samples.get() + ptrdiff_t(y) * stride; }
    ptrdiff_t stride;
    std::unique_ptr<float[]> samples;
};

} // namespace

XvOutputDescription xvDescribeOutput(int width, int height, const XvColorInfo &color, const XvProcessSettings &s)
{
    XvOutputDescription d;
    const XvRect crop = cropOf(s.crop, width, height);
    d.width = s.width > 0 ? s.width : crop.width;
    d.height = s.height > 0 ? s.height : crop.height;
    const XvColorInfo from = xvResolveColor(color, width, height);
    d.color = xvOverrideColor(from, s.color);
    d.colorConverted = XvColorPipeline::isNeeded(from, d.color);
    if (d.colorConverted) {
        d.toneMapped = XvColorPipeline(from, 10, d.color, 10, s.tone).toneMapped();
        const double white = s.tone.sdrWhite > 0 ? s.tone.sdrWhite : 203;
        if (d.color.transfer == XvTransfer::HLG)
            d.color.peakNits = 1000;
        else if (!d.color.isHdr())
            d.color.peakNits = 0;
        else if (from.transfer == XvTransfer::HLG)
            d.color.peakNits = s.tone.sourcePeak > 0 ? s.tone.sourcePeak : 1000;
        else if (!from.isHdr())
            d.color.peakNits = std::max(white, s.tone.expandedPeak);
    }
    return d;
}

std::optional<XvPreview> xvPreviewOf(const XvProcessSettings &s, int sourceWidth, int sourceHeight, const XvRectF &visible, int width, int height)
{
    if (sourceWidth <= 0 || sourceHeight <= 0 || width <= 0 || height <= 0 || visible.width <= 0 || visible.height <= 0)
        return {};
    XvPreview p;
    p.settings = s;
    const XvRect crop = cropOf(s.crop, sourceWidth, sourceHeight);
    p.wholeWidth = s.width > 0 ? s.width : crop.width;
    p.wholeHeight = s.height > 0 ? s.height : crop.height;
    const double zoom = std::max(width / visible.width, height / visible.height);
    p.reduced = zoom < 0.999;
    // Otherwise the samples would not be the same
    if (!p.reduced && (p.wholeWidth != crop.width || p.wholeHeight != crop.height || s.rounding == XvRounding::ErrorDiffusion))
        return {};

    // The part of the source, with some more pixels for the filters
    struct Part {
        int first, size;      // in the source
        double start, length; // in the whole result
        int result;
    };
    const auto partOf = [&](double from, double length, int cropSize, int whole) {
        const double scale = double(cropSize) / whole, more = p.reduced ? 4 * scale / zoom : 32;
        const double low = std::clamp(from, 0.0, double(whole)) * scale - more, high = std::clamp(from + length, 0.0, double(whole)) * scale + more;
        int first = std::clamp(int(std::floor(low)), 0, cropSize - 1), last = std::clamp(int(std::ceil(high)), first + 1, cropSize);
        if (p.reduced) {
            // Of some positions the one where the pixels are closest to those of the screen, because the picture would get blurred
            const auto closest = [&](int at, int step, int end, double zero) {
                int best = at;
                double least = 1;
                for (int i = 0, v = at; i < 24 && v != end + step; ++i, v += step) {
                    const double pixels = (v / scale - zero) * zoom, off = std::fabs(pixels - std::round(pixels));
                    if (off < least - 1e-9)
                        least = off, best = v;
                }
                return best;
            };
            first = closest(first, -1, 0, from);
            last = closest(last, 1, cropSize, first / scale);
        } else {
            // Chroma samples and the 8x8 pattern of dithering stay where they are, also with a quarter of the chroma columns
            first = first / 32 * 32;
        }
        Part part{first, last - first, first / scale, (last - first) / scale, last - first};
        if (p.reduced)
            part.result = std::max(1, int(std::lround(part.length * zoom)));
        return part;
    };
    const Part x = partOf(visible.x, visible.width, crop.width, p.wholeWidth), y = partOf(visible.y, visible.height, crop.height, p.wholeHeight);
    if (double(x.result) * y.result > 0.75 * p.wholeWidth * p.wholeHeight)
        return {};
    p.settings.crop = {crop.x + x.first, crop.y + y.first, x.size, y.size};
    p.settings.width = x.result;
    p.settings.height = y.result;
    if (x.result < x.size && y.result < y.size)
        p.settings.filter = XvFilter::Area; // as XvRenderer does it with the whole result
    p.area = {x.start, y.start, x.length, y.length};
    return p;
}

// Everything that is the same for all pictures of a video
struct XvProcessor::Plan {
    int width, height, depth, log2W, log2H;
    bool chroma, alpha;
    XvColorInfo color;

    XvOutputDescription out;
    int outDepth, outLog2W, outLog2H;
    bool outChroma, outAlpha;
    bool unchanged = false;

    XvAxis lumaX, lumaY, chromaX, chromaY; // from the source to the result; with a colour conversion to full resolution
    XvAxis lessX, lessY;                   // from there to the chroma planes of the result
    float gain[4], offset[4];              // code values without a colour conversion
    std::unique_ptr<XvColorPipeline> pipeline;
    Quantizer quantizer{8, XvRounding::Nearest};

    bool fits(const XvPicture &p) const
    {
        return p.width() == width && p.height() == height && p.depth() == depth && p.hasChroma() == chroma && p.hasAlpha() == alpha
            && p.log2ChromaW() == log2W && p.log2ChromaH() == log2H && p.color == color;
    }
    void convertPlane(const XvPicture &source, XvPicture &result, int plane) const;
    void convertRows(const XvPicture &source, int begin, int end, float *const planes[3], ptrdiff_t stride) const;
    void convertColors(const XvPicture &source, XvPicture &result) const;
};

XvProcessor::XvProcessor(XvProcessSettings settings) : m_settings(std::move(settings)) {}
XvProcessor::~XvProcessor() = default;

std::shared_ptr<const XvProcessor::Plan> XvProcessor::planFor(const XvPicture &source) const
{
    const std::lock_guard lock(m_mutex);
    if (m_plan && m_plan->fits(source))
        return m_plan;
    const auto plan = std::make_shared<Plan>();
    Plan &p = *plan;
    p.width = source.width();
    p.height = source.height();
    p.depth = source.depth();
    p.log2W = source.log2ChromaW();
    p.log2H = source.log2ChromaH();
    p.chroma = source.hasChroma();
    p.alpha = source.hasAlpha();
    p.color = source.color;

    const XvFormat *format = m_settings.format;
    p.out = xvDescribeOutput(p.width, p.height, p.color, m_settings);
    p.outDepth = format ? format->depth : p.depth;
    p.outChroma = format ? format->hasChroma() : p.chroma;
    p.outAlpha = format ? format->hasAlpha() : p.alpha;
    p.outLog2W = !p.outChroma ? 0 : format ? format->log2ChromaW : p.log2W;
    p.outLog2H = !p.outChroma ? 0 : format ? format->log2ChromaH : p.log2H;
    p.quantizer = Quantizer(p.outDepth, m_settings.rounding);

    const XvColorInfo from = xvResolveColor(p.color, p.width, p.height);
    const XvRect crop = cropOf(m_settings.crop, p.width, p.height);
    const bool sameSite = from.site == p.out.color.site || (p.outLog2W == 0 && p.outLog2H == 0);
    p.unchanged = crop == XvRect{0, 0, p.width, p.height} && p.out.width == p.width && p.out.height == p.height && p.outDepth == p.depth
        && p.outChroma == p.chroma && p.outAlpha == p.alpha && p.outLog2W == p.log2W && p.outLog2H == p.log2H && !p.out.colorConverted
        && from.range == p.out.color.range && sameSite;
    if (p.unchanged)
        return m_plan = plan;

    const double scaleX = double(crop.width) / p.out.width, scaleY = double(crop.height) / p.out.height;
    p.lumaX = xvMakeAxis(p.out.width, scaleX, crop.x + scaleX / 2 - 0.5, crop.x, crop.x + crop.width - 1, m_settings.filter);
    p.lumaY = xvMakeAxis(p.out.height, scaleY, crop.y + scaleY / 2 - 0.5, crop.y, crop.y + crop.height - 1, m_settings.filter);

    // Every chroma sample has a position in the source picture; from there follows which source samples it consists of
    if (p.chroma && p.outChroma) {
        const bool full = p.out.colorConverted;
        const int w = full ? 0 : p.outLog2W, h = full ? 0 : p.outLog2H;
        const Site in = siteOf(from.site, p.log2W, p.log2H), result = siteOf(p.out.color.site, w, h);
        const double inW = 1 << p.log2W, inH = 1 << p.log2H;
        p.chromaX = xvMakeAxis(-(-p.out.width >> w), (1 << w) * scaleX / inW, (crop.x + (result.x + 0.5) * scaleX - 0.5 - in.x) / inW,
                               crop.x >> p.log2W, (crop.x + crop.width - 1) >> p.log2W, m_settings.filter);
        p.chromaY = xvMakeAxis(-(-p.out.height >> h), (1 << h) * scaleY / inH, (crop.y + (result.y + 0.5) * scaleY - 0.5 - in.y) / inH,
                               crop.y >> p.log2H, (crop.y + crop.height - 1) >> p.log2H, m_settings.filter);
    }
    if (p.out.colorConverted) {
        p.pipeline = std::make_unique<XvColorPipeline>(from, p.depth, p.out.color, p.outDepth, m_settings.tone);
        const Site result = siteOf(p.out.color.site, p.outLog2W, p.outLog2H);
        p.lessX = xvMakeAxis(-(-p.out.width >> p.outLog2W), 1 << p.outLog2W, result.x, 0, p.out.width - 1, XvFilter::Bilinear);
        p.lessY = xvMakeAxis(-(-p.out.height >> p.outLog2H), 1 << p.outLog2H, result.y, 0, p.out.height - 1, XvFilter::Bilinear);
    }
    const XvCodeScale a = xvCodeScale(from.range, p.depth), b = xvCodeScale(p.out.color.range, p.outDepth);
    p.gain[0] = float(b.lumaScale / a.lumaScale);
    p.offset[0] = float(b.lumaOffset - a.lumaOffset * b.lumaScale / a.lumaScale);
    p.gain[1] = p.gain[2] = float(b.chromaScale / a.chromaScale);
    p.offset[1] = p.offset[2] = float(b.chromaOffset - a.chromaOffset * b.chromaScale / a.chromaScale);
    p.gain[3] = float(double((1 << p.outDepth) - 1) / ((1 << p.depth) - 1)); // alpha always uses all values
    p.offset[3] = 0;
    return m_plan = plan;
}

void XvProcessor::Plan::convertPlane(const XvPicture &source, XvPicture &result, int plane) const
{
    const bool isChroma = plane == 1 || plane == 2;
    const XvAxis &x = isChroma ? chromaX : lumaX, &y = isChroma ? chromaY : lumaY;
    const float g = gain[plane], o = offset[plane];
    if (x.copy && y.copy && g == 1 && o == 0 && depth == outDepth) {
        xvParallelFor(y.size, 64, [&](int begin, int end) {
            for (int i = begin; i < end; ++i)
                std::memcpy(result.row(plane, i), source.row(plane, y.first[size_t(i)]) + x.first[0], size_t(x.size) * 2);
        });
        return;
    }
    const auto adjust = [g, o](float *row, int count) {
        if (g != 1 || o != 0)
            for (int i = 0; i < count; ++i)
                row[i] = row[i] * g + o;
    };
    if (quantizer.rounding == XvRounding::ErrorDiffusion) {
        const FloatPlane all(x.size, y.size);
        xvParallelFor(y.size, RowsPerPart, [&](int begin, int end) {
            xvResampleRows(source.row(plane, 0), source.stride(plane), x, y, begin, end, all.row(begin), all.stride);
            for (int i = begin; i < end; ++i)
                adjust(all.row(i), x.size);
        });
        quantizer.diffuse(all.row(0), all.stride, result, plane);
        return;
    }
    xvParallelFor(y.size, RowsPerPart, [&](int begin, int end) {
        constexpr int Block = 16; // rows that fit into the cache
        std::vector<float> rows(size_t(x.size) * Block);
        for (int first = begin; first < end; first += Block) {
            const int last = std::min(first + Block, end);
            xvResampleRows(source.row(plane, 0), source.stride(plane), x, y, first, last, rows.data(), x.size);
            for (int i = first; i < last; ++i) {
                float *row = rows.data() + size_t(i - first) * size_t(x.size);
                adjust(row, x.size);
                quantizer.row(row, result.row(plane, i), x.size, i);
            }
        }
    });
}

// Rows [begin, end) with full chroma resolution in the colours of the result
void XvProcessor::Plan::convertRows(const XvPicture &source, int begin, int end, float *const planes[3], ptrdiff_t stride) const
{
    xvResampleRows(source.row(0, 0), source.stride(0), lumaX, lumaY, begin, end, planes[0], stride);
    for (int p = 1; p < 3; ++p) {
        if (chroma && outChroma)
            xvResampleRows(source.row(p, 0), source.stride(p), chromaX, chromaY, begin, end, planes[p], stride);
        else
            std::fill_n(planes[p], size_t(stride) * size_t(end - begin), float(1 << (depth - 1)));
    }
    for (int i = 0; i < end - begin; ++i)
        pipeline->run(planes[0] + i * stride, planes[1] + i * stride, planes[2] + i * stride, out.width);
}

void XvProcessor::Plan::convertColors(const XvPicture &source, XvPicture &result) const
{
    const int w = out.width, h = out.height;
    const bool less = outLog2W || outLog2H;
    if (quantizer.rounding == XvRounding::ErrorDiffusion) { // needs whole planes
        const FloatPlane a(w, h), b(w, h), c(w, h);
        xvParallelFor(h, RowsPerPart, [&](int begin, int end) {
            float *const planes[3] = {a.row(begin), b.row(begin), c.row(begin)};
            convertRows(source, begin, end, planes, a.stride);
        });
        quantizer.diffuse(a.row(0), a.stride, result, 0);
        for (int p = 1; p < 3 && outChroma; ++p) {
            const FloatPlane &from = p == 1 ? b : c;
            const FloatPlane small(result.planeWidth(p), result.planeHeight(p));
            xvParallelFor(result.planeHeight(p), RowsPerPart, [&](int begin, int end) {
                xvResampleRows(from.row(0), 0, from.stride, lessX, lessY, begin, end, small.row(begin), small.stride);
            });
            quantizer.diffuse(small.row(0), small.stride, result, p);
        }
        return;
    }
    // Strips that fit into the cache of a core. They have the additional rows that the chroma filter needs.
    constexpr int Strip = 32;
    const ptrdiff_t stride = (w + 15) / 16 * 16;
    xvParallelFor((h + Strip - 1) / Strip, 1, [&](int firstStrip, int lastStrip) {
        thread_local std::vector<float> memory, small;
        for (int strip = firstStrip; strip < lastStrip; ++strip) {
            const int begin = strip * Strip, end = std::min(begin + Strip, h);
            const int chromaBegin = begin >> outLog2H, chromaEnd = -(-end >> outLog2H);
            int top = begin, bottom = end;
            if (outChroma && less) {
                top = std::min(top, lessY.first[size_t(chromaBegin)]);
                bottom = std::max(bottom, lessY.first[size_t(chromaEnd - 1)] + lessY.taps);
            }
            const size_t plane = size_t(stride) * size_t(bottom - top);
            if (memory.size() < plane * 3)
                memory.resize(plane * 3);
            float *const planes[3] = {memory.data(), memory.data() + plane, memory.data() + plane * 2};
            convertRows(source, top, bottom, planes, stride);
            for (int i = begin; i < end; ++i)
                quantizer.row(planes[0] + (i - top) * stride, result.row(0, i), w, i);
            for (int p = 1; p < 3 && outChroma; ++p) {
                const int columns = result.planeWidth(p);
                const float *from = planes[p] + (begin - top) * stride;
                ptrdiff_t step = stride;
                if (less) {
                    if (small.size() < size_t(columns) * Strip)
                        small.resize(size_t(columns) * Strip);
                    xvResampleRows(planes[p], top, stride, lessX, lessY, chromaBegin, chromaEnd, small.data(), columns);
                    from = small.data();
                    step = columns;
                }
                for (int i = chromaBegin; i < chromaEnd; ++i)
                    quantizer.row(from + (i - chromaBegin) * step, result.row(p, i), columns, i);
            }
        }
    });
}

bool XvProcessor::isSlow(const XvPicture &source) const { return source.isValid() && planFor(source)->out.colorConverted; }

XvPicture XvProcessor::process(const XvPicture &source) const
{
    if (!source.isValid())
        return {};
    const auto plan = planFor(source);
    if (plan->unchanged) {
        XvPicture same = source;
        same.color = plan->out.color;
        return same;
    }
    XvPicture result(plan->out.width, plan->out.height, plan->outDepth, plan->outLog2W, plan->outLog2H, plan->outChroma, plan->outAlpha);
    result.color = plan->out.color;
    if (plan->out.colorConverted) {
        plan->convertColors(source, result);
    } else {
        plan->convertPlane(source, result, 0);
        for (int p = 1; p < 3 && plan->outChroma; ++p) {
            if (plan->chroma)
                plan->convertPlane(source, result, p);
            else
                result.fill(p, uint16_t(1 << (plan->outDepth - 1)));
        }
    }
    if (plan->outAlpha) {
        if (plan->alpha)
            plan->convertPlane(source, result, 3);
        else
            result.fill(3, uint16_t(result.maxValue()));
    }
    return result;
}

} // namespace xv
