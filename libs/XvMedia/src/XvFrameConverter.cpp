#include "XvFFmpeg.h"

#include <XvPixel/XvFormat.h>
#include <XvPixel/XvParallel.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <vector>

namespace xv {

std::string xvAvError(int code)
{
    char text[AV_ERROR_MAX_STRING_SIZE] = {};
    av_strerror(code, text, sizeof text);
    return text;
}

XvColorInfo xvColorOf(const AVFrame &f)
{
    XvColorInfo c;
    switch (f.colorspace) {
    case AVCOL_SPC_BT709: c.matrix = XvMatrix::BT709; break;
    case AVCOL_SPC_BT470BG:
    case AVCOL_SPC_SMPTE170M: c.matrix = XvMatrix::BT601; break;
    case AVCOL_SPC_BT2020_NCL:
    case AVCOL_SPC_BT2020_CL: c.matrix = XvMatrix::BT2020; break;
    case AVCOL_SPC_SMPTE240M: c.matrix = XvMatrix::SMPTE240M; break;
    case AVCOL_SPC_FCC: c.matrix = XvMatrix::FCC; break;
    case AVCOL_SPC_YCGCO: c.matrix = XvMatrix::YCgCo; break;
    default: break;
    }
    switch (f.color_primaries) {
    case AVCOL_PRI_BT709: c.primaries = XvPrimaries::BT709; break;
    case AVCOL_PRI_BT470M: c.primaries = XvPrimaries::BT470M; break;
    case AVCOL_PRI_BT470BG: c.primaries = XvPrimaries::BT601_625; break;
    case AVCOL_PRI_SMPTE170M:
    case AVCOL_PRI_SMPTE240M: c.primaries = XvPrimaries::BT601_525; break;
    case AVCOL_PRI_FILM: c.primaries = XvPrimaries::Film; break;
    case AVCOL_PRI_BT2020: c.primaries = XvPrimaries::BT2020; break;
    case AVCOL_PRI_SMPTE431: c.primaries = XvPrimaries::DciP3; break;
    case AVCOL_PRI_SMPTE432: c.primaries = XvPrimaries::DisplayP3; break;
    default: break;
    }
    switch (f.color_trc) {
    case AVCOL_TRC_BT709:
    case AVCOL_TRC_SMPTE170M:
    case AVCOL_TRC_SMPTE240M:
    case AVCOL_TRC_BT2020_10:
    case AVCOL_TRC_BT2020_12: c.transfer = XvTransfer::BT709; break;
    case AVCOL_TRC_GAMMA22: c.transfer = XvTransfer::Gamma22; break;
    case AVCOL_TRC_GAMMA28: c.transfer = XvTransfer::Gamma28; break;
    case AVCOL_TRC_LINEAR: c.transfer = XvTransfer::Linear; break;
    case AVCOL_TRC_IEC61966_2_1: c.transfer = XvTransfer::SRGB; break;
    case AVCOL_TRC_SMPTE2084: c.transfer = XvTransfer::PQ; break;
    case AVCOL_TRC_ARIB_STD_B67: c.transfer = XvTransfer::HLG; break;
    default: break;
    }
    c.range = f.color_range == AVCOL_RANGE_JPEG ? XvRange::Full : f.color_range == AVCOL_RANGE_MPEG ? XvRange::Limited : XvRange::Unknown;
    if (const char *name = av_get_pix_fmt_name(AVPixelFormat(f.format)); name && std::string(name).rfind("yuvj", 0) == 0)
        c.range = XvRange::Full;
    switch (f.chroma_location) {
    case AVCHROMA_LOC_LEFT: c.site = XvChromaSite::Left; break;
    case AVCHROMA_LOC_CENTER: c.site = XvChromaSite::Center; break;
    case AVCHROMA_LOC_TOPLEFT: c.site = XvChromaSite::TopLeft; break;
    case AVCHROMA_LOC_TOP: c.site = XvChromaSite::Top; break;
    case AVCHROMA_LOC_BOTTOMLEFT: c.site = XvChromaSite::BottomLeft; break;
    case AVCHROMA_LOC_BOTTOM: c.site = XvChromaSite::Bottom; break;
    default: break;
    }
    if (const AVFrameSideData *d = av_frame_get_side_data(&f, AV_FRAME_DATA_CONTENT_LIGHT_LEVEL))
        c.peakNits = reinterpret_cast<const AVContentLightMetadata *>(d->data)->MaxCLL;
    if (const AVFrameSideData *d = av_frame_get_side_data(&f, AV_FRAME_DATA_MASTERING_DISPLAY_METADATA); d && c.peakNits <= 0) {
        const auto *m = reinterpret_cast<const AVMasteringDisplayMetadata *>(d->data);
        if (m->has_luminance && m->max_luminance.den)
            c.peakNits = av_q2d(m->max_luminance);
    }
    return c;
}

namespace {

XvPicture fromYuv(const AVFrame &f, const AVPixFmtDescriptor &d, std::string &error)
{
    const bool chroma = d.nb_components >= 3, alpha = d.flags & AV_PIX_FMT_FLAG_ALPHA;
    const int depth = d.comp[0].depth;
    // Alpha is dropped if there is no format to write it, as with 4:1:1
    const bool keepAlpha = alpha && xvPlanarFormat(d.log2_chroma_w, d.log2_chroma_h, chroma, true, depth);
    if (!xvPlanarFormat(chroma ? d.log2_chroma_w : 0, chroma ? d.log2_chroma_h : 0, chroma, keepAlpha, depth)) {
        error = std::string("The pixel format ") + d.name + " is not supported";
        return {};
    }
    XvPicture out(f.width, f.height, depth, d.log2_chroma_w, d.log2_chroma_h, chroma, keepAlpha);
    const uint8_t *data[4] = {f.data[0], f.data[1], f.data[2], f.data[3]};
    const int lines[4] = {f.linesize[0], f.linesize[1], f.linesize[2], f.linesize[3]};
    for (int c = 0; c < 4; ++c) {
        if (!out.hasPlane(c))
            continue;
        const AVComponentDescriptor &from = d.comp[c == 3 ? d.nb_components - 1 : c];
        const int width = out.planeWidth(c);
        const bool swapped = d.flags & AV_PIX_FMT_FLAG_BE, bits = d.flags & AV_PIX_FMT_FLAG_BITSTREAM;
        xvParallelFor(out.planeHeight(c), 32, [&](int begin, int end) {
            for (int y = begin; y < end; ++y) {
                uint16_t *to = out.row(c, y);
                const uint8_t *p = data[from.plane] + ptrdiff_t(y) * lines[from.plane] + from.offset;
                if (!bits && from.depth == 8 && from.shift == 0) {
                    if (from.step == 1)
                        for (int x = 0; x < width; ++x)
                            to[x] = p[x];
                    else
                        for (int x = 0; x < width; ++x)
                            to[x] = p[x * from.step];
                } else if (!bits && !swapped && from.shift + from.depth <= 16 && from.step == 2 && from.depth > 8) {
                    const auto *words = reinterpret_cast<const uint16_t *>(p);
                    const int mask = (1 << from.depth) - 1;
                    for (int x = 0; x < width; ++x)
                        to[x] = uint16_t(words[x] >> from.shift & mask);
                } else {
                    av_read_image_line2(to, data, lines, &d, 0, y, c == 3 ? d.nb_components - 1 : c, width, 0, 2);
                }
            }
        });
    }
    return out;
}

// Is there a pixel that is not opaque? Entries of the palette that nothing uses do not count.
bool hasTransparent(const AVFrame &f, const uint32_t *colors)
{
    if (std::all_of(colors, colors + 256, [](uint32_t c) { return c >> 24 == 255; }))
        return false;
    for (int y = 0; y < f.height; ++y) {
        const uint8_t *index = f.data[0] + ptrdiff_t(y) * f.linesize[0];
        if (std::any_of(index, index + f.width, [&](uint8_t i) { return colors[i] >> 24 != 255; }))
            return true;
    }
    return false;
}

// Floating point samples that swscale does not know, limited to 0..1
bool fromFloat(const AVFrame &f, const AVPixFmtDescriptor &d, AVFrame &planes)
{
    if (!(d.flags & AV_PIX_FMT_FLAG_FLOAT) || !(d.flags & AV_PIX_FMT_FLAG_RGB) || d.comp[0].depth != 32)
        return false;
    const uint8_t *data[4] = {f.data[0], f.data[1], f.data[2], f.data[3]};
    const int lines[4] = {f.linesize[0], f.linesize[1], f.linesize[2], f.linesize[3]};
    const AVPixFmtDescriptor &to = *av_pix_fmt_desc_get(AVPixelFormat(planes.format));
    std::vector<float> line(size_t(f.width));
    for (int c = 0; c < 3; ++c)
        for (int y = 0; y < f.height; ++y) {
            av_read_image_line2(line.data(), data, lines, &d, 0, y, c, f.width, 0, 4);
            const int plane = to.comp[c].plane;
            auto *row = reinterpret_cast<uint16_t *>(planes.data[plane] + ptrdiff_t(y) * planes.linesize[plane]);
            for (int x = 0; x < f.width; ++x)
                row[x] = uint16_t(line[size_t(x)] > 0 ? std::min(line[size_t(x)], 1.0f) * 65535 + 0.5f : 0.0f); // NaN: 0
        }
    return true;
}

XvPicture fromRgb(const AVFrame &f, const AVPixFmtDescriptor &d)
{
    const bool palette = d.flags & AV_PIX_FMT_FLAG_PAL;
    const auto *colors = palette ? reinterpret_cast<const uint32_t *>(f.data[1]) : nullptr; // 0xAARRGGBB
    const bool alpha = palette ? hasTransparent(f, colors) : (d.flags & AV_PIX_FMT_FLAG_ALPHA) != 0;
    int depth = 8;
    for (int c = 0; c < d.nb_components && !palette; ++c)
        depth = std::max(depth, d.comp[c].depth);
    const int outDepth = depth <= 8 ? 10 : depth <= 10 ? 12 : depth <= 12 ? 14 : 16;
    const XvFormat *format = xvPlanarFormat(0, 0, true, alpha, outDepth);
    XvPicture out(f.width, f.height, format ? outDepth : 16, 0, 0, true, alpha);
    const uint8_t *data[4] = {f.data[0], f.data[1], f.data[2], f.data[3]};
    const int lines[4] = {f.linesize[0], f.linesize[1], f.linesize[2], f.linesize[3]};
    float scale[4];
    for (int c = 0; c < 4; ++c)
        scale[c] = 1.0f / float((1 << (palette || c >= d.nb_components ? 8 : d.comp[c].depth)) - 1);
    const float unit = float(1 << (out.depth() - 8)), top = float(out.maxValue());
    constexpr float Kr = 0.2126f, Kb = 0.0722f, Kg = 1 - Kr - Kb;
    xvParallelFor(f.height, 16, [&](int begin, int end) {
        std::vector<uint16_t> rgb(size_t(f.width) * 3);
        uint16_t *r = rgb.data(), *g = r + f.width, *b = g + f.width;
        for (int y = begin; y < end; ++y) {
            if (palette) {
                const uint8_t *index = f.data[0] + ptrdiff_t(y) * f.linesize[0];
                for (int x = 0; x < f.width; ++x) {
                    const uint32_t color = colors[index[x]];
                    r[x] = color >> 16 & 255, g[x] = color >> 8 & 255, b[x] = color & 255;
                }
            } else {
                for (int c = 0; c < 3; ++c)
                    av_read_image_line2(r + ptrdiff_t(c) * f.width, data, lines, &d, 0, y, c, f.width, 0, 2);
            }
            uint16_t *Y = out.row(0, y), *U = out.row(1, y), *V = out.row(2, y);
            for (int x = 0; x < f.width; ++x) {
                const float R = float(r[x]) * scale[0], G = float(g[x]) * scale[1], B = float(b[x]) * scale[2];
                const float luma = Kr * R + Kg * G + Kb * B;
                Y[x] = uint16_t((16 + 219 * luma) * unit + 0.5f);
                U[x] = uint16_t((128 + 224 * (B - luma) / (2 * (1 - Kb))) * unit + 0.5f);
                V[x] = uint16_t((128 + 224 * (R - luma) / (2 * (1 - Kr))) * unit + 0.5f);
            }
            if (alpha) {
                uint16_t *A = out.row(3, y);
                if (palette)
                    for (int x = 0; x < f.width; ++x)
                        A[x] = uint16_t(colors[f.data[0][ptrdiff_t(y) * f.linesize[0] + x]] >> 24);
                else
                    av_read_image_line2(A, data, lines, &d, 0, y, 3, f.width, 0, 2);
                for (int x = 0; x < f.width; ++x)
                    A[x] = uint16_t(float(A[x]) * scale[3] * top + 0.5f);
            }
        }
    });
    return out;
}

} // namespace

XvPicture XvFrameConverter::convert(const AVFrame &f, std::string &error)
{
    const AVPixFmtDescriptor *d = av_pix_fmt_desc_get(AVPixelFormat(f.format));
    if (!d || (d->flags & AV_PIX_FMT_FLAG_HWACCEL)) {
        error = "The decoder returned a picture without pixels";
        return {};
    }
    const bool special = (d->flags & (AV_PIX_FMT_FLAG_FLOAT | AV_PIX_FMT_FLAG_BAYER)) || d->comp[0].depth < 5 || d->comp[0].depth > 16
        || f.format == AV_PIX_FMT_XYZ12LE || f.format == AV_PIX_FMT_XYZ12BE;
    const bool rgb = (d->flags & (AV_PIX_FMT_FLAG_RGB | AV_PIX_FMT_FLAG_PAL)) || special;
    XvPicture picture;
    if (special && !(d->flags & AV_PIX_FMT_FLAG_PAL)) { // raw sensor data, floating point, 1 bit, ...
        if (!m_sws || m_width != f.width || m_height != f.height || m_format != f.format) {
            m_sws.reset(sws_getContext(f.width, f.height, AVPixelFormat(f.format), f.width, f.height, AV_PIX_FMT_GBRP16,
                                       SWS_BICUBIC | SWS_ACCURATE_RND, nullptr, nullptr, nullptr));
            m_width = f.width, m_height = f.height, m_format = f.format;
        }
        const XvAv<AVFrame> planes(av_frame_alloc());
        planes->format = AV_PIX_FMT_GBRP16;
        planes->width = f.width;
        planes->height = f.height;
        if (av_frame_get_buffer(planes.get(), 0) < 0
            || !(m_sws ? sws_scale(m_sws.get(), f.data, f.linesize, 0, f.height, planes->data, planes->linesize) > 0 : fromFloat(f, *d, *planes))) {
            error = std::string("The pixel format ") + d->name + " is not supported";
            return {};
        }
        picture = fromRgb(*planes, *av_pix_fmt_desc_get(AV_PIX_FMT_GBRP16));
    } else {
        picture = rgb ? fromRgb(f, *d) : fromYuv(f, *d, error);
    }
    if (!picture.isValid())
        return {};
    picture.color = xvColorOf(f);
    if (rgb) { // as fromRgb() has made it
        picture.color.matrix = XvMatrix::BT709;
        picture.color.range = XvRange::Limited;
        if (picture.color.primaries == XvPrimaries::Unknown)
            picture.color.primaries = XvPrimaries::BT709;
    }
    return picture;
}

XvOrientation xvOrientationOf(const int32_t *matrix)
{
    // [0] [1]: where an x axis goes to, [3] [4]: a y axis
    int32_t turned[9];
    std::copy(matrix, matrix + 9, turned);
    XvOrientation o;
    o.mirrored = double(matrix[0]) * matrix[4] - double(matrix[1]) * matrix[3] < 0;
    if (o.mirrored)
        turned[0] = -turned[0], turned[1] = -turned[1];
    if (const double angle = av_display_rotation_get(turned); !std::isnan(angle))
        o.turns = int(std::lround(-angle / 90)) & 3;
    return o;
}

XvPicture xvOriented(const XvPicture &p, XvOrientation orientation)
{
    if (!orientation.mirrored)
        return xvRotated(p, orientation.turns);
    XvPicture out(p.width(), p.height(), p.depth(), p.log2ChromaW(), p.log2ChromaH(), p.hasChroma(), p.hasAlpha());
    out.color = p.color;
    for (int plane = 0; plane < 4; ++plane)
        for (int y = 0; p.hasPlane(plane) && y < p.planeHeight(plane); ++y)
            std::reverse_copy(p.row(plane, y), p.row(plane, y) + p.planeWidth(plane), out.row(plane, y));
    return xvRotated(out, orientation.turns);
}

XvPicture xvRotated(const XvPicture &p, int turns)
{
    turns &= 3;
    if (!turns || !p.isValid())
        return p;
    const bool side = turns & 1;
    XvPicture out(side ? p.height() : p.width(), side ? p.width() : p.height(), p.depth(), side ? p.log2ChromaH() : p.log2ChromaW(),
                  side ? p.log2ChromaW() : p.log2ChromaH(), p.hasChroma(), p.hasAlpha());
    out.color = p.color;
    if (side) {
        if (p.color.site == XvChromaSite::Left || p.color.site == XvChromaSite::Unknown)
            out.color.site = XvChromaSite::Top;
        else if (p.color.site == XvChromaSite::Top)
            out.color.site = XvChromaSite::Left;
    }
    for (int plane = 0; plane < 4; ++plane) {
        if (!p.hasPlane(plane))
            continue;
        const int w = out.planeWidth(plane), h = out.planeHeight(plane);
        const ptrdiff_t stride = p.stride(plane);
        xvParallelFor(h, 32, [&](int begin, int end) {
            for (int y = begin; y < end; ++y) {
                uint16_t *to = out.row(plane, y);
                const uint16_t *from;
                ptrdiff_t step;
                if (turns == 1) // the left column from bottom to top becomes the first row
                    from = p.row(plane, w - 1) + y, step = -stride;
                else if (turns == 2)
                    from = p.row(plane, h - 1 - y) + w - 1, step = -1;
                else
                    from = p.row(plane, 0) + (h - 1 - y), step = stride;
                for (int x = 0; x < w; ++x, from += step)
                    to[x] = *from;
            }
        });
    }
    return out;
}

} // namespace xv
