// Tests of XvMedia. The clips show their frame number as a pattern, see picture().

#include "../libs/XvMedia/src/XvMissing.h"
#include "check.h"

#include <XvMedia/XvExporter.h>
#include <XvMedia/XvSource.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <random>
#include <vector>

using namespace xv;
namespace fs = std::filesystem;

namespace {

std::string media, scratch;
constexpr int Width = 320, Height = 192, Count = 100;

// 10 squares of 32 x 32 pixels are the bits of the frame number, above a gradient that moves
XvPicture picture(int number, const char *format = "yuv420p", int width = Width, int height = Height)
{
    const XvFormat &f = *xvFindFormat(format);
    XvPicture p(width, height, f.depth, f.log2ChromaW, f.log2ChromaH, f.hasChroma(), f.hasAlpha());
    const int unit = 1 << (f.depth - 8);
    for (int y = 0; y < height; ++y)
        for (int x = 0; x < width; ++x)
            p.row(0, y)[x] = uint16_t((y < 32 && x < 320 ? (number >> (x / 32) & 1) ? 210 : 40 : 60 + (x + y + number * 2) % 256 / 2) * unit);
    for (int c = 1; c < 3 && p.hasChroma(); ++c)
        for (int y = 0; y < p.planeHeight(c); ++y)
            for (int x = 0; x < p.planeWidth(c); ++x)
                p.row(c, y)[x] = uint16_t((c == 1 ? 90 + x * 64 / p.planeWidth(1) : 160 - y * 64 / p.planeHeight(1)) * unit);
    if (p.hasAlpha())
        p.fill(3, uint16_t(p.maxValue()));
    return p;
}

int numberIn(const XvPicture &p)
{
    int number = 0;
    for (int bit = 0; bit < 10; ++bit)
        number |= (p.sample(0, bit * 32 + 16, 16) > p.maxValue() / 2) << bit;
    return number;
}

double difference(const XvPicture &a, const XvPicture &b)
{
    double worst = 0;
    for (int c = 0; c < 3; ++c) {
        if (a.hasPlane(c) != b.hasPlane(c) || a.planeWidth(c) != b.planeWidth(c) || a.planeHeight(c) != b.planeHeight(c) || a.depth() != b.depth())
            return 1e9;
        double sum = 0;
        for (int y = 0; a.hasPlane(c) && y < a.planeHeight(c); ++y)
            for (int x = 0; x < a.planeWidth(c); ++x)
                sum += std::abs(a.row(c, y)[x] - b.row(c, y)[x]);
        if (a.hasPlane(c))
            worst = std::max(worst, sum / a.planeWidth(c) / a.planeHeight(c));
    }
    return worst;
}

std::string at(const std::string &name) { return (fs::path(media) / name).string(); }
std::string temporary(const std::string &name) { return (fs::path(scratch) / name).string(); }
// Windows does not delete files that are open. Then main() does it at the end.
void removeFile(const fs::path &path)
{
    std::error_code ignored;
    fs::remove(path, ignored);
}

std::vector<char> contentOf(const std::string &path)
{
    std::ifstream in(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), {}};
}

void writeRaw(const std::string &path, const char *format, int count, int width = Width, int height = Height)
{
    std::ofstream out(path, std::ios::binary);
    const XvFormat &f = *xvFindFormat(format);
    const XvFrameLayout layout = xvFrameLayout(f, width, height);
    std::vector<uint8_t> bytes(layout.size);
    for (int i = 0; i < count; ++i) {
        xvPack(picture(i, format, width, height), f, layout, bytes.data());
        out.write(reinterpret_cast<const char *>(bytes.data()), std::streamsize(bytes.size()));
    }
}

XvRawOptions rawOptions(const char *format, int width = Width, int height = Height)
{
    XvRawOptions o;
    o.format = xvFindFormat(format);
    o.width = width;
    o.height = height;
    return o;
}

struct Clip {
    const char *name;
    int count;
    const char *format;
    bool byTime = true;
};
const Clip Clips[] = {{"h264_bframes.mp4", Count, "yuv420p"},   {"h264_opengop.mkv", Count, "yuv420p"}, {"h264.ts", Count, "yuv420p"},
                      {"hevc10.mkv", Count, "yuv420p10le"},     {"mpeg2.ts", Count, "yuv420p"},         {"mpeg2.vob", Count, "yuv420p"},
                      {"mpeg4.avi", Count, "yuv420p"},          {"raw.h264", Count, "yuv420p", false},  {"vp9.webm", Count, "yuv420p"},
                      {"prores.mov", Count, "yuv422p10le"},     {"ffv1_444p12.mkv", Count, "yuv444p12le"}, {"mjpeg.avi", Count, "yuv420p"},
                      {"wmv2.asf", Count, "yuv420p"},           {"y4m10.y4m", Count, "yuv420p10le"},    {"gray.mkv", Count, "gray"},
                      {"vfr.mkv", Count / 2, "yuv420p"},        {"flv.flv", Count, "yuv420p"},          {"cut.mp4", 62, "yuv420p"},
                      {"h264.mxf", Count, "yuv420p", false},    {"hidden.ivf", Count, "yuv420p"}};

// Every frame is found, no matter from where
void seeking()
{
    for (const Clip &clip : Clips) {
        const std::string name = clip.name;
        if (!fs::exists(at(name))) {
            std::printf("no clip %s\n", clip.name);
            continue;
        }
        std::string error;
        const auto source = xvOpenFFmpeg(at(name), {}, error);
        CHECK(source, "%s: %s", clip.name, error.c_str());
        if (!source)
            continue;
        const XvSourceInfo &info = source->info();
        CHECK(info.frameCount == clip.count, "%s: %d frames", clip.name, int(info.frameCount));
        CHECK(info.width == Width && info.height == Height && info.format && info.format->id == clip.format, "%s: %dx%d %s", clip.name, info.width,
              info.height, info.format ? info.format->id.c_str() : "?");
        const int first = name == "cut.mp4" ? 20 : 0, step = name == "vfr.mkv" ? 2 : 1;
        std::vector<int> order;
        for (int i = 0; i < clip.count; ++i) // forwards
            order.push_back(i);
        std::mt19937 random(7);
        for (int i = 0; i < (clip.byTime ? 40 : 6); ++i)
            order.push_back(int(random() % unsigned(clip.count)));
        for (int i = clip.count - 1; i > clip.count - 25; --i) // backwards
            order.push_back(i);
        for (const int i : order) {
            const XvPicture p = source->read(i, error);
            const int shown = p.isValid() ? numberIn(p) : -1;
            CHECK(shown == first + i * step, "%s: frame %d shows %d %s", clip.name, i, shown, error.c_str());
        }
        const auto copy = source->clone(error); // starts in the middle
        const XvPicture p = copy ? copy->read(clip.count / 2, error) : XvPicture();
        CHECK(p.isValid() && numberIn(p) == first + clip.count / 2 * step, "%s", clip.name);
        CHECK(!source->read(clip.count, error).isValid() && !error.empty());
    }
}

// Reads frames forwards, anywhere and backwards. shows(i) is the number that frame i has to show.
template <class Shows>
void readAll(const char *name, XvSource &source, const Shows &shows)
{
    const int count = int(source.info().frameCount);
    std::vector<int> order;
    for (int i = 0; i < count; ++i)
        order.push_back(i);
    std::mt19937 random(5);
    for (int i = 0; i < 40; ++i)
        order.push_back(int(random() % unsigned(count)));
    for (int i = count - 1; i > count - 25 && i >= 0; --i)
        order.push_back(i);
    std::string error;
    for (const int i : order) {
        const XvPicture p = source.read(i, error);
        const int shown = p.isValid() ? numberIn(p) : -1;
        CHECK(shown == shows(i), "%s: frame %d shows %d instead of %d %s", name, i, shown, shows(i), error.c_str());
    }
}

// Recordings that were put together, where the time starts again: every frame is there
void joined()
{
    for (const auto &[name, count] : {std::pair{"joined.ts", 2 * Count}, std::pair{"joined.vob", 3 * Count}}) {
        std::string error;
        const auto source = xvOpenFFmpeg(at(name), {}, error);
        CHECK(source && source->info().frameCount == count, "%s: %d frames %s", name, source ? int(source->info().frameCount) : -1, error.c_str());
        if (!source)
            continue;
        CHECK(source->info().frameRate == (XvRational{25, 1}) && !source->info().variableFrameRate && source->info().note.empty());
        readAll(name, *source, [](int i) { return i % Count; });
        const auto copy = source->clone(error); // jumps into the second part at once
        CHECK(copy && numberIn(copy->read(Count + 42, error)) == 42, "%s", name);
    }
}

// Recordings that begin in the middle: the first frames cannot be decoded and are left out
void cutStart()
{
    for (const char *name : {"h264.ts", "mpeg2.ts"}) {
        const std::vector<char> bytes = contentOf(at(name));
        const std::string path = temporary(std::string("begins_late_") + name);
        const size_t from = bytes.size() * 35 / 100 / 188 * 188;
        std::ofstream(path, std::ios::binary).write(bytes.data() + from, std::streamsize(bytes.size() - from));
        std::string error;
        const auto source = xvOpenFFmpeg(path, {}, error);
        const int first = source ? numberIn(source->read(0, error)) : -1;
        CHECK(first > 10 && first < 70 && source->info().frameCount == Count - first, "%s begins with %d, %d frames %s", name, first,
              source ? int(source->info().frameCount) : -1, error.c_str());
        if (source)
            readAll(name, *source, [&](int i) { return first + i; });
        removeFile(path);
    }
}

// AVI leaves frames out. Each picture stays until the time of the next one.
void dropped()
{
    std::string error;
    const auto source = xvOpenFFmpeg(at("dropped.avi"), {}, error);
    CHECK(source && source->info().frameCount == 70 && source->info().variableFrameRate, "%d frames %s", source ? int(source->info().frameCount) : -1, error.c_str());
    for (int i = 0; source && i < 70; ++i) {
        const int number = numberIn(source->read(i, error));
        CHECK(std::lround(source->timeOf(i) * 25) == number, "frame %d shows %d at %f s", i, number, source->timeOf(i));
    }
}

// This codec only stores what changes, but every packet is called a key frame
void falseKeys()
{
    std::string error;
    const auto source = xvOpenFFmpeg(at("rpza.mov"), {}, error);
    CHECK(source && source->info().frameCount == Count, "%s", error.c_str());
    if (!source)
        return;
    std::vector<XvPicture> all;
    for (int i = 0; i < Count; ++i)
        all.push_back(source->read(i, error));
    for (const int i : {50, 97, 3, 64}) {
        const auto copy = source->clone(error);
        const XvPicture p = copy ? copy->read(i, error) : XvPicture();
        CHECK(p.isValid() && numberIn(p) == i && difference(p, all[size_t(i)]) == 0, "frame %d", i);
    }
}

void palettes()
{
    std::string error;
    const auto check = [](const char *name, const XvPicture &p, int x, double r, double g, double b) {
        const double luma = (0.2126 * r + 0.7152 * g + 0.0722 * b) / 255, unit = p.maxValue() == 1023 ? 4 : 1;
        const double wanted[3] = {(16 + 219 * luma) * unit, (128 + 224 * (b / 255 - luma) / 1.8556) * unit, (128 + 224 * (r / 255 - luma) / 1.5748) * unit};
        for (int c = 0; c < 3; ++c)
            CHECK(std::fabs(p.sample(c, x, 100) - wanted[c]) < 12, "%s: plane %d is %d instead of %.0f", name, c, p.sample(c, x, 100), wanted[c]);
    };
    auto source = xvOpenFFmpeg(at("palette.avi"), {}, error);
    CHECK(source && source->info().storedAs == "pal8" && source->info().frameCount == 10, "%s", error.c_str());
    if (source) {
        const XvPicture p = source->read(3, error);
        check("palette.avi", p, 40, 0xE0, 0x40, 0x10);
        check("palette.avi", p, 280, 0x20, 0xA0, 0xE0);
        CHECK(!p.hasAlpha());
    }
    source = xvOpenFFmpeg(at("transparent.png"), {}, error);
    CHECK(source && source->info().storedAs == "pal8", "%s", error.c_str());
    if (source) {
        const XvPicture p = source->read(0, error);
        check("transparent.png", p, 280, 0x20, 0xA0, 0xE0);
        CHECK(p.hasAlpha() && p.sample(3, 40, 100) == 0 && p.sample(3, 280, 100) == p.maxValue());
    }
}

void mirrored()
{
    std::string error;
    const auto plain = xvOpenFFmpeg(at("h264_bframes.mp4"), {}, error), flipped = xvOpenFFmpeg(at("flipped.mp4"), {}, error),
               turned = xvOpenFFmpeg(at("mirrored.mp4"), {}, error);
    CHECK(plain && flipped && turned, "%s", error.c_str());
    if (!plain || !flipped || !turned)
        return;
    CHECK(turned->info().width == Height && turned->info().height == Width);
    const XvPicture a = plain->read(37, error), b = flipped->read(37, error), c = turned->read(37, error);
    int wrong = 0;
    for (int y = 0; y < Height; ++y)
        for (int x = 0; x < Width; ++x)
            wrong += a.sample(0, x, y) != b.sample(0, Width - 1 - x, y) || a.sample(0, x, y) != c.sample(0, y, x);
    CHECK(wrong == 0, "%d pixels", wrong);
}

// ----- A small encoder for interlaced H.264 with one packet per field. The pixels are not compressed (I_PCM). -----

class Bits {
public:
    void put(uint32_t value, int count)
    {
        while (count-- > 0) {
            if (m_free == 0) {
                m_bytes.push_back(0);
                m_free = 8;
            }
            m_bytes.back() = uint8_t(m_bytes.back() | (value >> count & 1) << --m_free);
        }
    }
    void ue(uint32_t value)
    {
        int length = 0;
        while ((value + 1) >> (length + 1))
            ++length;
        put(0, length);
        put(value + 1, length + 1);
    }
    void align() { m_free = 0; }
    // As a NAL unit with its start code
    std::vector<uint8_t> unit(uint8_t header)
    {
        put(1, 1);
        std::vector<uint8_t> out = {0, 0, 0, 1, header};
        int zeros = 0;
        for (const uint8_t b : m_bytes) {
            if (zeros >= 2 && b <= 3) {
                out.push_back(3);
                zeros = 0;
            }
            out.push_back(b);
            zeros = b ? 0 : zeros + 1;
        }
        return out;
    }

private:
    std::vector<uint8_t> m_bytes;
    int m_free = 0;
};

// Frames of 64 x 64 pixels. Frame i has the luma 40 + 10 i in the even rows and 5 more in the odd ones.
void writeFields(const std::string &path, int frames)
{
    std::ofstream file(path, std::ios::binary);
    const auto write = [&](const std::vector<uint8_t> &bytes) { file.write(reinterpret_cast<const char *>(bytes.data()), std::streamsize(bytes.size())); };
    Bits sps;
    sps.put(77, 8), sps.put(0, 8), sps.put(30, 8); // main profile
    sps.ue(0), sps.ue(0), sps.ue(2);               // 4 bits for the number of the frame; shown as decoded
    sps.ue(1), sps.put(0, 1), sps.ue(3), sps.ue(1); // 4 macroblocks wide, 2 high per field
    sps.put(0, 1), sps.put(0, 1), sps.put(1, 1), sps.put(0, 2); // interlaced
    write(sps.unit(0x67));
    Bits pps;
    pps.ue(0), pps.ue(0), pps.put(0, 2), pps.ue(0), pps.ue(0), pps.ue(0), pps.put(0, 3), pps.ue(0), pps.ue(0), pps.ue(0), pps.put(4, 3);
    write(pps.unit(0x68));
    for (int i = 0; i < frames; ++i)
        for (int bottom = 0; bottom < 2; ++bottom) {
            Bits slice;
            slice.ue(0), slice.ue(7), slice.ue(0), slice.put(0, 4), slice.put(1, 1), slice.put(uint32_t(bottom), 1);
            if (!bottom)
                slice.ue(uint32_t(i & 1));
            slice.put(0, bottom ? 1 : 2);
            slice.ue(0), slice.ue(1);
            for (int block = 0; block < 8; ++block) {
                slice.ue(25);
                slice.align();
                for (int k = 0; k < 384; ++k)
                    slice.put(k < 256 ? uint32_t(40 + 10 * i + 5 * bottom) : 128, 8);
            }
            write(slice.unit(bottom ? 0x61 : 0x65)); // only the first field is an IDR picture
        }
}

void fields()
{
    const std::string path = temporary("fields.h264");
    writeFields(path, 12);
    std::string error;
    const auto source = xvOpenFFmpeg(path, {}, error);
    CHECK(source && source->info().frameCount == 12 && source->info().width == 64 && source->info().height == 64, "%d frames %s",
          source ? int(source->info().frameCount) : -1, error.c_str());
    for (const int i : {0, 5, 11, 2}) {
        const XvPicture p = source ? source->read(i, error) : XvPicture();
        CHECK(p.isValid() && p.sample(0, 30, 30) == 40 + 10 * i && p.sample(0, 30, 31) == 45 + 10 * i, "frame %d: %s", i, error.c_str());
    }
}

void info()
{
    std::string error;
    auto source = xvOpenFFmpeg(at("h264_bframes.mp4"), {}, error);
    CHECK(source && source->info().frameRate == (XvRational{25, 1}) && !source->info().variableFrameRate && source->info().codec == "h264");
    CHECK(source && std::fabs(source->timeOf(50) - 2) < 1e-6 && source->frameAt(2.01) == 50);
    source = xvOpenFFmpeg(at("vfr.mkv"), {}, error);
    CHECK(source && source->info().variableFrameRate);
    for (int i = 0; source && i < 50; ++i)
        CHECK(source->frameAt(source->timeOf(i) + 0.001) == i, "%d", i);
    source = xvOpenFFmpeg(at("odd.ts"), {}, error);
    CHECK(source && source->info().frameRate == (XvRational{50, 1}) && source->info().width == 326 && source->info().height == 198);
    source = xvOpenFFmpeg(at("vc2.drc"), {}, error); // without a container; the times are nonsense, but the video knows its rate
    CHECK(source && source->info().frameRate == (XvRational{25, 1}) && !source->info().variableFrameRate, "%s", error.c_str());
    source = xvOpenFFmpeg(at("hdr10.mkv"), {}, error);
    CHECK(source, "%s", error.c_str());
    if (source) {
        const XvColorInfo &c = source->info().color;
        CHECK(c.transfer == XvTransfer::PQ && c.primaries == XvPrimaries::BT2020 && c.matrix == XvMatrix::BT2020 && c.range == XvRange::Limited);
        CHECK(std::fabs(c.peakNits - 1200) < 1, "%f", c.peakNits);
    }
    source = xvOpenFFmpeg(at("rgb.png"), {}, error);
    CHECK(source && source->info().frameCount == 1 && source->info().format->id == "yuv444p10le", "%s", error.c_str());
    source = xvOpenFFmpeg(at("gray_alpha.png"), {}, error);
    CHECK(source && source->info().format->id == "ya8", "%s", error.c_str());
    if (source) {
        const XvPicture p = source->read(0, error);
        CHECK(p.hasAlpha() && !p.hasChroma() && p.sample(3, 100, 100) == 255 && difference(p, picture(0, "gray")) == 0);
    }
    source = xvOpenFFmpeg(at("rotated.mp4"), {}, error);
    CHECK(source && source->info().width == Height && source->info().height == Width, "%s", error.c_str());
    if (source) { // the first row of squares is now a column
        const XvPicture p = source->read(5, error), turned = picture(5);
        const bool right = p.sample(0, Height - 17, 16) > 128;
        for (int bit = 0; bit < 10; ++bit) {
            const int y = right ? bit * 32 + 16 : Width - 1 - bit * 32 - 16, x = right ? Height - 17 : 16;
            CHECK(std::abs(p.sample(0, x, y) - turned.sample(0, bit * 32 + 16, 16)) < 20, "bit %d", bit);
        }
    }
    CHECK(!xvOpenFFmpeg(at("sound.wav"), {}, error) && !error.empty());
    CHECK(!xvOpenFFmpeg(at("missing.mp4"), {}, error) && !error.empty());
    int calls = 0;
    CHECK(!xvOpenFFmpeg(at("h264_bframes.mp4"), [&](const XvProgress &) { return ++calls, XvContinue::Cancel; }, error) && calls == 1);
}

// Files that end in the middle still give what is there
void damaged()
{
    for (const char *name : {"h264.ts", "mpeg2.ts", "h264_opengop.mkv"}) {
        std::vector<char> bytes = contentOf(at(name));
        const std::string path = temporary(std::string("damaged_") + name);
        std::ofstream(path, std::ios::binary).write(bytes.data(), std::streamsize(bytes.size() * 6 / 10));
        std::string error;
        const auto source = xvOpenFFmpeg(path, {}, error);
        CHECK(source && source->info().frameCount > 20, "%s", error.c_str());
        XvExportOptions o;
        o.path = temporary("damaged.yuv");
        o.settings.format = xvFindFormat("yuv420p");
        o.last = source ? source->info().frameCount - 1 : 0;
        const XvExportResult r = source ? xvExport(*source, o, {}) : XvExportResult{};
        CHECK(r.ok && r.frames > 20, "%s: %s", name, r.error.c_str());
        removeFile(path);
        removeFile(o.path);
    }
}

void raw()
{
    for (const char *format : {"yuv420p", "nv12", "v210", "yuyv422", "p010le", "yuv420p10le", "xv30le", "gray", "m420", "mt2110t", "ya8", "y410le"}) {
        const std::string path = temporary(std::string("raw_") + format);
        writeRaw(path, format, 5);
        std::string error;
        XvRawOptions o = rawOptions(format);
        const auto source = xvOpenRaw(path, o, error);
        CHECK(source && source->info().frameCount == 5 && source->info().note.empty(), "%s: %s", format, error.c_str());
        for (int i = 4; source && i >= 0; --i)
            CHECK(difference(source->read(i, error), picture(i, format)) == 0, "%s %d", format, i);
        removeFile(path);
    }
    // A header, gaps between the frames, long rows and additional rows
    const XvFormat &f = *xvFindFormat("nv12");
    XvRawOptions o = rawOptions("nv12");
    o.offset = 100;
    o.gap = 7;
    o.rows = {.align = 1, .stride = 384, .sliceHeight = 208};
    const XvFrameLayout layout = xvFrameLayout(f, Width, Height, o.rows);
    CHECK(layout.size == 384 * 208 * 3 / 2, "%zu", layout.size);
    const std::string path = temporary("strange.nv12");
    {
        std::ofstream out(path, std::ios::binary);
        out.write(std::string(100, 'h').data(), 100);
        std::vector<uint8_t> bytes(layout.size + 7);
        for (int i = 0; i < 3; ++i) {
            xvPack(picture(i, "nv12"), f, layout, bytes.data());
            out.write(reinterpret_cast<const char *>(bytes.data()), std::streamsize(i < 2 ? bytes.size() : layout.size));
        }
    }
    std::string error;
    const auto source = xvOpenRaw(path, o, error);
    CHECK(source && source->info().frameCount == 3 && source->info().note.empty(), "%s", error.c_str());
    for (int i = 0; source && i < 3; ++i)
        CHECK(difference(source->read(i, error), picture(i, "nv12")) == 0);
    const auto wrong = xvOpenRaw(path, rawOptions("yuv420p"), error);
    CHECK(wrong && !wrong->info().note.empty()); // says that something remains
    CHECK(!xvOpenRaw(path, rawOptions("yuv420p", 8000, 8000), error) && !error.empty());
    removeFile(path);
}

void names()
{
    const std::tuple<const char *, int, int, double, const char *> cases[] = {
        {"foreman_cif.yuv", 352, 288, 25, "yuv420p"},
        {"akiyo_qcif_30fps.yuv", 176, 144, 30, "yuv420p"},
        {"BasketballDrive_1920x1080_50.yuv", 1920, 1080, 50, "yuv420p"},
        {"park_joy_1080p50_nv12.raw", 1920, 1080, 50, "nv12"},
        {"Tango2_3840x2160_60fps_10bit_420.yuv", 3840, 2160, 60, "yuv420p10le"},
        {"clip_1280x720_23.976fps_yuv422p10le.yuv", 1280, 720, 24000.0 / 1001, "yuv422p10le"},
        {"x_720x576_p210le.yuv", 720, 576, 25, "p210le"},
        {"capture-1280x720-30fps-10b-422.yuv", 1280, 720, 30, "yuv422p10le"},
        {"dump_640x480_nv12_64l32.bin", 640, 480, 25, "nv12_64l32"},
        {"screen.720p.uyvy", 1280, 720, 25, "uyvy422"},
        {"sdi_1920x1080.v210", 1920, 1080, 25, "v210"},
        {"decoder_1920x1080_mt2110t.yuv", 1920, 1080, 25, "mt2110t"},
        {"cam_640x480_30fps.y10p", 640, 480, 30, "gray10mipi"},
        {"alpha_1280x720_y410.raw", 1280, 720, 25, "y410le"},
        {"jpeg_1280x720_yuvj422p.yuv", 1280, 720, 25, "yuv422p"},
        // Exported from a video with a name that says something else
        {"Movie.2160p50.HDR10.10bit.yuv420p10le_1920x1080_25fps_nv12.yuv", 1920, 1080, 25, "nv12"},
        {"clip_3840x2160_60fps_p010le_pq_1280x720_30fps_yuv420p_000123.yuv", 1280, 720, 30, "yuv420p"},
        {"test_4k_i420.yuv", 3840, 2160, 25, "yuv420p"}};
    for (const auto &[name, w, h, fps, format] : cases) {
        const XvRawGuess g = xvGuessRaw(std::string("/some/1x1_dir/") + name);
        CHECK(g.sizeKnown && g.options.width == w && g.options.height == h && std::fabs(g.options.frameRate.value() - fps) < 0.001
                  && g.options.format->id == format,
              "%s: %dx%d %.3f %s", name, g.options.width, g.options.height, g.options.frameRate.value(), g.options.format->id.c_str());
    }
    CHECK(!xvGuessRaw("video.yuv").sizeKnown);
    CHECK(xvGuessRaw("a_64x64_yuvj420p.yuv").options.color.range == XvRange::Full && xvGuessRaw("a_64x64_yuv420p.yuv").options.color.range == XvRange::Unknown);
    CHECK(xvLooksRaw("a.yuv") && xvLooksRaw("a.NV12") && xvLooksRaw("b.v210") && !xvLooksRaw("a.mp4") && !xvLooksRaw("a.y4m") && !xvLooksRaw("a"));
    // Names that the program makes are understood completely
    for (const XvFormat &f : xvFormats())
        for (XvColorInfo c : {xvColorSdr709(), xvColorSdr601(false), xvColorHdr10(), xvColorHlg(), xvColorSdr2020(),
                              XvColorInfo{XvMatrix::BT709, XvPrimaries::DisplayP3, XvTransfer::SRGB}, XvColorInfo{XvMatrix::BT2020, XvPrimaries::DciP3, XvTransfer::PQ},
                              XvColorInfo{XvMatrix::YCgCo, XvPrimaries::BT709, XvTransfer::Gamma22}, XvColorInfo{XvMatrix::BT601, XvPrimaries::BT601_625, XvTransfer::Linear}}) {
            c.range = f.depth == 8 ? XvRange::Full : XvRange::Limited;
            c.site = f.log2ChromaH ? XvChromaSite::TopLeft : XvChromaSite::Left;
            c.peakNits = c.transfer == XvTransfer::PQ ? 1200 : 0;
            c = xvResolveColor(c, 1920, 1080);
            const std::string name = "My HDR10 720p 12bit bt2020 full clip 2_" + xvRawNameFor(1920, 1080, {30000, 1001}, f, c) + ".yuv";
            const XvRawGuess g = xvGuessRaw(name);
            const XvColorInfo got = xvResolveColor(g.options.color, g.options.width, g.options.height);
            CHECK(g.options.format == &f && g.options.width == 1920 && g.options.height == 1080 && g.options.frameRate == (XvRational{30000, 1001})
                      && got == c,
                  "%s: %s", name.c_str(), g.options.format->id.c_str());
        }
}

void exporting()
{
    const std::string input = temporary("export_in.yuv");
    writeRaw(input, "yuv420p", 30);
    std::string error;
    const auto source = xvOpenRaw(input, rawOptions("yuv420p"), error);
    CHECK(source, "%s", error.c_str());
    if (!source)
        return;
    // A range of frames without changes is a copy of the bytes
    XvExportOptions o;
    o.path = temporary("export_out.yuv");
    o.first = 7;
    o.last = 21;
    o.settings.format = xvFindFormat("yuv420p");
    int64_t reported = 0;
    XvExportResult r = xvExport(*source, o, [&](int64_t done, int64_t total) {
        CHECK(done == reported + 1 && total == 15);
        reported = done;
        return true;
    });
    const std::vector<char> all = contentOf(input), part = contentOf(o.path);
    const size_t frame = Width * Height * 3 / 2;
    CHECK(r.ok && r.frames == 15 && r.bytes == 15 * frame && reported == 15, "%s", r.error.c_str());
    CHECK(xvExportSize(source->info(), o) == 15 * frame);
    CHECK(part.size() == 15 * frame && !std::memcmp(part.data(), all.data() + 7 * frame, part.size()));

    // To every format and back
    for (const XvFormat &f : xvFormats()) {
        o.first = o.last = 13;
        o.settings.format = &f;
        o.path = temporary("one_" + f.id);
        r = xvExport(*source, o, {});
        CHECK(r.ok, "%s: %s", f.id.c_str(), r.error.c_str());
        const auto back = xvOpenRaw(o.path, rawOptions(f.id.c_str()), error);
        const XvPicture p = back ? back->read(0, error) : XvPicture();
        CHECK(p.isValid() && back->info().frameCount == 1 && numberIn(p) == 13, "%s", f.id.c_str());
        removeFile(o.path);
    }

    // Y4M is read by FFmpeg
    for (const char *format : {"yuv420p", "yuv422p10le", "yuv444p12le", "gray", "yuva444p", "yuv411p"}) {
        o.kind = XvExportKind::Y4m;
        o.first = 3;
        o.last = 8;
        o.settings.format = xvFindFormat(format);
        o.path = temporary(std::string(format) + ".y4m");
        o.frameRate = {30000, 1001};
        r = xvExport(*source, o, {});
        const auto back = r.ok ? xvOpenFFmpeg(o.path, {}, error) : nullptr;
        CHECK(back && back->info().frameCount == 6 && back->info().format->id == format && back->info().frameRate == o.frameRate, "%s: %s %s", format,
              r.error.c_str(), error.c_str());
        for (int i = 0; back && i < 6; ++i)
            CHECK(numberIn(back->read(i, error)) == i + 3, "%s", format);
        removeFile(o.path);
    }
    // Its header cannot say that it is HDR; the name does
    o.settings.format = xvFindFormat("yuv420p10le");
    o.settings.color = xvColorHdr10();
    for (const bool named : {true, false}) {
        o.path = temporary(named ? "clip_" + xvRawNameFor(Width, Height, o.frameRate, *o.settings.format, xvDescribeOutput(Width, Height, {}, o.settings).color) + ".y4m"
                                 : std::string("clip.y4m"));
        const auto back = xvExport(*source, o, {}).ok ? xvOpenFFmpeg(o.path, {}, error) : nullptr;
        CHECK(back && back->info().color.range == XvRange::Limited && back->info().color.isHdr() == named, "%s", o.path.c_str());
        if (back && named)
            CHECK(back->read(0, error).color.transfer == XvTransfer::PQ && back->info().color.matrix == XvMatrix::BT2020 && back->info().color.peakNits == 203);
        removeFile(o.path);
    }
    o.settings.color = {};
    o.settings.format = xvFindFormat("nv12");
    CHECK(!xvExport(*source, o, {}).ok && !xvFitsY4m(*xvFindFormat("nv12")));

    // One file per frame
    o.kind = XvExportKind::FilePerFrame;
    o.path = temporary("single.yuv");
    r = xvExport(*source, o, {});
    CHECK(r.ok && r.frames == 6 && !fs::exists(o.path));
    for (int i = 3; i <= 8; ++i) {
        const std::string path = xvFramePath(o.path, i);
        CHECK(fs::exists(path) && fs::file_size(path) == frame, "%s", path.c_str());
        removeFile(path);
    }

    // Files that exist already stay as they are if it is canceled, and are replaced only at the end
    const std::string old = xvFramePath(o.path, 4);
    std::ofstream(old) << "old";
    r = xvExport(*source, o, [&](int64_t done, int64_t) { return done < 4; });
    CHECK(r.canceled && fs::file_size(old) == 3 && !fs::exists(xvFramePath(o.path, 3)) && !fs::exists(old + ".part"));
    r = xvExport(*source, o, [&](int64_t done, int64_t total) { return done == total || fs::file_size(old) == 3; });
    CHECK(r.ok && fs::file_size(old) == frame, "%s", r.error.c_str());
    for (int i = 3; i <= 8; ++i)
        removeFile(xvFramePath(o.path, i));
    // A frame may have the name of the video that is open
    const std::string open = temporary("video_000005.yuv");
    fs::copy_file(input, open);
    o.path = temporary("video.yuv");
    {
        const auto same = xvOpenRaw(open, rawOptions("yuv420p"), error);
        CHECK(same && !xvExport(*same, o, {}).ok && contentOf(open) == all && !fs::exists(xvFramePath(o.path, 3)));
    }
    removeFile(open);

    // Every frame of a range, cropped, scaled and in another format, is what XvProcessor makes
    o = {};
    o.path = temporary("edited.yuv");
    o.first = 5;
    o.last = 24;
    o.settings.crop = {31, 17, 222, 140};
    o.settings.width = 333;
    o.settings.height = 210;
    o.settings.filter = XvFilter::Lanczos;
    o.settings.format = xvFindFormat("p010le");
    r = xvExport(*source, o, {});
    XvRawOptions edited = rawOptions("p010le");
    edited.width = 333;
    edited.height = 210;
    {
        const auto back = xvOpenRaw(o.path, edited, error);
        CHECK(r.ok && back && back->info().frameCount == 20 && back->info().note.empty(), "%s %s", r.error.c_str(), error.c_str());
        const XvProcessor processor(o.settings);
        for (int i = 0; back && i < 20; ++i)
            CHECK(difference(back->read(i, error), processor.process(source->read(i + 5, error))) == 0, "frame %d", i);
    }
    removeFile(o.path);

    // The shape of the pixels: PAL has 16:15, and 768 x 576 are square ones
    const std::string pal = temporary("pal.y4m");
    {
        std::ofstream out(pal, std::ios::binary);
        out << "YUV4MPEG2 W720 H576 F25:1 Ip A16:15 C420mpeg2\nFRAME\n" << std::string(720 * 576 * 3 / 2, '\x80');
    }
    {
        const auto wide = xvOpenFFmpeg(pal, {}, error);
        CHECK(wide && wide->info().pixelAspect == (XvRational{16, 15}), "%s", error.c_str());
        const std::tuple<XvRect, int, int, XvRational> shapes[] = {
            {{}, 0, 0, {16, 15}}, {{100, 50, 400, 300}, 0, 0, {16, 15}}, {{}, 768, 576, {1, 1}}, {{}, 360, 576, {32, 15}}, {{0, 0, 360, 576}, 720, 576, {8, 15}}};
        for (const auto &[crop, width, height, shape] : shapes) {
            XvExportOptions y;
            y.path = temporary("shape.y4m");
            y.kind = XvExportKind::Y4m;
            y.settings.format = xvFindFormat("yuv420p");
            y.settings.crop = crop;
            y.settings.width = width;
            y.settings.height = height;
            const bool ok = wide && xvExport(*wide, y, {}).ok;
            const auto back = ok ? xvOpenFFmpeg(y.path, {}, error) : nullptr;
            CHECK(back && back->info().pixelAspect == shape, "%dx%d: %d:%d", width, height, back ? back->info().pixelAspect.num : 0,
                  back ? back->info().pixelAspect.den : 0);
        }
        removeFile(temporary("shape.y4m"));
    }
    removeFile(pal);

    // Nothing remains after an error or when canceled
    o = {};
    o.first = 3;
    o.last = 8;
    o.settings.format = xvFindFormat("yuv420p");
    o.path = temporary("canceled.yuv");
    r = xvExport(*source, o, [](int64_t done, int64_t) { return done < 2; });
    CHECK(!r.ok && r.canceled && !fs::exists(o.path) && !fs::exists(o.path + ".part"));
    o.path = input;
    CHECK(!xvExport(*source, o, {}).ok && contentOf(input) == all); // would overwrite the source
    o.path = temporary("nowhere/file.yuv");
    CHECK(!xvExport(*source, o, {}).ok);
    o.path = temporary("range.yuv");
    o.last = 30;
    CHECK(!xvExport(*source, o, {}).ok);
    removeFile(input);
    removeFile(temporary("export_out.yuv"));
}

// libVLC gives the same pictures as FFmpeg
void vlc(const char *name, int lost = 0, double tolerance = 0)
{
    std::string error;
    const auto a = xvOpenFFmpeg(at(name), {}, error);
    const auto b = xvOpenVlc(at(name), {}, {}, error);
    CHECK(a && b, "%s: %s", name, error.c_str());
    if (!a || !b)
        return;
    const XvSourceInfo &info = b->info();
    CHECK(info.frameCount >= Count - lost && info.frameCount <= Count && info.width == a->info().width && info.height == a->info().height
              && info.format == a->info().format,
          "%s: %d frames, %dx%d %s", name, int(info.frameCount), info.width, info.height, info.format->id.c_str());
    CHECK(info.frameRate == a->info().frameRate && info.pixelAspect == a->info().pixelAspect, "%s: %d/%d", name, info.frameRate.num, info.frameRate.den);
    for (const int i : {0, 1, 2, 50, 97, 98, 99, 3})
        if (i < info.frameCount - lost) {
            const XvPicture p = b->read(i, error), q = a->read(i, error);
            CHECK(p.isValid() && numberIn(p) == i && difference(p, q) <= tolerance, "%s: frame %d shows %d, difference %f", name, i,
                  p.isValid() ? numberIn(p) : -1, p.isValid() ? difference(p, q) : 0);
        }
}

// A picture that stands still, with so few frames per second that libVLC repeats them itself
void vlcStill()
{
    std::string error;
    const auto source = xvOpenVlc(at("still.avi"), {}, {}, error);
    CHECK(source && source->info().frameCount == 30 && source->info().frameRate == (XvRational{10, 1}), "%d frames %s",
          source ? int(source->info().frameCount) : -1, error.c_str());
    if (source)
        CHECK(source->read(29, error).isValid() && source->info().note.empty(), "%s", source->info().note.c_str());
}

void missing()
{
    using List = std::vector<uint64_t>;
    using Found = std::vector<std::pair<size_t, size_t>>;
    // The start: the first or second picture is missing, or none
    CHECK(findMissing({2, 3, 4, 5}, {1, 2, 3, 4}, true) == (Found{{0, 0}}));
    CHECK(findMissing({1, 3, 4, 5}, {1, 2, 3, 4}, true) == (Found{{1, 1}}));
    CHECK(findMissing({3, 4, 5, 6}, {1, 2, 3, 4}, true) == (Found{{0, 0}, {0, 1}}));
    CHECK(findMissing({1, 2, 3, 4}, {1, 2, 3, 4}, true).empty());
    CHECK(findMissing({1, 2, 3, 4}, {1, 3, 4, 5}, true).empty());                 // the other one lacks it
    CHECK(findMissing({1, 3, 4, 5}, {2, 3, 4, 5}, true).empty());                 // before or after 1? Not certain
    CHECK(findMissing({1, 2, 3}, {7, 8, 9}, true).empty() && findMissing(List{}, {1, 2}, true).empty());
    // The end; the lists begin at different places
    CHECK(findMissing({5, 6, 7, 8}, {6, 7, 8, 9}, false) == (Found{{4, 3}}));
    CHECK(findMissing({5, 6, 7, 9}, {6, 7, 8, 9}, false) == (Found{{3, 2}}));
    CHECK(findMissing({5, 6, 7, 8}, {7, 8}, false).empty() && findMissing({5, 6, 7, 8}, {3, 4, 5, 6, 7, 8}, false).empty());
    // libVLC's counter: packets, pictures and the end
    CHECK(expectedFrames(201, 100, 0, 0, false) == 100 && expectedFrames(201, 99, 0, 0, false) == 100 && expectedFrames(201, 104, 0, 0, false) == 100);
    CHECK(expectedFrames(200, 99, 0, 0, false) == 99);    // a packet without a picture
    CHECK(expectedFrames(301, 100, 0, 0, false) == 100);  // two fields per picture
    CHECK(!expectedFrames(251, 100, 0, 0, false));        // something else
    CHECK(expectedFrames(175, 74, 26, 0, true) == 100);   // 26 packets thrown away
    CHECK(expectedFrames(61, 1, 0, 35, false) == 30 && !expectedFrames(0, 0, 0, 0, false));
}

void vlcOptions()
{
    std::string error;
    XvVlcOptions o;
    o.cacheDirectory = temporary("vlc_cache");
    fs::create_directories(o.cacheDirectory);
    const auto files = [&] {
        std::string names;
        int count = 0;
        for (const auto &entry : fs::directory_iterator(o.cacheDirectory)) {
            names += entry.path().filename().string() + " ";
            ++count;
        }
        if (count > 1)
            std::printf("files: %s\n", names.c_str());
        return count;
    };
    std::ofstream(fs::path(o.cacheDirectory) / "XvYuvEditor-999999999-1.cache") << "left behind"; // by a crash
    o.start = 1;
    o.duration = 1;
    {
        const auto source = xvOpenVlc(at("h264_bframes.mp4"), o, {}, error);
        CHECK(source, "%s", error.c_str());
        if (source) {
            const int first = numberIn(source->read(0, error));
            CHECK(first >= 15 && first <= 26 && source->info().frameCount == 25, "from %d, %d frames", first, int(source->info().frameCount));
        }
        CHECK(files() == 1, "%d", int(files()));
        const auto copy = source ? source->clone(error) : nullptr;
        CHECK(copy && copy->read(3, error).isValid());
    }
    CHECK(files() == 0, "%d", int(files())); // deleted with the last source
    o.start = o.duration = 0;
    auto source = xvOpenVlc(at("h264_bframes.mp4"), o, [](const XvProgress &p) { return p.frames >= 10 ? XvContinue::Stop : XvContinue::Yes; }, error);
    CHECK(source && source->info().frameCount >= 10 && source->info().frameCount < Count, "%s", error.c_str());
    o.speed = 8;
    source = xvOpenVlc(at("h264_bframes.mp4"), o, {}, error);
    CHECK(source && source->info().frameCount > Count / 2 && (source->info().frameCount == Count) == source->info().note.empty(), "%d frames, %s",
          source ? int(source->info().frameCount) : -1, source ? source->info().note.c_str() : error.c_str());
    o.speed = 1;
    source = xvOpenVlc(at("h264_bframes.mp4"), o, [](const XvProgress &) { return XvContinue::Cancel; }, error);
    CHECK(!source && files() == 0);
    o.openTimeout = 3;
    CHECK(!xvOpenVlc(at("missing.mp4"), o, {}, error) && !error.empty());
    CHECK(!xvOpenVlc(at("sound.wav"), o, {}, error) && !error.empty());
    CHECK(files() == 0);
}

// What FFmpeg cannot open goes to libVLC
void fallback()
{
    std::string error;
    auto source = xvOpenMedia(at("h264_bframes.mp4"), {}, {}, error);
    CHECK(source && source->info().engine == XvEngine::FFmpeg, "%s", error.c_str());
    source = xvOpenMedia(at("list.xspf"), {}, {}, error); // a playlist
    CHECK(source && source->info().engine == XvEngine::LibVlc && source->info().frameCount == Count, "%s", error.c_str());
    if (source)
        CHECK(numberIn(source->read(42, error)) == 42);
    XvVlcOptions quick;
    quick.openTimeout = 3;
    CHECK(!xvOpenMedia(at("sound.wav"), quick, {}, error) && error.find("libVLC") != std::string::npos);
}

// Playlists, folders, archives and discs, in which VLC finds the video
void containers()
{
    for (const char *name : {"list.m3u", "list.pls", "list.asx", "folder", "archive.zip", "archive.tar.gz", "odd.ts.gz", "dvd", "dvd/VIDEO_TS/VIDEO_TS.IFO"}) {
        if (!fs::exists(at(name))) {
            std::printf("no clip %s\n", name);
            continue;
        }
        std::string error;
        const auto source = xvOpenMedia(at(name), {}, {}, error);
        CHECK(source && source->info().engine == XvEngine::LibVlc, "%s: %s", name, error.c_str());
        if (!source)
            continue;
        const XvSourceInfo &info = source->info();
        const bool dvd = !std::strncmp(name, "dvd", 3), stream = !std::strcmp(name, "odd.ts.gz");
        const int count = stream ? Count : 25;
        CHECK(info.frameCount >= count - (stream ? 1 : 0) && info.frameCount <= count, "%s: %d frames %s", name, int(info.frameCount), info.note.c_str());
        CHECK(dvd ? info.width == 720 && info.height == 576 && info.pixelAspect == (XvRational{64, 45})
                  : stream ? info.width == 326 && info.height == 198 : info.width == Width && info.height == Height,
              "%s: %dx%d, pixels %d:%d", name, info.width, info.height, info.pixelAspect.num, info.pixelAspect.den);
        CHECK(info.frameRate == (XvRational{stream ? 50 : 25, 1}), "%s: %d/%d", name, info.frameRate.num, info.frameRate.den);
        for (const int i : {0, 7, 20})
            CHECK(numberIn(source->read(i, error)) == i, "%s: frame %d", name, i);
    }
}

} // namespace

int main(int argc, char **argv)
{
    if (argc == 5 && !std::strcmp(argv[1], "write")) { // for make_media.sh: write <file> <format> <frames>
        writeRaw(argv[2], argv[3], std::atoi(argv[4]));
        return 0;
    }
    if (argc < 3) {
        std::printf("test_media <case> <directory with clips>\n");
        return 2;
    }
    media = argv[2];
    scratch = (fs::temp_directory_path() / ("xv_test_" + std::to_string(std::random_device{}()))).string();
    fs::create_directories(scratch);
    const int result = runCases({{"seeking", seeking}, {"info", info}, {"damaged", damaged}, {"raw", raw}, {"names", names}, {"exporting", exporting},
                                 {"vlc_h264", [] { vlc("h264_bframes.mp4"); }}, {"vlc_hevc", [] { vlc("hevc10.mkv"); }},
                                 {"vlc_prores", [] { vlc("prores.mov"); }}, {"vlc_mjpeg", [] { vlc("mjpeg.avi"); }}, {"vlc_ts", [] { vlc("odd.ts", 1); }},
                                 {"vlc_rpza", [] { vlc("rpza.mov", 0, 2); }}, {"joined", joined}, {"cutStart", cutStart}, {"dropped", dropped}, {"falseKeys", falseKeys},
                                 {"palettes", palettes}, {"mirrored", mirrored}, {"fields", fields}, {"containers", containers},
                                 {"vlcStill", vlcStill}, {"missing", missing}, {"vlcOptions", vlcOptions}, {"fallback", fallback}},
                                argv[1]);
    std::error_code ignored;
    fs::remove_all(scratch, ignored);
    return result;
}
