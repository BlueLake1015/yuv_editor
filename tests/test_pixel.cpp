// Tests of XvPixel. The layout of the formats is compared with FFmpeg.

#include "check.h"

#include <XvPixel/XvFormat.h>
#include <XvPixel/XvParallel.h>
#include <XvPixel/XvPicture.h>
#include <XvPixel/XvProcessor.h>
#include <XvPixel/XvRender.h>

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavutil/imgutils.h>
#include <libavutil/pixdesc.h>
}

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstring>
#include <random>
#include <set>

using namespace xv;

namespace {

std::mt19937 random32(1);

XvPicture noise(int w, int h, const XvFormat &f)
{
    XvPicture p(w, h, f.depth, f.log2ChromaW, f.log2ChromaH, f.hasChroma(), f.hasAlpha());
    for (int c = 0; c < 4; ++c)
        for (int y = 0; p.hasPlane(c) && y < p.planeHeight(c); ++y)
            for (int x = 0; x < p.planeWidth(c); ++x)
                p.row(c, y)[x] = uint16_t(random32() & unsigned(p.maxValue()));
    return p;
}

bool equal(const XvPicture &a, const XvPicture &b)
{
    if (a.width() != b.width() || a.height() != b.height() || a.depth() != b.depth())
        return false;
    for (int c = 0; c < 4; ++c) {
        if (a.hasPlane(c) != b.hasPlane(c))
            return false;
        for (int y = 0; a.hasPlane(c) && y < a.planeHeight(c); ++y)
            if (std::memcmp(a.row(c, y), b.row(c, y), size_t(a.planeWidth(c)) * 2))
                return false;
    }
    return true;
}

XvPicture plain(int w, int h, const char *format, int y, int u, int v)
{
    const XvFormat &f = *xvFindFormat(format);
    XvPicture p(w, h, f.depth, f.log2ChromaW, f.log2ChromaH, f.hasChroma(), f.hasAlpha());
    p.fill(0, uint16_t(y));
    if (p.hasChroma())
        p.fill(1, uint16_t(u)), p.fill(2, uint16_t(v));
    if (p.hasAlpha())
        p.fill(3, uint16_t(p.maxValue()));
    return p;
}

void formats()
{
    std::set<std::string> names;
    for (const XvFormat &f : xvFormats()) {
        CHECK(names.insert(f.id).second, "%s twice", f.id.c_str());
        CHECK(xvFindFormat(f.id) == &f, "%s", f.id.c_str());
        CHECK(!f.name.empty() && !f.group.empty() && f.components[0].plane == 0, "%s", f.id.c_str());
    }
    for (const XvFormat &f : xvFormats())
        for (const std::string &a : f.aliases)
            CHECK(names.insert(a).second, "alias %s of %s twice", a.c_str(), f.id.c_str());
    std::printf("%zu formats\n", xvFormats().size());

    const std::pair<const char *, double> bits[] = {{"yuv420p", 12}, {"yuv420p10le", 24}, {"nv12", 12},    {"p010le", 24},
                                                    {"yuyv422", 16}, {"v210", 128.0 / 6}, {"nv15", 15},    {"xv30le", 32},
                                                    {"gray", 8},     {"yuv410p", 9},      {"y41p", 12},    {"yuva444p", 32},
                                                    {"imc3", 16},    {"imc4", 12},        {"yuv444p10packed", 30}};
    for (const auto &[id, expected] : bits)
        CHECK(std::fabs(xvFindFormat(id)->bitsPerPixel() - expected) < 1e-9, "%s: %f", id, xvFindFormat(id)->bitsPerPixel());

    const std::tuple<const char *, int, const char *> depths[] = {
        {"yuv420p", 10, "yuv420p10le"}, {"yuv420p10le", 8, "yuv420p"},   {"yuv420p10be", 12, "yuv420p12be"}, {"yuv420p10be", 8, "yuv420p"},
        {"nv12", 10, "p010le"},         {"nv12", 12, "p012le"},          {"p010le", 8, "nv12"},              {"yuyv422", 10, "y210le"},
        {"yuyv422", 12, "y212le"},      {"uyvy422", 10, "v210"},         {"v210", 8, "uyvy422"},             {"v210", 12, "yuv422p12le"},
        {"vuyx", 10, "xv30le"},         {"vuyx", 12, "xv36le"},          {"nv15", 8, "nv12"},                {"nv15", 12, "p012le"},
        {"nv16", 10, "p210le"},         {"nv24", 12, "p412le"},          {"gray", 12, "gray12le"},           {"nv12_32l32", 10, "yuv420p10le"},
        {"vuya", 10, "yuva444p10le"},   {"yvu420p", 10, "yvu420p10le"}};
    for (const auto &[from, depth, to] : depths) {
        const XvFormat *f = xvFormatWithDepth(*xvFindFormat(from), depth);
        CHECK(f && f->id == to, "%s with %d bit is %s", from, depth, f ? f->id.c_str() : "nothing");
    }
}

// Every format returns what was written, also with sizes that do not fit to its groups
void roundTrip()
{
    for (const XvFormat &f : xvFormats())
        for (const auto &[w, h] : {std::pair{64, 48}, {50, 34}, {17, 13}, {1, 1}, {131, 70}})
            for (const XvRowOptions &rows : {XvRowOptions{}, XvRowOptions{.align = 64}, XvRowOptions{.align = 16, .sliceHeight = (h + 15) / 16 * 16}}) {
                const XvPicture picture = noise(w, h, f);
                const XvFrameLayout layout = xvFrameLayout(f, w, h, rows);
                CHECK(layout.size > 0, "%s %dx%d", f.id.c_str(), w, h);
                std::vector<uint8_t> bytes(layout.size + 8, 0xAA);
                xvPack(picture, f, layout, bytes.data());
                CHECK(std::all_of(bytes.end() - 8, bytes.end(), [](uint8_t b) { return b == 0xAA; }), "%s writes too much", f.id.c_str());
                CHECK(equal(xvUnpack(f, layout, w, h, bytes.data()), picture), "%s %dx%d", f.id.c_str(), w, h);
            }
}

// The bytes are the same as those of FFmpeg
void ffmpegLayout()
{
    int compared = 0;
    std::string unknown;
    for (const XvFormat &f : xvFormats()) {
        const AVPixelFormat format = av_get_pix_fmt(f.id.c_str());
        if (format == AV_PIX_FMT_NONE || format == AV_PIX_FMT_UYYVYY411) { // FFmpeg cannot describe the order U Y Y V Y Y
            unknown += f.id + " ";
            continue;
        }
        ++compared;
        const AVPixFmtDescriptor *d = av_pix_fmt_desc_get(format);
        for (const auto &[w, h] : {std::pair{48, 32}, {23, 11}}) {
            const XvPicture picture = noise(w, h, f);
            const int size = av_image_get_buffer_size(format, w, h, 1);
            const XvFrameLayout layout = xvFrameLayout(f, w, h);
            CHECK(size_t(size) == layout.size, "%s: %d bytes, not %zu", f.id.c_str(), size, layout.size);
            std::vector<uint8_t> theirs(size_t(size) + 64), ours(size_t(size) + 64);
            const auto planes = [&](std::vector<uint8_t> &bytes, uint8_t *data[4], int lines[4]) {
                av_image_fill_arrays(data, lines, bytes.data(), format, w, h, 1);
            };
            uint8_t *data[4];
            int lines[4];
            planes(theirs, data, lines);
            const auto component = [&](int c) { return c == 3 ? d->nb_components - 1 : c; };
            for (int c = 0; c < 4; ++c)
                for (int y = 0; picture.hasPlane(c) && y < picture.planeHeight(c); ++y)
                    av_write_image_line2(picture.row(c, y), data, lines, d, 0, y, component(c), picture.planeWidth(c), 2);
            CHECK(equal(xvUnpack(f, layout, w, h, theirs.data()), picture), "reading %s", f.id.c_str());

            xvPack(picture, f, layout, ours.data());
            planes(ours, data, lines);
            bool same = true;
            std::vector<uint16_t> row(size_t(w) + 16);
            for (int c = 0; c < 4; ++c)
                for (int y = 0; picture.hasPlane(c) && y < picture.planeHeight(c); ++y) {
                    const uint8_t *in[4] = {data[0], data[1], data[2], data[3]};
                    av_read_image_line2(row.data(), in, lines, d, 0, y, component(c), picture.planeWidth(c), 0, 2);
                    same &= !std::memcmp(row.data(), picture.row(c, y), size_t(picture.planeWidth(c)) * 2);
                }
            CHECK(same, "writing %s", f.id.c_str());
        }
    }
    std::printf("%d formats are the same as in FFmpeg. Not compared: %s\n", compared, unknown.c_str());
    CHECK(compared > 80);
}

// Formats that FFmpeg has as codecs
void ffmpegCodecs()
{
    const std::tuple<const char *, const char *, const char *> codecs[] = {{"v210", "v210", "yuv422p10le"}, {"v410", "v30xle", "yuv444p10le"}};
    for (const auto &[encoder, name, planar] : codecs) { // newer versions of FFmpeg do not have v410
        const AVCodec *codec = avcodec_find_encoder_by_name(encoder);
        if (!codec) {
            std::printf("no encoder for %s\n", name);
            continue;
        }
        const XvFormat &f = *xvFindFormat(name);
        const int w = 96, h = 16;
        const XvPicture picture = noise(w, h, f);
        AVCodecContext *context = avcodec_alloc_context3(codec);
        context->width = w;
        context->height = h;
        context->pix_fmt = av_get_pix_fmt(planar);
        context->time_base = {1, 25};
        context->bits_per_raw_sample = 10;
        CHECK(avcodec_open2(context, codec, nullptr) == 0);
        AVFrame *frame = av_frame_alloc();
        frame->width = w;
        frame->height = h;
        frame->format = context->pix_fmt;
        av_frame_get_buffer(frame, 0);
        for (int c = 0; c < 3; ++c)
            for (int y = 0; y < picture.planeHeight(c); ++y)
                for (int x = 0; x < picture.planeWidth(c); ++x) // both encoders avoid the codes that SDI reserves
                    reinterpret_cast<uint16_t *>(frame->data[c] + y * frame->linesize[c])[x] = const_cast<XvPicture &>(picture).row(c, y)[x]
                        = uint16_t(std::clamp<int>(picture.row(c, y)[x], 4, 1019));
        AVPacket *packet = av_packet_alloc();
        CHECK(avcodec_send_frame(context, frame) == 0 && avcodec_receive_packet(context, packet) == 0);
        const XvFrameLayout layout = xvFrameLayout(f, w, h);
        CHECK(size_t(packet->size) == layout.size, "%s: %d bytes", name, packet->size);
        std::vector<uint8_t> bytes(layout.size);
        xvPack(picture, f, layout, bytes.data());
        CHECK(!std::memcmp(bytes.data(), packet->data, std::min(bytes.size(), size_t(packet->size))), "%s", name);
        av_packet_free(&packet);
        av_frame_free(&frame);
        avcodec_free_context(&context);
    }
}

void depth()
{
    const auto convert = [](const XvPicture &p, const char *format, XvRounding rounding = XvRounding::Nearest, XvRange range = XvRange::Unknown) {
        XvProcessSettings s;
        s.format = xvFindFormat(format);
        s.rounding = rounding;
        s.color.range = range;
        return XvProcessor(s).process(p);
    };
    // More bits and back is lossless, in both ranges and with every way of rounding
    for (const char *chroma : {"yuv420p", "yuv422p", "yuv444p"})
        for (const XvRange range : {XvRange::Limited, XvRange::Full})
            for (const int bits : {10, 12, 16})
                for (const XvRounding r : {XvRounding::Nearest, XvRounding::Ordered, XvRounding::ErrorDiffusion, XvRounding::Truncate}) {
                    if (range == XvRange::Full && r != XvRounding::Nearest)
                        continue; // 1023 / 255 is not a whole number, so that the values are between two steps
                    XvPicture p = noise(70, 38, *xvFindFormat(chroma));
                    p.color.range = range;
                    const XvPicture more = convert(p, (std::string(chroma) + std::to_string(bits) + "le").c_str(), r);
                    CHECK(more.depth() == bits);
                    CHECK(equal(convert(more, chroma, r), p), "%s %d bit, %s, %s", chroma, bits, xvName(range), xvName(r));
                }
    XvPicture ten = noise(64, 64, *xvFindFormat("yuv444p10le"));
    const XvPicture rounded = convert(ten, "yuv444p"), cut = convert(ten, "yuv444p", XvRounding::Truncate);
    for (int c = 0; c < 3; ++c)
        for (int y = 0; y < 64; ++y)
            for (int x = 0; x < 64; ++x) {
                const int v = ten.sample(c, x, y);
                CHECK(rounded.sample(c, x, y) == std::min((v + 2) >> 2, 255), "%d", v);
                CHECK(cut.sample(c, x, y) == v >> 2, "%d", v);
            }
    // Full range: the ends stay ends, the middle of chroma stays the middle
    XvPicture full = plain(8, 8, "yuv444p", 255, 128, 0);
    full.color.range = XvRange::Full;
    const XvPicture full10 = convert(full, "yuv444p10le");
    CHECK(full10.sample(0, 0, 0) == 1023 && full10.sample(1, 0, 0) == 512, "%d %d", full10.sample(0, 0, 0), full10.sample(1, 0, 0));
    // Full to limited range
    const XvPicture limited = convert(full, "yuv444p", XvRounding::Nearest, XvRange::Limited);
    CHECK(limited.sample(0, 0, 0) == 235 && limited.sample(1, 0, 0) == 128 && limited.sample(2, 0, 0) == 16, "%d %d %d", limited.sample(0, 0, 0),
          limited.sample(1, 0, 0), limited.sample(2, 0, 0));
    // Dithering keeps the average of levels between two steps
    for (const XvRounding r : {XvRounding::Ordered, XvRounding::ErrorDiffusion}) {
        const XvPicture p = convert(plain(64, 64, "yuv444p10le", 401, 512, 512), "yuv444p", r);
        double sum = 0;
        for (int y = 0; y < 64; ++y)
            for (int x = 0; x < 64; ++x)
                sum += p.sample(0, x, y);
        CHECK(std::fabs(sum / 4096 - 100.25) < 0.03, "%s: %f", xvName(r), sum / 4096);
    }
}

// A ramp that is the same function of the position in all planes stays that after every change
// of the size and the chroma sampling, if every sample is taken to be where it really is.
void geometry()
{
    const auto siteX = [](XvChromaSite s, int log2) {
        return s == XvChromaSite::Left || s == XvChromaSite::TopLeft || s == XvChromaSite::BottomLeft ? 0 : ((1 << log2) - 1) / 2.0;
    };
    const auto siteY = [](XvChromaSite s, int log2) {
        return s == XvChromaSite::Top || s == XvChromaSite::TopLeft ? 0
            : s == XvChromaSite::Bottom || s == XvChromaSite::BottomLeft ? (1 << log2) - 1.0 : ((1 << log2) - 1) / 2.0;
    };
    const auto ramp = [&](int w, int h, const XvFormat &f, XvChromaSite site, double left, double top, double scale) {
        XvPicture p(w, h, f.depth, f.log2ChromaW, f.log2ChromaH, true, false);
        for (int c = 0; c < 3; ++c)
            for (int y = 0; y < p.planeHeight(c); ++y)
                for (int x = 0; x < p.planeWidth(c); ++x) {
                    const double px = c ? (x << f.log2ChromaW) + siteX(site, f.log2ChromaW) : x;
                    const double py = c ? (y << f.log2ChromaH) + siteY(site, f.log2ChromaH) : y;
                    p.row(c, y)[x] = uint16_t(std::lround(8000 + 150 * (left + (px + 0.5) * scale) + 90 * (top + (py + 0.5) * scale)));
                }
        p.color.site = site;
        return p;
    };
    const XvRect crop{33, 21, 120, 90}; // odd, so that chroma has to be moved by half a sample
    for (const char *from : {"yuv420p16le", "yuv422p16le", "yuv444p16le"})
        for (const char *to : {"yuv420p16le", "yuv422p16le", "yuv444p16le"})
            for (const XvChromaSite in : {XvChromaSite::Left, XvChromaSite::Center, XvChromaSite::TopLeft, XvChromaSite::BottomLeft})
                for (const XvChromaSite out : {XvChromaSite::Left, XvChromaSite::Center, XvChromaSite::TopLeft})
                    for (const XvFilter filter : {XvFilter::Bilinear, XvFilter::Bicubic, XvFilter::Lanczos})
                        for (const double scale : {1.0, 1.5, 0.75}) {
                            const XvPicture source = ramp(200, 140, *xvFindFormat(from), in, 0, 0, 1);
                            XvProcessSettings s;
                            s.crop = crop;
                            s.width = int(crop.width / scale);
                            s.height = int(crop.height / scale);
                            s.filter = filter;
                            s.format = xvFindFormat(to);
                            s.color.site = out;
                            const XvPicture result = XvProcessor(s).process(source);
                            const XvPicture expected = ramp(s.width, s.height, *s.format, out, crop.x, crop.y, scale);
                            int worst = 0;
                            for (int c = 0; c < 3; ++c)
                                for (int y = 8; y < result.planeHeight(c) - 8; ++y)
                                    for (int x = 8; x < result.planeWidth(c) - 8; ++x)
                                        worst = std::max(worst, std::abs(result.row(c, y)[x] - expected.row(c, y)[x]));
                            CHECK(result.width() == s.width && result.height() == s.height);
                            // One pixel is 150, so that a wrong chroma position would be at least 75. A filter
                            // that is stretched by a fraction, and Lanczos, do not keep a ramp exactly.
                            CHECK(worst <= (filter == XvFilter::Lanczos || scale != 1 ? 16 : 2), "%s -> %s, %s -> %s, %s, %.2f: %d", from, to, xvName(in),
                                  xvName(out), xvName(filter), scale, worst);
                        }
    // Areas of one colour stay as they are, up to the edges
    for (const XvFilter filter : {XvFilter::Nearest, XvFilter::Bilinear, XvFilter::Bicubic, XvFilter::Lanczos, XvFilter::Area})
        for (const auto &[w, h] : {std::pair{640, 360}, {33, 17}, {1, 1}, {101, 200}}) {
            XvProcessSettings s;
            s.width = w;
            s.height = h;
            s.filter = filter;
            CHECK(equal(XvProcessor(s).process(plain(100, 56, "yuv420p", 77, 33, 201)), plain(w, h, "yuv420p", 77, 33, 201)), "%s %dx%d",
                  xvName(filter), w, h);
        }
    // Cropping at even positions only copies
    const XvPicture p = noise(64, 48, *xvFindFormat("yuv420p"));
    XvProcessSettings s;
    s.crop = {10, 6, 32, 20};
    const XvPicture c = XvProcessor(s).process(p);
    bool same = c.width() == 32 && c.height() == 20;
    for (int plane = 0; plane < 3; ++plane)
        for (int y = 0; y < 20; ++y)
            for (int x = 0; x < 32; ++x)
                same &= c.sample(plane, x, y) == p.sample(plane, x + 10, y + 6);
    CHECK(same);
    CHECK(equal(XvProcessor({}).process(p), p));
}

struct Yuv {
    double y, u, v;
};

// Converts one colour
Yuv convertColor(const char *format, Yuv in, const XvColorInfo &from, const XvColorInfo &to, const XvToneMapping &tone = {},
                 const char *outFormat = nullptr)
{
    XvPicture p = plain(16, 16, format, int(in.y), int(in.u), int(in.v));
    p.color = from;
    XvProcessSettings s;
    s.color = to;
    s.tone = tone;
    s.format = xvFindFormat(outFormat ? outFormat : format);
    const XvPicture out = XvProcessor(s).process(p);
    return {double(out.sample(0, 8, 8)), double(out.sample(1, 8, 8)), double(out.sample(2, 8, 8))};
}

void color()
{
    // ST 2084 and BT.2100
    CHECK(std::fabs(xvLinearToPq(0.01) - 0.508078) < 1e-5, "100 nits: %f", xvLinearToPq(0.01));
    CHECK(std::fabs(xvLinearToPq(0.1) - 0.751827) < 1e-5, "1000 nits: %f", xvLinearToPq(0.1));
    CHECK(std::fabs(xvLinearToPq(0.0203) - 0.5807) < 1e-4, "203 nits: %f", xvLinearToPq(0.0203));
    CHECK(std::fabs(xvSceneToHlg(1.0 / 12) - 0.5) < 1e-9 && std::fabs(xvSceneToHlg(1) - 1) < 1e-6);
    for (double v = 0; v <= 1; v += 0.01) {
        CHECK(std::fabs(xvLinearToPq(xvPqToLinear(v)) - v) < 1e-6, "%f", v);
        CHECK(std::fabs(xvSceneToHlg(xvHlgToScene(v)) - v) < 1e-6, "%f", v);
    }

    const XvColorInfo sdr = xvColorSdr709(), hdr = xvColorHdr10(), hlg = xvColorHlg();
    const auto near = [](Yuv a, Yuv b, double tolerance) {
        return std::fabs(a.y - b.y) <= tolerance && std::fabs(a.u - b.u) <= tolerance && std::fabs(a.v - b.v) <= tolerance;
    };
#define NEAR(a, b, tolerance)                                                                                                              \
    do {                                                                                                                                   \
        const Yuv got = a, want = b;                                                                                                       \
        CHECK(near(got, want, tolerance), "%.0f %.0f %.0f, not %.0f %.0f %.0f", got.y, got.u, got.v, want.y, want.u, want.v);              \
    } while (false)

    // ITU-R BT.2408: SDR white is 203 nits, 58 % PQ and 75 % HLG
    NEAR(convertColor("yuv444p10le", {940, 512, 512}, sdr, hdr), (Yuv{64 + 876 * 0.5807, 512, 512}), 1);
    NEAR(convertColor("yuv444p10le", {940, 512, 512}, sdr, hlg), (Yuv{64 + 876 * 0.75, 512, 512}), 2);
    // 1000 nits are the peak of HLG
    NEAR(convertColor("yuv444p10le", {64 + 876 * 0.751827, 512, 512}, hdr, hlg), (Yuv{940, 512, 512}), 1);
    NEAR(convertColor("yuv444p10le", {940, 512, 512}, hlg, hdr), (Yuv{64 + 876 * 0.751827, 512, 512}), 1);
    // The peak becomes SDR white, black stays black
    for (const XvToneCurve curve : {XvToneCurve::BT2390, XvToneCurve::Mobius, XvToneCurve::Hable, XvToneCurve::Reinhard, XvToneCurve::Clip}) {
        XvToneMapping tone;
        tone.curve = curve;
        tone.sourcePeak = 1000;
        NEAR(convertColor("yuv444p10le", {64 + 876 * 0.751827, 512, 512}, hdr, sdr, tone), (Yuv{940, 512, 512}), 1);
        NEAR(convertColor("yuv444p10le", {64, 512, 512}, hdr, sdr, tone), (Yuv{64, 512, 512}), 0);
        double last = 0;
        for (int y = 64; y <= 940; y += 4) { // brighter stays brighter and grey stays grey
            const Yuv v = convertColor("yuv444p10le", {double(y), 512, 512}, hdr, sdr, tone);
            CHECK(v.y >= last && v.u == 512 && v.v == 512, "%s %d: %f %f %f", xvName(curve), y, v.y, v.u, v.v);
            last = v.y;
        }
    }
    // Without highlights above SDR white, SDR to HDR and back changes nothing
    for (const XvColorInfo &through : {hdr, hlg, xvColorSdr2020()})
        for (int i = 0; i < 60; ++i) {
            XvToneMapping clip;
            clip.curve = XvToneCurve::Clip;
            // Colours within the RGB cube. Next to black the gamma curve makes any rounding visible.
            const auto part = [] { return 0.1 + (random32() % 901) / 1000.0; };
            const double r = part(), g = part(), b = part();
            const double luma = 0.2126 * r + 0.7152 * g + 0.0722 * b;
            const Yuv in{std::round((16 + 219 * luma) * 16), std::round((128 + 224 * (b - luma) / 1.8556) * 16),
                         std::round((128 + 224 * (r - luma) / 1.5748) * 16)};
            const Yuv middle = convertColor("yuv444p12le", in, sdr, through, clip, "yuv444p16le");
            const Yuv back = convertColor("yuv444p16le", middle, through, sdr, clip, "yuv444p12le");
            CHECK(near(back, in, 6), "%s: %.0f %.0f %.0f -> %.0f %.0f %.0f", xvName(through.transfer), in.y, in.u, in.v, back.y, back.u, back.v);
        }
    // Highlights reach the peak that is asked for
    XvToneMapping expand;
    expand.expandedPeak = 1000;
    NEAR(convertColor("yuv444p10le", {940, 512, 512}, sdr, hdr, expand), (Yuv{64 + 876 * 0.751827, 512, 512}), 1);

    // BT.709 red in BT.2020: 0.6274, 0.0691, 0.0164 (ITU-R BT.2087)
    const auto red2020 = convertColor("yuv444p16le", {(16 + 219 * 0.2126) * 256, (128 - 224 * 0.2126 / 1.8556) * 256, 240 * 256}, sdr, xvColorSdr2020());
    const double r = std::pow(0.6274, 1 / 2.4), g = std::pow(0.0691, 1 / 2.4), b = std::pow(0.0164, 1 / 2.4);
    const double luma = 0.2627 * r + 0.6780 * g + 0.0593 * b;
    NEAR(red2020, (Yuv{(16 + 219 * luma) * 256, (128 + 224 * (b - luma) / 1.8814) * 256, (128 + 224 * (r - luma) / 1.4746) * 256}), 40);
    // Only another matrix: BT.601 to BT.709 green, from the definition
    XvColorInfo m601 = sdr;
    m601.matrix = XvMatrix::BT601;
    NEAR(convertColor("yuv444p", {145, 54, 34}, m601, sdr), (Yuv{173, 42, 26}), 1);

    // What is unknown is guessed from the size
    CHECK(xvResolveColor({}, 1920, 1080).matrix == XvMatrix::BT709 && xvResolveColor({}, 720, 576).primaries == XvPrimaries::BT601_625);
    CHECK(xvResolveColor({.transfer = XvTransfer::PQ}, 1920, 1080).matrix == XvMatrix::BT2020);
    // Monochrome gets neutral chroma, and alpha survives
    const Yuv gray = convertColor("gray10le", {500, 0, 0}, sdr, sdr, {}, "yuv444p10le") ;
    CHECK(gray.y == 500 && gray.u == 512 && gray.v == 512);
    XvPicture alpha = noise(32, 32, *xvFindFormat("yuva420p"));
    XvProcessSettings s;
    s.color = hdr;
    s.format = xvFindFormat("yuva444p10le");
    const XvPicture converted = XvProcessor(s).process(alpha);
    for (int i = 0; i < 32; ++i)
        CHECK(converted.sample(3, i, i) == int(std::lround(alpha.sample(3, i, i) * 1023 / 255.0)));
}

void render()
{
    XvRenderer renderer;
    std::vector<uint8_t> out(64 * 64 * 4);
    const auto pixel = [&](int x, int y) { return &out[size_t(y * 64 + x) * 4]; };
    renderer.render(plain(32, 32, "yuv420p", 235, 128, 128), {}, {0, 0, 32, 32}, 64, 64, out.data(), 256);
    CHECK(pixel(5, 5)[0] == 255 && pixel(5, 5)[1] == 255 && pixel(5, 5)[2] == 255 && pixel(5, 5)[3] == 255);
    XvPicture red = plain(1920, 1080, "yuv420p", 63, 102, 240); // BT.709
    renderer.render(red, {}, {0, 0, 1920, 1080}, 64, 64, out.data(), 256);
    CHECK(pixel(9, 9)[2] >= 253 && pixel(9, 9)[1] <= 2 && pixel(9, 9)[0] <= 2, "%d %d %d", pixel(9, 9)[2], pixel(9, 9)[1], pixel(9, 9)[0]);
    XvRenderSettings onlyV;
    onlyV.channel = XvChannel::V;
    renderer.render(red, onlyV, {0, 0, 1920, 1080}, 64, 64, out.data(), 256);
    CHECK(pixel(1, 1)[0] == 240 && pixel(1, 1)[2] == 240);
    XvPicture hdr = plain(64, 64, "yuv420p10le", 940, 512, 512);
    hdr.color = xvColorHdr10();
    renderer.render(hdr, {}, {0, 0, 64, 64}, 64, 64, out.data(), 256);
    CHECK(pixel(9, 9)[0] == 255);
    // Enlarged pixels have sharp edges at the right places
    XvPicture dots = plain(8, 8, "yuv444p", 16, 128, 128);
    dots.row(0, 3)[2] = 235;
    renderer.render(dots, {}, {0, 0, 8, 8}, 64, 64, out.data(), 256);
    CHECK(pixel(16, 24)[1] == 255 && pixel(23, 31)[1] == 255 && pixel(15, 24)[1] == 0 && pixel(24, 24)[1] == 0 && pixel(16, 32)[1] == 0);
}

void parallel()
{
    std::atomic<int64_t> sum{0};
    xvParallelFor(64, 1, [&](int a, int b) { // nested
        for (int i = a; i < b; ++i)
            xvParallelFor(1000, 10, [&](int c, int d) {
                for (int k = c; k < d; ++k)
                    sum += k;
            });
    });
    CHECK(sum == 64ll * 499500);
}

} // namespace

int main(int argc, char **argv)
{
    return runCases({{"formats", formats}, {"roundTrip", roundTrip}, {"ffmpegLayout", ffmpegLayout}, {"ffmpegCodecs", ffmpegCodecs},
                     {"depth", depth}, {"geometry", geometry}, {"color", color}, {"render", render}, {"parallel", parallel}},
                    argc > 1 ? argv[1] : "all");
}
