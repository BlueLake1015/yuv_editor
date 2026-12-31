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
#include <array>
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
    // Only values that the format can store
    for (int c = 0; c < 4; ++c)
        for (int y = 0; p.hasPlane(c) && y < p.planeHeight(c); ++y) {
            uint16_t *row = p.row(c, y);
            if (const int bits = f.components[size_t(c)].depth)
                for (int x = 0; x < p.planeWidth(c); ++x)
                    row[x] = uint16_t((row[x] >> (f.depth - bits)) * p.maxValue() / ((1 << bits) - 1));
            if (f.components[size_t(c)].columnStep == 2)
                for (int x = 1; x < p.planeWidth(c); x += 2)
                    row[x] = x + 1 < p.planeWidth(c) ? uint16_t((row[x - 1] + row[x + 1] + 1) / 2) : row[x - 1];
        }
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
                                                    {"imc3", 16},    {"imc4", 12},        {"yuv444p10packed", 30},
                                                    {"m420", 12},    {"y211", 8},         {"mt2110t", 15}, {"nv15_4l4", 15},
                                                    {"nv30", 30},    {"x0l2", 16},        {"yyyyuv420p10be", 15}, {"yyyyuv420", 12},
                                                    {"ya8", 16},     {"av12", 20},        {"gray10mipi", 10}, {"uyv444p12be", 36}};
    for (const auto &[id, expected] : bits)
        CHECK(std::fabs(xvFindFormat(id)->bitsPerPixel() - expected) < 1e-9, "%s: %f", id, xvFindFormat(id)->bitsPerPixel());

    const std::tuple<const char *, int, const char *> depths[] = {
        {"yuv420p", 10, "yuv420p10le"}, {"yuv420p10le", 8, "yuv420p"},   {"yuv420p10be", 12, "yuv420p12be"}, {"yuv420p10be", 8, "yuv420p"},
        {"nv12", 10, "p010le"},         {"nv12", 12, "p012le"},          {"p010le", 8, "nv12"},              {"yuyv422", 10, "y210le"},
        {"yuyv422", 12, "y212le"},      {"uyvy422", 10, "v210"},         {"v210", 8, "uyvy422"},             {"v210", 12, "yuv422p12le"},
        {"vuyx", 10, "xv30le"},         {"vuyx", 12, "xv36le"},          {"nv15", 8, "nv12"},                {"nv15", 12, "p012le"},
        {"nv16", 10, "p210le"},         {"nv24", 12, "p412le"},          {"gray", 12, "gray12le"},           {"nv12_32l32", 10, "yuv420p10le"},
        {"vuya", 10, "yuva444p10le"},   {"yvu420p", 10, "yvu420p10le"},  {"ya8", 16, "ya16le"},              {"ya8", 10, "gray10le"},
        {"uyva", 10, "yuva444p10le"},   {"uyva", 12, "y412le"},          {"y410le", 8, "uyva"},              {"gray10mipi", 8, "gray"},
        {"nv12_4l4", 10, "nv15_4l4"},   {"p010_4l4", 8, "nv12_4l4"},     {"nv12_16l32s", 10, "mt2110t"},     {"nv30", 8, "nv24"},
        {"yuv444p10msbbe", 12, "yuv444p12msbbe"}};
    for (const auto &[from, depth, to] : depths) {
        const XvFormat *f = xvFormatWithDepth(*xvFindFormat(from), depth);
        CHECK(f && f->id == to, "%s with %d bit is %s", from, depth, f ? f->id.c_str() : "nothing");
    }
    CHECK(xvFindFormat("YUVJ420P")->id == "yuv420p" && xvFindFormat("y410")->hasAlpha() && !xvFindFormat("xv30")->hasAlpha());
    CHECK(xvMeansFullRange("yuvJ422p") && xvMeansFullRange("J420") && !xvMeansFullRange("yuv420p") && !xvMeansFullRange("i420"));
}

// The bytes as the documents of the formats show them. A field is "Y01", component, row and column,
// with "/n" without the n lowest bits and ":n" with n bits instead of 8; "-:n" are n bits that are 0, "+:n" are 1.
// Fields go from the highest to the lowest bit of words with `word` bytes, little endian; 0 = big endian without words.
void layouts()
{
    const std::tuple<const char *, int, int, int, const char *> cases[] = {
        // Linux: Documentation/userspace-api/media/v4l/pixfmt-m420, -packed-yuv, -yuv-luma
        {"m420", 4, 4, 1, "Y00 Y01 Y02 Y03 Y10 Y11 Y12 Y13 U00 V00 U01 V01 Y20 Y21 Y22 Y23 Y30 Y31 Y32 Y33 U10 V10 U11 V11"},
        {"yyuv422", 2, 1, 1, "Y00 Y01 U00 V00"},
        {"yuva444packed", 1, 1, 1, "Y00 U00 V00 A00"},
        {"yuvx", 1, 1, 1, "Y00 U00 V00 +:8"},
        {"yuv444packed12le", 1, 1, 2, "Y00:12 -:4 U00:12 -:4 V00:12 -:4"},
        {"gray12msble", 1, 1, 2, "Y00:12 -:4"},
        {"gray10packedbe", 4, 1, 1, "Y00/2 Y00:2 Y01/4:6 Y01:4 Y02/6:4 Y02:6 Y03/8:2 Y03"},
        {"gray10mipi", 4, 1, 1, "Y00/2 Y01/2 Y02/2 Y03/2 Y03:2 Y02:2 Y01:2 Y00:2"},
        {"gray12mipi", 2, 1, 1, "Y00/4 Y01/4 Y01:4 Y00:4"},
        {"gray14mipi", 4, 1, 1, "Y00/6 Y01/6 Y02/6 Y03/6 Y01:2 Y00:6 Y02:4 Y01/2:4 Y03:6 Y02/4:2"},
        {"gray10ipu3", 4, 1, 1, "Y00 Y01:6 Y00/8:2 Y02:4 Y01/6:4 Y03:2 Y02/4:6 Y03/2 -:216"},
        // GStreamer: GRAY10_LE32, AV12, Y410, Y412
        {"gray10le32", 3, 1, 4, "-:2 Y02:10 Y01:10 Y00:10"},
        {"av12", 2, 2, 1, "Y00 Y01 Y10 Y11 U00 V00 A00 A01 A10 A11"},
        {"y410le", 1, 1, 4, "A00/8:2 V00:10 Y00:10 U00:10"},
        {"y412le", 1, 1, 2, "U00:12 -:4 Y00:12 -:4 V00:12 -:4 A00:12 -:4"},
        {"y412be", 1, 1, 0, "U00:12 -:4 Y00:12 -:4 V00:12 -:4 A00:12 -:4"},
        // drm_fourcc.h
        {"nv30", 4, 1, 5, "Y03:10 Y02:10 Y01:10 Y00:10 V01:10 U01:10 V00:10 U00:10 V03:10 U03:10 V02:10 U02:10"},
        {"yvu444p10msble", 1, 1, 2, "Y00:10 -:6 V00:10 -:6 U00:10 -:6"},
        {"x0l0", 2, 2, 8, "+:2 Y11 -:2 V00 -:2 Y10 -:2 +:2 Y01 -:2 U00 -:2 Y00 -:2"},
        {"y0l0", 2, 2, 8, "A11/7:1 A10/7:1 Y11 -:2 V00 -:2 Y10 -:2 A01/7:1 A00/7:1 Y01 -:2 U00 -:2 Y00 -:2"},
        {"x0l2", 2, 2, 8, "+:2 Y11:10 V00:10 Y10:10 +:2 Y01:10 U00:10 Y00:10"},
        {"y0l2", 2, 2, 8, "A11/9:1 A10/9:1 Y11:10 V00:10 Y10:10 A01/9:1 A00/9:1 Y01:10 U00:10 Y00:10"},
        // RFC 4175
        {"yyyyuv420", 2, 2, 0, "Y00 Y01 Y10 Y11 U00 V00"},
        {"yyyyuv420p10be", 4, 2, 0, "Y00:10 Y01:10 Y10:10 Y11:10 U00:10 V00:10 Y02:10 Y03:10 Y12:10 Y13:10 U01:10 V01:10"},
        {"yyyyuv420p12be", 2, 2, 0, "Y00:12 Y01:12 Y10:12 Y11:12 U00:12 V00:12"},
        {"uyv444p10be", 4, 1, 0, "U00:10 Y00:10 V00:10 U01:10 Y01:10 V01:10 U02:10 Y02:10 V02:10 U03:10 Y03:10 V03:10"},
        {"uyv444p12be", 2, 1, 0, "U00:12 Y00:12 V00:12 U01:12 Y01:12 V01:12"},
        // fourcc.org
        {"y211", 4, 1, 1, "Y00 U00 Y02 V00"},
        {"cyuv", 2, 2, 1, "U10 Y10 V10 Y11 U00 Y00 V00 Y01"},
        // FFmpeg; older versions do not have all of them
        {"xv30be", 1, 1, 0, "+:2 V00:10 Y00:10 U00:10"},
        {"v30xbe", 1, 1, 0, "V00:10 Y00:10 U00:10 -:2"},
        {"y216be", 2, 1, 0, "Y00:16 U00:16 Y01:16 V00:16"},
        {"yuv444p10msbbe", 1, 1, 0, "Y00:10 -:6 U00:10 -:6 V00:10 -:6"},
        {"yuv444p12msbbe", 1, 1, 0, "Y00:12 -:4 U00:12 -:4 V00:12 -:4"}};
    for (const auto &[id, w, h, word, fields] : cases) {
        const XvFormat &f = *xvFindFormat(id);
        const XvPicture picture = noise(w, h, f);
        std::vector<bool> bits;
        for (const char *p = fields; *p; p += *p == ' ') {
            const char kind = *p++;
            int count = 8, skip = 0;
            unsigned value = kind == '+' ? ~0u : 0;
            if (kind != '+' && kind != '-') {
                value = picture.row(int(std::string_view("YUVA").find(kind)), p[0] - '0')[p[1] - '0'];
                p += 2;
            }
            char *end = const_cast<char *>(p);
            if (*end == '/')
                skip = int(std::strtol(end + 1, &end, 10));
            if (*end == ':')
                count = int(std::strtol(end + 1, &end, 10));
            p = end;
            for (int bit = count - 1; bit >= 0; --bit)
                bits.push_back(bit < 32 && (value >> skip >> bit & 1));
        }
        std::vector<uint8_t> expected(bits.size() / 8);
        for (size_t i = 0; i < expected.size(); ++i) {
            const size_t in = word ? i / size_t(word) * size_t(word) + size_t(word) - 1 - i % size_t(word) : i;
            for (size_t bit = 0; bit < 8; ++bit)
                expected[i] = uint8_t(expected[i] << 1 | int(bits[in * 8 + bit]));
        }
        const XvFrameLayout layout = xvFrameLayout(f, w, h);
        CHECK(bits.size() % 8 == 0 && layout.size == expected.size(), "%s: %zu bytes, not %zu", id, layout.size, expected.size());
        if (layout.size != expected.size())
            continue;
        std::vector<uint8_t> bytes(layout.size, 0xAA);
        xvPack(picture, f, layout, bytes.data());
        CHECK(bytes == expected, "writing %s", id);
        CHECK(equal(xvUnpack(f, layout, w, h, expected.data()), picture), "reading %s", id);
    }
}

// Where every sample is in the formats with tiles, computed in another way than in XvPack
void tiles()
{
    const auto packed = [](const char *id, int w, int h, XvPicture &picture, XvFrameLayout &layout) {
        const XvFormat &f = *xvFindFormat(id);
        picture = noise(w, h, f);
        layout = xvFrameLayout(f, w, h);
        std::vector<uint8_t> bytes(layout.size);
        xvPack(picture, f, layout, bytes.data());
        return bytes;
    };
    XvPicture p;
    XvFrameLayout l;
    // The numbers of the tiles as in the documentation of V4L2_PIX_FMT_NV12MT; the last row has no partner
    const int order[5][8] = {{0, 1, 6, 7, 8, 9, 14, 15}, {2, 3, 4, 5, 10, 11, 12, 13}, {16, 17, 22, 23, 24, 25, 30, 31},
                             {18, 19, 20, 21, 26, 27, 28, 29}, {32, 33, 34, 35, 36, 37, 38, 39}};
    std::vector<uint8_t> b = packed("nv12_64z32", 500, 150, p, l);
    CHECK(l.size == 512 * 160 + 512 * 96 && l.planes[1].offset == 512 * 160);
    bool good = true;
    for (int y = 0; y < 150; ++y)
        for (int x = 0; x < 500; ++x)
            good &= b[size_t(order[y / 32][x / 64] * 2048 + y % 32 * 64 + x % 64)] == p.row(0, y)[x];
    for (int y = 0; y < 75; ++y)
        for (int x = 0; x < 500; ++x) { // three rows of tiles
            const int tile = y / 32 == 2 ? 16 + x / 64 : order[y / 32][x / 64];
            good &= b[l.planes[1].offset + size_t(tile * 2048 + y % 32 * 64 + x % 64)] == p.row(1 + x % 2, y)[x / 2];
        }
    CHECK(good, "nv12_64z32");

    for (const bool below : {false, true}) {
        b = packed(below ? "mt2110t" : "mt2110r", 70, 75, p, l);
        CHECK(l.size == size_t(80 * 96 + 80 * 48) * 10 / 8);
        good = true;
        for (int c = 0; c < 3; ++c)
            for (int y = 0; y < p.planeHeight(c); ++y)
                for (int x = 0; x < p.planeWidth(c); ++x) {
                    const int at = c ? 2 * x + c - 1 : x, rows = c ? 16 : 32, row = y % 4;
                    const uint8_t *part = b.data() + l.planes[c > 0].offset + (y / rows * 5 + at / 16) * rows * 20 + y % rows / 4 * 80;
                    const int high = part[16 + row * 16 + at % 16];
                    const int low = below ? part[at % 16] >> row * 2 & 3 : part[row * 4 + at % 16 / 4] >> at % 4 * 2 & 3;
                    good &= (high << 2 | low) == p.row(c, y)[x];
                }
        CHECK(good, "mt2110, %d", below);
    }

    b = packed("nv12_10be_8l128", 60, 140, p, l); // 75 bytes per row in 10 tiles of 8 bytes
    CHECK(l.size == 80 * 256 + 80 * 128);
    good = true;
    for (int c = 0; c < 3; ++c)
        for (int y = 0; y < p.planeHeight(c); ++y)
            for (int x = 0; x < p.planeWidth(c); ++x) {
                int value = 0;
                for (int i = 0; i < 10; ++i) {
                    const int bit = (c ? 2 * x + c - 1 : x) * 10 + i, byte = bit / 8;
                    const size_t at = l.planes[c > 0].offset + size_t(y / 128 * 80 * 128 + byte / 8 * 1024 + y % 128 * 8 + byte % 8);
                    value = value << 1 | (b[at] >> (7 - bit % 8) & 1);
                }
                good &= value == p.row(c, y)[x];
            }
    CHECK(good, "nv12_10be_8l128");

    b = packed("nv12_8l128", 20, 130, p, l);
    CHECK(l.size == 24 * 256 + 24 * 128 && b[1024 * 2 + 5 * 8 + 3] == p.row(0, 5)[19] && b[1024 * 3 + 1 * 8 + 2] == p.row(0, 129)[2]
          && b[24 * 256 + 1024 + 64 * 8 + 1] == p.row(2, 64)[4]);
    b = packed("p010_4l4", 10, 6, p, l); // a tile has 32 bytes
    CHECK(l.size == 24 * 8 + 24 * 4);
    const auto high = [&](size_t at) { return (b[at] | b[at + 1] << 8) >> 6; };
    CHECK(high(32 + 3 * 8 + 4) == p.row(0, 3)[6] && high(3 * 32 + 8 + 2) == p.row(0, 5)[1] && high(24 * 8 + 32 + 2 * 8 + 2) == p.row(2, 2)[2]);
    b = packed("nv15_4l4", 10, 6, p, l); // 20 bytes
    CHECK(l.size == 15 * 8 + 15 * 4);
    CHECK((b[20 + 2 * 5] | (b[20 + 2 * 5 + 1] & 3) << 8) == p.row(0, 2)[4] && (b[3 * 20 + 5 + 3] >> 6 | b[3 * 20 + 5 + 4] << 2) == p.row(0, 5)[3]
          && (b[15 * 8 + 20 + 5 + 1] >> 2 | (b[15 * 8 + 20 + 5 + 2] & 15) << 6) == p.row(2, 1)[2]);
}

// Every format returns what was written, also with sizes that do not fit to its groups
void roundTrip()
{
    for (const XvFormat &f : xvFormats())
        for (const auto &[w, h] : {std::pair{64, 48}, {50, 34}, {17, 13}, {1, 1}, {131, 70}, {70, 291}})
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
    // Every pair of depths, by the definition of both ranges
    for (const int a : {8, 9, 10, 12, 14, 16})
        for (const int b : {8, 9, 10, 12, 14, 16})
            for (const XvRange range : {XvRange::Limited, XvRange::Full}) {
                const auto name = [](int bits) { return bits == 8 ? std::string("yuv444p") : "yuv444p" + std::to_string(bits) + "le"; };
                XvPicture p = noise(40, 40, *xvFindFormat(name(a)));
                p.color.range = range;
                const XvPicture out = convert(p, name(b).c_str());
                int wrong = 0;
                for (int c = 0; c < 3; ++c)
                    for (int y = 0; y < 40; ++y)
                        for (int x = 0; x < 40; ++x) {
                            const double v = p.sample(c, x, y), full = double((1 << b) - 1) / ((1 << a) - 1), middle = 1 << (a - 1);
                            const double exact = range == XvRange::Limited ? std::ldexp(v, b - a) : c ? (v - middle) * full + (1 << (b - 1)) : v * full;
                            wrong += std::fabs(out.sample(c, x, y) - std::clamp(exact, 0.0, double((1 << b) - 1))) > 0.5 + 1.0 / 128;
                        }
                CHECK(wrong == 0, "%d to %d bit, %s: %d", a, b, xvName(range), wrong);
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

    // Reference values that a separate program has computed with the formulas of ST 2084, BT.2100, BT.1886, BT.2390,
    // BT.709 and BT.2020: eight colours up to 900 nits, 12 bit; SDR in 10 bit for a peak of 1000 and SDR white of 203 nits
    const std::array<Yuv, 8> nits = {{{1124, 2048, 2048}, {1798, 2013, 2072}, {2267, 2018, 2056}, {2543, 2048, 2048}, {2850, 2048, 2048}, {1782, 1955, 1968}, {2052, 2164, 2082}, {2696, 2048, 2048}}};
    const std::pair<XvToneCurve, std::array<Yuv, 8>> toned[] = {
        {XvToneCurve::BT2390, {{{251, 512, 512}, {552, 489, 538}, {840, 482, 525}, {923, 512, 512}, {940, 512, 512}, {538, 452, 421}, {673, 617, 550}, {937, 512, 512}}}},
        {XvToneCurve::Mobius, {{{251, 512, 512}, {552, 489, 538}, {795, 484, 524}, {884, 512, 512}, {935, 512, 512}, {538, 452, 421}, {638, 611, 548}, {914, 512, 512}}}},
        {XvToneCurve::Hable, {{{203, 512, 512}, {420, 495, 531}, {642, 490, 522}, {785, 512, 512}, {924, 512, 512}, {409, 469, 445}, {516, 590, 541}, {859, 512, 512}}}},
        {XvToneCurve::Reinhard, {{{249, 512, 512}, {507, 491, 536}, {718, 487, 523}, {827, 512, 512}, {927, 512, 512}, {494, 458, 429}, {576, 600, 544}, {878, 512, 512}}}},
        {XvToneCurve::Clip, {{{251, 512, 512}, {552, 489, 538}, {917, 479, 526}, {940, 512, 512}, {940, 512, 512}, {538, 452, 421}, {728, 626, 554}, {940, 512, 512}}}}};
    for (const auto &[curve, expected] : toned) {
        XvToneMapping tone;
        tone.curve = curve;
        tone.sourcePeak = 1000;
        for (size_t i = 0; i < 8; ++i)
            NEAR(convertColor("yuv444p12le", nits[i], hdr, sdr, tone, "yuv444p10le"), expected[i], 1);
    }
    const std::array<Yuv, 8> nitsHlg = {{{923, 2048, 2048}, {1996, 1960, 2110}, {2846, 1990, 2063}, {3264, 2048, 2048}, {3703, 2048, 2048}, {1966, 1829, 1851}, {2485, 2279, 2120}, {3485, 2048, 2048}}};
    const std::array<Yuv, 8> video = {{{606, 2048, 2048}, {1707, 1828, 2244}, {3484, 1621, 1999}, {3760, 2048, 2048}, {1985, 1675, 1380}, {1668, 2042, 2838}, {1607, 3042, 1922}, {356, 2070, 2028}}};
    const std::array<Yuv, 8> videoPq = {{{744, 2048, 2048}, {1571, 1941, 2105}, {2219, 1940, 2040}, {2291, 2048, 2048}, {1733, 1883, 1919}, {1589, 2025, 2268}, {1527, 2394, 2046}, {404, 2078, 2033}}};
    const std::array<Yuv, 8> videoHlg = {{{568, 2048, 2048}, {1557, 1847, 2171}, {2767, 1828, 2034}, {2884, 2048, 2048}, {1877, 1699, 1748}, {1601, 1982, 2548}, {1470, 2813, 2035}, {346, 2069, 2038}}};
    for (size_t i = 0; i < 8; ++i) {
        NEAR(convertColor("yuv444p12le", nits[i], hdr, hlg), nitsHlg[i], 1);
        NEAR(convertColor("yuv444p12le", nitsHlg[i], hlg, hdr), nits[i], 2); // from rounded values
        NEAR(convertColor("yuv444p12le", video[i], sdr, hdr), videoPq[i], 1);
        NEAR(convertColor("yuv444p12le", video[i], sdr, hlg), videoHlg[i], 1);
    }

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

// While playing, only what the window shows is converted
void preview()
{
    XvProcessSettings s;
    s.color = xvColorSdr709();
    s.format = xvFindFormat("yuv420p");
    s.crop = {33, 20, 500, 300};
    s.rounding = XvRounding::Ordered;
    // Enlarged: the same samples as in the whole result
    XvPicture source = noise(640, 360, *xvFindFormat("yuv420p10le"));
    source.color = xvColorHdr10();
    const XvPicture whole = XvProcessor(s).process(source);
    for (const XvRectF &visible : {XvRectF{120.5, 60, 100, 70}, {0, 0, 90, 80}, {399, 230.25, 101, 69.75}, {-20, 100, 150, 100}}) {
        const auto p = xvPreviewOf(s, 640, 360, visible, int(visible.width * 4), int(visible.height * 4));
        CHECK(p && !p->reduced && p->wholeWidth == 500 && p->wholeHeight == 300);
        if (!p)
            continue;
        const XvPicture part = XvProcessor(p->settings).process(source);
        CHECK(part.color == whole.color && part.width() == int(p->area.width) && part.width() < 300);
        const int left = int(p->area.x), top = int(p->area.y);
        bool same = true;
        for (int y = std::max(int(visible.y), 0); y < std::min(int(std::ceil(visible.y + visible.height)), 300); ++y)
            for (int x = std::max(int(visible.x), 0); x < std::min(int(std::ceil(visible.x + visible.width)), 500); ++x) {
                const bool inside = x >= left && y >= top && x < left + part.width() && y < top + part.height();
                CHECK(inside, "%d %d", x, y);
                for (int c = 0; inside && c < 3; ++c)
                    same &= part.sample(c, x - left, y - top) == whole.sample(c, x, y);
            }
        CHECK(same, "%f %f", visible.x, visible.y);
    }

    // Smaller than it is: looks the same and is at the same place
    const int w = 1920, h = 1080;
    source = XvPicture(w, h, 10, 1, 1, true, false);
    source.color = xvColorHdr10();
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) {
            const double wave = std::sin(x / 23.0) * std::cos(y / 31.0);
            const bool box = x > 700 && x < 1000 && y > 300 && y < 500;
            source.row(0, y)[x] = uint16_t(box ? 700 : 300 + 150 * wave + 100.0 * x / w);
            source.row(1, y / 2)[x / 2] = uint16_t(512 + 60 * std::sin(y / 90.0));
            source.row(2, y / 2)[x / 2] = uint16_t(box ? 600 : 512 + 60 * std::cos(x / 110.0));
        }
    s.crop = {};
    const auto compare = [&](const XvRectF &visible, int width, int height) {
        const XvPicture all = XvProcessor(s).process(source);
        const auto p = xvPreviewOf(s, w, h, visible, width, height);
        CHECK(p && p->reduced && p->wholeWidth == all.width() && p->wholeHeight == all.height());
        if (!p)
            return;
        const XvPicture small = XvProcessor(p->settings).process(source);
        CHECK(small.width() * small.height() < all.width() * all.height() * 3 / 4 && small.width() >= width - 1);
        std::vector<uint8_t> a(size_t(width * height) * 4), b(a.size());
        XvRenderer one, two;
        one.render(all, {}, visible, width, height, a.data(), width * 4);
        const double kx = small.width() / p->area.width, ky = small.height() / p->area.height;
        two.render(small, {}, {(visible.x - p->area.x) * kx, (visible.y - p->area.y) * ky, visible.width * kx, visible.height * ky}, width, height,
                   b.data(), width * 4);
        double sum = 0;
        for (size_t i = 0; i < a.size(); ++i)
            sum += (a[i] - b[i]) * (a[i] - b[i]);
        const double psnr = 10 * std::log10(255.0 * 255 / std::max(sum * 4 / 3 / double(a.size()), 1e-9));
        std::printf("preview %dx%d: %.1f dB\n", width, height, psnr);
        CHECK(psnr > 38, "%.1f dB", psnr);
    };
    compare({0, 0, w, h}, 640, 360);
    compare({500.5, 200, 900, 506.25}, 640, 360);
    s.crop = {101, 50, 1600, 900};
    s.width = 1280, s.height = 720;
    compare({300, 200, 700, 393.75}, 480, 270);

    CHECK(!xvPreviewOf(s, w, h, {0, 0, 1280, 720}, 1200, 675));   // hardly smaller
    CHECK(!xvPreviewOf(s, w, h, {100, 100, 100, 100}, 400, 400)); // scaled: the samples would be others
    s.width = s.height = 0;
    s.rounding = XvRounding::ErrorDiffusion;
    CHECK(!xvPreviewOf(s, w, h, {100, 100, 100, 100}, 400, 400) && xvPreviewOf(s, w, h, {0, 0, 1600, 900}, 400, 225));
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
    return runCases({{"formats", formats}, {"layouts", layouts}, {"tiles", tiles}, {"roundTrip", roundTrip}, {"ffmpegLayout", ffmpegLayout}, {"ffmpegCodecs", ffmpegCodecs},
                     {"depth", depth}, {"geometry", geometry}, {"color", color}, {"render", render}, {"preview", preview}, {"parallel", parallel}},
                    argc > 1 ? argv[1] : "all");
}
