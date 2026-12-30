#include "XvPixel/XvFormat.h"

#include <algorithm>
#include <cctype>
#include <unordered_map>

namespace xv {

namespace {

struct Sampling {
    const char *digits; // as in "yuv420p"
    int w, h;
    const char *name;
};
constexpr Sampling S444{"444", 0, 0, "4:4:4"}, S440{"440", 0, 1, "4:4:0"}, S422{"422", 1, 0, "4:2:2"}, S420{"420", 1, 1, "4:2:0"},
    S411{"411", 2, 0, "4:1:1"}, S410{"410", 2, 2, "4:1:0"};

enum class Bits { Low, High }; // which end of a 16 bit word is used

// Position of a sample in a group that consists of words of `container` bits
int wordBit(int word, int container, int depth, Bits use, bool bigEndian)
{
    return word * container + ((use == Bits::High) == bigEndian ? 0 : container - depth);
}

std::string depthName(int depth) { return std::to_string(depth) + " bit"; }

class Table {
public:
    std::vector<XvFormat> formats;

    XvFormat &add(std::string id, std::string name, std::string group, std::string family, int depth, const Sampling &s,
                  std::vector<std::string> aliases = {})
    {
        XvFormat &f = formats.emplace_back();
        f.id = std::move(id);
        f.name = std::move(name);
        f.group = std::move(group);
        f.family = std::move(family);
        f.depth = depth;
        f.log2ChromaW = s.w;
        f.log2ChromaH = s.h;
        f.aliases = std::move(aliases);
        return f;
    }

    // One plane per component; swapped: V before U
    XvFormat &planar(std::string id, std::string name, std::string group, std::string family, int depth, const Sampling &s, bool chroma,
                     bool alpha, bool bigEndian = false, Bits use = Bits::Low, bool swapped = false,
                     std::vector<std::string> aliases = {})
    {
        XvFormat &f = add(std::move(id), std::move(name), std::move(group), std::move(family), depth, s, std::move(aliases));
        f.bigEndian = bigEndian;
        const int container = depth > 8 ? 16 : 8;
        const auto plane = [&](int component, bool isChroma) {
            f.components[size_t(component)] = {int(f.planes.size()), {wordBit(0, container, depth, use, bigEndian)}};
            f.planes.push_back({.chroma = isChroma, .groupBytes = container / 8});
        };
        plane(0, false);
        if (chroma) {
            plane(swapped ? 2 : 1, true);
            plane(swapped ? 1 : 2, true);
        }
        if (alpha)
            plane(3, false);
        return f;
    }

    // A luma plane and one with pairs of U and V
    XvFormat &semiPlanar(std::string id, std::string name, std::string family, int depth, const Sampling &s, bool bigEndian = false,
                         Bits use = Bits::High, bool swapped = false, std::vector<std::string> aliases = {})
    {
        XvFormat &f = add(std::move(id), std::move(name), s.name, std::move(family), depth, s, std::move(aliases));
        f.bigEndian = bigEndian;
        const int container = depth > 8 ? 16 : 8;
        f.planes = {{.groupBytes = container / 8}, {.chroma = true, .groupBytes = container / 4}};
        f.components[0] = {0, {wordBit(0, container, depth, use, bigEndian)}};
        f.components[1] = {1, {wordBit(swapped, container, depth, use, bigEndian)}};
        f.components[2] = {1, {wordBit(!swapped, container, depth, use, bigEndian)}};
        return f;
    }

    // The same with 4 samples of 10 bit in 5 bytes
    XvFormat &semiPlanarBits(std::string id, std::string name, std::string family, const Sampling &s, std::vector<std::string> aliases = {},
                             bool bigEndian = false)
    {
        XvFormat &f = add(std::move(id), std::move(name), s.name, std::move(family), 10, s, std::move(aliases));
        f.bigEndian = bigEndian;
        f.planes = {{.groupSamples = 4, .groupBytes = 5}, {.chroma = true, .groupSamples = 2, .groupBytes = 5}};
        f.components[0] = {0, {0, 10, 20, 30}};
        f.components[1] = {1, {0, 20}};
        f.components[2] = {1, {10, 30}};
        return f;
    }

    // One plane of words, in the order of `order`: 'Y', 'U', 'V', 'A' or 'X' (unused)
    XvFormat &packed(std::string id, std::string name, std::string family, int depth, const Sampling &s, std::string_view order,
                     int groupSamples = 1, bool bigEndian = false, std::vector<std::string> aliases = {}, Bits use = Bits::High)
    {
        const bool alpha = order.find('A') != order.npos;
        XvFormat &f = add(std::move(id), std::move(name), alpha ? "With alpha" : s.name, std::move(family), depth, s, std::move(aliases));
        f.bigEndian = bigEndian;
        const int container = depth > 8 ? 16 : 8;
        f.planes = {{.groupSamples = groupSamples, .groupBytes = int(order.size()) * container / 8}};
        for (int i = 0; i < int(order.size()); ++i) {
            const size_t c = std::string_view("YUVA").find(order[size_t(i)]);
            if (c == std::string_view::npos) {
                f.ones.emplace_back(i * container, container);
                continue;
            }
            f.components[c].plane = 0;
            f.components[c].bits.push_back(wordBit(i, container, depth, use, bigEndian));
        }
        return f;
    }

    // Samples without gaps between them: `samples` in `bytes`
    static std::vector<int> run(int first, int step, int count)
    {
        std::vector<int> bits;
        for (int i = 0; i < count; ++i)
            bits.push_back(first + i * step);
        return bits;
    }
};

std::vector<XvFormat> build()
{
    Table t;
    const auto le = [](int depth) { return depth > 8 ? "le" : ""; };
    const auto num = [](int depth) { return depth > 8 ? std::to_string(depth) : std::string(); };

    // Planar
    for (const Sampling &s : {S420, S422, S444, S440, S411, S410}) {
        const std::string base = std::string("yuv") + s.digits + "p";
        const std::string name = std::string(s.name) + " planar, ";
        const std::string group = s.name;
        const std::string_view sampling = s.digits;
        const bool common = sampling == "420" || sampling == "422" || sampling == "444";
        const std::vector<int> depths = common ? std::vector{8, 9, 10, 12, 14, 16}
            : sampling == "440" ? std::vector{8, 10, 12}
                                                  : std::vector{8};
        for (const int d : depths) {
            std::vector<std::string> alias;
            const std::string digits = s.digits;
            if (d == 8)
                alias = digits == "420" ? std::vector<std::string>{"i420", "iyuv", "yuv420", "yu12", "yuvj420p", "j420"}
                    : digits == "422"   ? std::vector<std::string>{"i422", "yu16", "yuv422", "yuvj422p", "j422"}
                    : digits == "444"   ? std::vector<std::string>{"i444", "yu24", "yuv444", "yuvj444p", "j444"}
                    : digits == "411"   ? std::vector<std::string>{"i411", "y41b", "yuvj411p"}
                    : digits == "410"   ? std::vector<std::string>{"yuv9"}
                                        : std::vector<std::string>{"i440", "yuvj440p", "j440"};
            else
                alias = {base + std::to_string(d)};
            if (d > 8 && common) // I010, I012, I210, ...
                alias.push_back((digits == "420" ? "i0" : digits == "422" ? "i2" : "i4") + std::to_string(d));
            t.planar(base + num(d) + le(d), name + depthName(d), group, base, d, s, true, false, false, Bits::Low, false, alias);
        }
        for (const int d : depths)
            if (d > 8)
                t.planar(base + num(d) + "be", name + depthName(d) + ", big endian", group, base + "-be", d, s, true, false, true);
        if (s.h != 1 || s.w == 1) { // V before U
            const std::string yvu = std::string("yvu") + s.digits + "p";
            const std::string fourcc = sampling == "420" ? "yv12"
                : sampling == "422"                      ? "yv16"
                : sampling == "444"                      ? "yv24"
                : sampling == "410"                      ? "yvu9"
                                                                           : "yv41";
            t.planar(yvu, name + "8 bit, V before U", group, yvu, 8, s, true, false, false, Bits::Low, true, {fourcc});
            if (common)
                t.planar(yvu + "10le", name + "10 bit, V before U", group, yvu, 10, s, true, false, false, Bits::Low, true);
        }
        if (common)
            for (const int d : {10, 12}) // data in the high bits
                t.planar(base + std::to_string(d) + "msble", name + depthName(d) + " in the high bits", group, base + "-msb", d, s, true,
                         false, false, Bits::High, false, sampling == "444" && d == 10 ? std::vector<std::string>{"q410"} : std::vector<std::string>{});
        if (sampling == "444") {
            for (const int d : {10, 12})
                t.planar(base + std::to_string(d) + "msbbe", name + depthName(d) + " in the high bits, big endian", group, base + "-msb-be", d, s,
                         true, false, true, Bits::High);
            t.planar("yvu444p10msble", name + "10 bit in the high bits, V before U", group, "yvu444p-msb", 10, s, true, false, false, Bits::High,
                     true, {"q401"});
        }
        if (common)
            for (const int d : {10, 12}) { // no unused bits at all
                XvFormat &f = t.add(base + std::to_string(d) + "packed", name + depthName(d) + " without gaps", group, base + "-bits", d, s);
                const int samples = d == 10 ? 4 : 2, bytes = d == 10 ? 5 : 3;
                f.planes = {{.groupSamples = samples, .groupBytes = bytes},
                            {.chroma = true, .groupSamples = samples, .groupBytes = bytes},
                            {.chroma = true, .groupSamples = samples, .groupBytes = bytes}};
                for (int c = 0; c < 3; ++c)
                    f.components[size_t(c)] = {c, Table::run(0, d, samples)};
            }

        // The other formats with this sampling belong to the same group
        if (sampling == "420") {
            t.semiPlanar("nv12", "4:2:0 semi-planar, 8 bit", "nv12", 8, s);
            t.semiPlanar("p010le", "4:2:0 semi-planar, 10 bit in the high bits", "nv12", 10, s, false, Bits::High, false, {"p010"});
            t.semiPlanar("p012le", "4:2:0 semi-planar, 12 bit in the high bits", "nv12", 12, s, false, Bits::High, false, {"p012"});
            t.semiPlanar("p016le", "4:2:0 semi-planar, 16 bit", "nv12", 16, s, false, Bits::High, false, {"p016"});
            t.semiPlanar("p010be", "4:2:0 semi-planar, 10 bit in the high bits, big endian", "nv12-be", 10, s, true);
            t.semiPlanar("p012be", "4:2:0 semi-planar, 12 bit in the high bits, big endian", "nv12-be", 12, s, true);
            t.semiPlanar("p016be", "4:2:0 semi-planar, 16 bit, big endian", "nv12-be", 16, s, true);
            t.semiPlanar("nv21", "4:2:0 semi-planar, 8 bit, V before U", "nv21", 8, s, false, Bits::High, true, {"nv12vu"});
            t.semiPlanar("nv21p10le", "4:2:0 semi-planar, 10 bit in the high bits, V before U", "nv21", 10, s, false, Bits::High, true);
            t.semiPlanar("nv12p10le", "4:2:0 semi-planar, 10 bit in the low bits", "nv12-low", 10, s, false, Bits::Low);
            t.semiPlanar("nv12p12le", "4:2:0 semi-planar, 12 bit in the low bits", "nv12-low", 12, s, false, Bits::Low);
        } else if (sampling == "422") {
            t.semiPlanar("nv16", "4:2:2 semi-planar, 8 bit", "nv16", 8, s);
            t.semiPlanar("p210le", "4:2:2 semi-planar, 10 bit in the high bits", "nv16", 10, s, false, Bits::High, false, {"p210"});
            t.semiPlanar("p212le", "4:2:2 semi-planar, 12 bit in the high bits", "nv16", 12, s, false, Bits::High, false, {"p212"});
            t.semiPlanar("p216le", "4:2:2 semi-planar, 16 bit", "nv16", 16, s, false, Bits::High, false, {"p216"});
            t.semiPlanar("p210be", "4:2:2 semi-planar, 10 bit in the high bits, big endian", "nv16-be", 10, s, true);
            t.semiPlanar("p212be", "4:2:2 semi-planar, 12 bit in the high bits, big endian", "nv16-be", 12, s, true);
            t.semiPlanar("p216be", "4:2:2 semi-planar, 16 bit, big endian", "nv16-be", 16, s, true);
            t.semiPlanar("nv61", "4:2:2 semi-planar, 8 bit, V before U", "nv61", 8, s, false, Bits::High, true);
            t.semiPlanar("nv20le", "4:2:2 semi-planar, 10 bit in the low bits", "nv16-low", 10, s, false, Bits::Low);
            t.semiPlanar("nv20be", "4:2:2 semi-planar, 10 bit in the low bits, big endian", "nv16-low-be", 10, s, true, Bits::Low);
        } else if (sampling == "444") {
            t.semiPlanar("nv24", "4:4:4 semi-planar, 8 bit", "nv24", 8, s);
            t.semiPlanar("p410le", "4:4:4 semi-planar, 10 bit in the high bits", "nv24", 10, s, false, Bits::High, false, {"p410"});
            t.semiPlanar("p412le", "4:4:4 semi-planar, 12 bit in the high bits", "nv24", 12, s, false, Bits::High, false, {"p412"});
            t.semiPlanar("p416le", "4:4:4 semi-planar, 16 bit", "nv24", 16, s, false, Bits::High, false, {"p416"});
            t.semiPlanar("p410be", "4:4:4 semi-planar, 10 bit in the high bits, big endian", "nv24-be", 10, s, true);
            t.semiPlanar("p412be", "4:4:4 semi-planar, 12 bit in the high bits, big endian", "nv24-be", 12, s, true);
            t.semiPlanar("p416be", "4:4:4 semi-planar, 16 bit, big endian", "nv24-be", 16, s, true);
            t.semiPlanar("nv42", "4:4:4 semi-planar, 8 bit, V before U", "nv42", 8, s, false, Bits::High, true);
            t.semiPlanarBits("nv30", "4:4:4 semi-planar, 10 bit without gaps", "nv24-bits", s);
        }

        if (sampling == "420" || sampling == "422") {
            const bool is420 = s.h == 1;
            // Rockchip: 4 samples in 5 bytes; Raspberry Pi: 3 samples in 4 bytes
            t.semiPlanarBits(is420 ? "nv15" : "nv20packed", std::string(s.name) + " semi-planar, 10 bit without gaps",
                             is420 ? "nv12-bits" : "nv16-bits", s, {is420 ? "nv12_10le40" : "nv16_10le40"});
            XvFormat &b = t.add(is420 ? "p030" : "p230", std::string(s.name) + " semi-planar, 10 bit, 3 samples in 32 bits", s.name,
                                is420 ? "nv12-32" : "nv16-32", 10, s, {is420 ? "nv12_10le32" : "nv16_10le32"});
            b.planes = {{.groupSamples = 3, .groupBytes = 4}, {.chroma = true, .groupSamples = 3, .groupBytes = 8}};
            b.components[0] = {0, {0, 10, 20}};
            b.components[1] = {1, {0, 20, 42}};
            b.components[2] = {1, {10, 32, 52}};
        }

        if (sampling == "420") {
            const auto setTiles = [](XvFormat &f, int bytes, int height, int chromaHeight, XvTiling tiling = XvTiling::Rows) {
                for (XvPlaneFormat &p : f.planes)
                    p.tileWidth = bytes, p.tileHeight = p.chroma ? chromaHeight : height, p.tiling = tiling;
            };
            const auto tiled = [&](std::string id, int width, int height, int chromaHeight, std::vector<std::string> aliases,
                                   XvTiling tiling = XvTiling::Rows) {
                setTiles(t.semiPlanar(id, "4:2:0 semi-planar, 8 bit, tiles of " + std::to_string(width) + "x" + std::to_string(height)
                                          + (tiling == XvTiling::ZOrder ? " in Z order" : ""),
                                      id, 8, s, false, Bits::High, false, std::move(aliases)),
                         width, height, chromaHeight, tiling);
            };
            tiled("nv12_4l4", 4, 4, 4, {});
            tiled("nv12_8l128", 8, 128, 128, {});
            tiled("nv12_16l16", 16, 16, 16, {});
            tiled("nv12_32l32", 32, 32, 32, {});
            tiled("nv12_64l32", 64, 32, 32, {});
            tiled("nv12_64z32", 64, 32, 32, {"nv12t", "nv12mt"}, XvTiling::ZOrder);
            tiled("nv12_16l32s", 16, 32, 16, {"mm21"});
            // 10 bit: the width of a tile is in bytes
            setTiles(t.semiPlanarBits("nv15_4l4", "4:2:0 semi-planar, 10 bit without gaps, tiles of 4x4", "nv12_4l4", s, {"nv12_10le40_4l4"}), 5, 4, 4);
            setTiles(t.semiPlanar("p010_4l4", "4:2:0 semi-planar, 10 bit in the high bits, tiles of 4x4", "nv12_4l4-high", 10, s), 8, 4, 4);
            setTiles(t.semiPlanarBits("nv12_10be_8l128", "4:2:0 semi-planar, 10 bit without gaps, big endian, tiles of 8 bytes x 128", "nv12_8l128",
                                      s, {}, true),
                     8, 128, 128);
            for (const bool below : {true, false}) { // 16 pixels: 16 bytes with the high bits, 4 bytes with the low bits
                XvFormat &f = t.add(below ? "mt2110t" : "mt2110r",
                                    std::string("4:2:0 semi-planar, 10 bit, tiles of 16x32 with separate low bits (MediaTek ") + (below ? "T)" : "R)"),
                                    s.name, below ? "nv12_16l32s" : "nv12_16l32s-r", 10, s);
                f.planes = {{.groupSamples = 16, .groupBytes = 20}, {.chroma = true, .groupSamples = 8, .groupBytes = 20}};
                f.components[0] = {.plane = 0, .bits = Table::run(0, 8, 16), .lowCount = 2, .lowBits = Table::run(128, 2, 16)};
                f.components[1] = {.plane = 1, .bits = Table::run(0, 16, 8), .lowCount = 2, .lowBits = Table::run(128, 4, 8)};
                f.components[2] = {.plane = 1, .bits = Table::run(8, 16, 8), .lowCount = 2, .lowBits = Table::run(130, 4, 8)};
                setTiles(f, 20, 32, 16, below ? XvTiling::Mt2110T : XvTiling::Mt2110R);
            }

            XvFormat &m420 = t.semiPlanar("m420", "4:2:0 semi-planar, 8 bit, two rows of Y and one of U and V in turn", "m420", 8, s);
            m420.planes[0].strideAlign = 2;
            m420.planes[0].cycle = m420.planes[1].cycle = 3;
            m420.planes[0].cycleRows = 2;
            m420.planes[1].cycleFirst = 2;
            m420.planes[1].cycleRows = 1;
            m420.planes[1].lumaStride = true;
            const auto imc = [&](int n, bool swapped, bool sideBySide) {
                const std::string id = "imc" + std::to_string(n);
                XvFormat &f = t.planar(id, std::string("4:2:0 planar, 8 bit, ") + (swapped ? "V" : "U")
                                           + (sideBySide ? " and " : " and then ") + (swapped ? "U" : "V")
                                           + (sideBySide ? " side by side" : " with the row length of Y"),
                                       "4:2:0", id, 8, s, true, false, false, Bits::Low, swapped);
                f.planes[0].strideAlign = 2;
                f.planes[1].lumaStride = f.planes[2].lumaStride = true;
                if (sideBySide) {
                    f.planes.pop_back();
                    f.components[1].plane = f.components[2].plane = 1;
                    f.components[swapped ? 1 : 2].secondHalf = true;
                }
            };
            imc(1, true, false);
            imc(2, true, true);
            imc(3, false, false);
            imc(4, false, true);

            // Blocks of 2x2 pixels. RFC 4175, SMPTE ST 2110-20: Y Y of the first row, Y Y of the second, U V
            for (const int d : {8, 10, 12}) {
                const std::string deep = d > 8 ? "p" + std::to_string(d) + "be" : "";
                XvFormat &f = t.add("yyyyuv420" + deep, "4:2:0 packed, " + depthName(d) + (d > 8 ? " without gaps" : "") + ", blocks of 2x2 (ST 2110)",
                                    s.name, "yyyyuv420", d, s, d == 8 ? std::vector<std::string>{"r420"} : std::vector<std::string>{});
                f.bigEndian = true;
                const int blocks = d == 10 ? 2 : 1; // until a byte is full
                f.planes = {{.groupSamples = 2 * blocks, .groupBytes = blocks * 6 * d / 8, .groupRows = 2}};
                for (const size_t c : {0, 1, 2})
                    f.components[c].plane = 0;
                for (const int row : {0, 1})
                    for (int b = 0; b < blocks; ++b)
                        for (const int column : {0, 1})
                            f.components[0].bits.push_back((b * 6 + row * 2 + column) * d);
                for (int b = 0; b < blocks; ++b) {
                    f.components[1].bits.push_back((b * 6 + 4) * d);
                    f.components[2].bits.push_back((b * 6 + 5) * d);
                }
            }
            for (const bool alpha : {false, true}) // Arm: 64 bits for 2x2 pixels, every sample in 10 bits, alpha has one bit
                for (const int d : {8, 10}) {
                    const std::string id = std::string(alpha ? "y0l" : "x0l") + (d == 8 ? "0" : "2");
                    XvFormat &f = t.add(id, std::string("4:2:0 packed") + (alpha ? " with 1 bit of alpha, " : ", ") + depthName(d)
                                                + ", blocks of 2x2 in 64 bits (Arm)",
                                        alpha ? "With alpha" : s.name, alpha ? "y0l" : "x0l", d, s);
                    f.planes = {{.groupSamples = 2, .groupBytes = 8, .groupRows = 2}};
                    const int unused = 10 - d;
                    f.components[0] = {0, {unused, 20 + unused, 32 + unused, 52 + unused}};
                    f.components[1] = {0, {10 + unused}};
                    f.components[2] = {0, {42 + unused}};
                    if (alpha)
                        f.components[3] = {.plane = 0, .bits = {30, 31, 62, 63}, .depth = 1};
                    else
                        f.ones = {{30, 2}, {62, 2}};
                }
        } else if (sampling == "422") {
            const std::string p = "4:2:2 packed, ";
            t.packed("yuyv422", p + "8 bit, Y U Y V", "yuyv422", 8, s, "YUYV", 2, false, {"yuy2", "yuyv", "yunv", "v422"});
            t.packed("y210le", p + "10 bit in the high bits, Y U Y V", "yuyv422", 10, s, "YUYV", 2, false, {"y210"});
            t.packed("y212le", p + "12 bit in the high bits, Y U Y V", "yuyv422", 12, s, "YUYV", 2, false, {"y212"});
            t.packed("y216le", p + "16 bit, Y U Y V", "yuyv422", 16, s, "YUYV", 2, false, {"y216"});
            t.packed("y210be", p + "10 bit in the high bits, Y U Y V, big endian", "yuyv422-be", 10, s, "YUYV", 2, true);
            t.packed("y212be", p + "12 bit in the high bits, Y U Y V, big endian", "yuyv422-be", 12, s, "YUYV", 2, true);
            t.packed("y216be", p + "16 bit, Y U Y V, big endian", "yuyv422-be", 16, s, "YUYV", 2, true);
            t.packed("uyvy422", p + "8 bit, U Y V Y", "uyvy422", 8, s, "UYVY", 2, false, {"uyvy", "2vuy", "hdyc", "uynv", "y422"});
            XvFormat &v210 = t.add("v210", p + "10 bit, 6 pixels in 16 bytes (SDI)", s.name, "uyvy422", 10, s);
            v210.planes = {{.groupSamples = 6, .groupBytes = 16, .strideAlign = 128}};
            // Three samples in every 32 bit word: U0 Y0 V0, Y1 U1 Y2, V1 Y3 U2, Y4 V2 Y5
            v210.components[0] = {0, {10, 32, 52, 74, 96, 116}};
            v210.components[1] = {0, {0, 42, 84}};
            v210.components[2] = {0, {20, 64, 106}};
            t.packed("v216", p + "16 bit, U Y V Y", "uyvy422", 16, s, "UYVY", 2);
            t.packed("yvyu422", p + "8 bit, Y V Y U", "yvyu422", 8, s, "YVYU", 2, false, {"yvyu"});
            t.packed("vyuy422", p + "8 bit, V Y U Y", "vyuy422", 8, s, "VYUY", 2, false, {"vyuy"});
            t.packed("yyuv422", p + "8 bit, Y Y U V", "yyuv422", 8, s, "YYUV", 2, false, {"yyuv"});
            t.packed("cyuv", p + "8 bit, U Y V Y, upside down", "cyuv", 8, s, "UYVY", 2).bottomUp = true;
            for (const int d : {10, 12}) { // RFC 4175, SMPTE ST 2110-20
                XvFormat &f = t.add("uyvy422p" + std::to_string(d) + "be", p + depthName(d) + " without gaps, U Y V Y (ST 2110)", s.name,
                                    "uyvy422-bits", d, s, {"uyvp" + std::to_string(d)});
                f.bigEndian = true;
                f.planes = {{.groupSamples = 2, .groupBytes = d / 2}};
                f.components[0] = {0, {d, 3 * d}};
                f.components[1] = {0, {0}};
                f.components[2] = {0, {2 * d}};
            }
        } else if (sampling == "444") {
            const std::string p = "4:4:4 packed, ";
            t.packed("vyu444", p + "8 bit, V Y U", "vyu444", 8, s, "VYU", 1, false, {"v308"});
            t.packed("uyv444", p + "8 bit, U Y V", "uyv444", 8, s, "UYV", 1, false, {"iyu2"});
            t.packed("yuv444packed", p + "8 bit, Y U V", "yuv444packed", 8, s, "YUV", 1, false, {"yuv24"});
            t.packed("yuv444packed12le", p + "12 bit in the high bits, Y U V", "yuv444packed", 12, s, "YUV", 1, false, {"y312", "yuv48_12"});
            for (const int d : {10, 12}) { // RFC 4175, SMPTE ST 2110-20
                XvFormat &f = t.add("uyv444p" + std::to_string(d) + "be", p + depthName(d) + " without gaps, U Y V (ST 2110)", s.name,
                                    "uyv444-bits", d, s);
                f.bigEndian = true;
                const int samples = d == 10 ? 4 : 2;
                f.planes = {{.groupSamples = samples, .groupBytes = samples * 3 * d / 8}};
                f.components[0] = {0, Table::run(d, 3 * d, samples)};
                f.components[1] = {0, Table::run(0, 3 * d, samples)};
                f.components[2] = {0, Table::run(2 * d, 3 * d, samples)};
            }
            t.packed("vuyx", p + "8 bit, V U Y X", "xyuv", 8, s, "VUYX", 1, false, {"xyuv"});
            t.packed("yuvx", p + "8 bit, Y U V X", "yuvx", 8, s, "YUVX", 1, false, {"yuvx32"});
            XvFormat &y410 = t.add("xv30le", p + "10 bit in 32 bits, U Y V X", s.name, "xyuv", 10, s, {"xv30"});
            y410.planes = {{.groupBytes = 4}};
            y410.components = {{{0, {10}}, {0, {0}}, {0, {20}}, {}}};
            y410.ones = {{30, 2}};
            // The same number of 32 bits with its bytes swapped. Bits are counted from the highest here.
            XvFormat &y410be = t.add("xv30be", p + "10 bit in 32 bits, X V Y U, big endian", s.name, "xyuv-be", 10, s);
            y410be.bigEndian = true;
            y410be.planes = {{.groupBytes = 4}};
            y410be.components = {{{0, {12}}, {0, {22}}, {0, {2}}, {}}};
            y410be.ones = {{0, 2}};
            t.packed("xv36le", p + "12 bit in 64 bits, U Y V X", "xyuv", 12, s, "UYVX", 1, false, {"xv36"});
            t.packed("xv48le", p + "16 bit in 64 bits, U Y V X", "xyuv", 16, s, "UYVX", 1, false, {"xv48"});
            t.packed("xv36be", p + "12 bit in 64 bits, U Y V X, big endian", "xyuv-be", 12, s, "UYVX", 1, true);
            t.packed("xv48be", p + "16 bit in 64 bits, U Y V X, big endian", "xyuv-be", 16, s, "UYVX", 1, true);
            XvFormat &v410 = t.add("v30xle", p + "10 bit in 32 bits, X U Y V", s.name, "v410", 10, s, {"v410", "v30x"});
            v410.planes = {{.groupBytes = 4}};
            v410.components = {{{0, {12}}, {0, {2}}, {0, {22}}, {}}};
            XvFormat &v410be = t.add("v30xbe", p + "10 bit in 32 bits, V Y U X, big endian", s.name, "v410-be", 10, s);
            v410be.bigEndian = true;
            v410be.planes = {{.groupBytes = 4}};
            v410be.components = {{{0, {10}}, {0, {20}}, {0, {0}}, {}}};
        } else if (sampling == "411") {
            t.packed("uyyvyy411", "4:1:1 packed, 8 bit, U Y Y V Y Y", "uyyvyy411", 8, s, "UYYVYY", 4, false, {"iyu1", "y411"});
            t.packed("y41p", "4:1:1 packed, 8 bit, 8 pixels in 12 bytes", "y41p", 8, s, "UYVYUYVYYYYY", 8);
            XvFormat &y211 = t.packed("y211", "4:1:1 packed, 8 bit, Y U Y V, Y only of every second column", "y211", 8, s, "YUYV", 4);
            y211.components[0].columnStep = 2;
        }
    }

    // Only luma
    for (const bool be : {false, true})
        for (const int d : {8, 9, 10, 12, 14, 16})
            if (d > 8 || !be)
                t.planar("gray" + num(d) + (d > 8 ? be ? "be" : "le" : ""), "Monochrome, " + depthName(d) + (be ? ", big endian" : ""),
                         "Monochrome", be ? "gray-be" : "gray", d, S444, false, false, be, Bits::Low, false,
                         d == 8 ? std::vector<std::string>{"y800", "grey", "y8", "400", "yuv400p"}
                                : be ? std::vector<std::string>{}
                                     : std::vector<std::string>{"y" + std::to_string(d), "yuv400p" + std::to_string(d)});

    t.planar("gray12msble", "Monochrome, 12 bit in the high bits", "Monochrome", "gray-msb", 12, S444, false, false, false, Bits::High, false, {"y012"});
    const auto grey = [&](std::string id, const std::string &name, std::string family, int depth, int samples, int bytes, int step,
                          std::vector<std::string> aliases) -> XvFormat & {
        XvFormat &f = t.add(std::move(id), "Monochrome, " + depthName(depth) + name, "Monochrome", std::move(family), depth, S444, std::move(aliases));
        f.planes = {{.groupSamples = samples, .groupBytes = bytes}};
        f.components[0] = {0, Table::run(0, step, samples)};
        return f;
    };
    grey("gray10packedbe", " without gaps, big endian", "gray-bits", 10, 4, 5, 10, {"y10b", "y10bpack"}).bigEndian = true;
    grey("gray10le32", ", 3 pixels in 32 bits", "gray-32", 10, 3, 4, 10, {"gray10_le32"});
    grey("gray10ipu3", ", 25 pixels in 32 bytes (Intel IPU3)", "gray-ipu3", 10, 25, 32, 10, {"ip3y"});
    for (const int d : {10, 12, 14}) { // the high 8 bits of some pixels, then their low bits
        const int samples = d == 12 ? 2 : 4;
        XvComponentFormat &c = grey("gray" + std::to_string(d) + "mipi", " without gaps, low bits at the end (MIPI RAW" + std::to_string(d) + ")",
                                    "gray-mipi", d, samples, samples * d / 8, 8, {"y" + std::to_string(d) + "p"})
                                   .components[0];
        c.lowCount = d - 8;
        c.lowBits = Table::run(samples * 8, d - 8, samples);
    }

    // With alpha
    for (const int d : {8, 16})
        for (const bool be : {false, true})
            if (d > 8 || !be) {
                XvFormat &f = t.packed("ya" + std::to_string(d) + (d > 8 ? be ? "be" : "le" : ""),
                                       "Monochrome with alpha, " + depthName(d) + ", Y A" + (be ? ", big endian" : ""), be ? "ya-be" : "ya", d, S444, "YA",
                                       1, be, d == 8 ? std::vector<std::string>{"gray8a", "y400a"} : std::vector<std::string>{});
                f.group = "With alpha";
            }
    for (const Sampling &s : {S420, S422, S444}) {
        const std::string base = std::string("yuva") + s.digits + "p";
        const std::string name = std::string(s.name) + " planar with alpha, ";
        for (const bool be : {false, true})
            for (const int d : {8, 9, 10, 12, 16})
                if ((d > 8 || !be) && !(d == 12 && s.h == 1))
                    t.planar(base + num(d) + (d > 8 ? be ? "be" : "le" : ""), name + depthName(d) + (be ? ", big endian" : ""), "With alpha",
                             base + (be ? "-be" : ""), d, s, true, true, be);
    }
    XvFormat &av12 = t.semiPlanar("av12", "4:2:0 semi-planar with a plane of alpha, 8 bit", "av12", 8, S420);
    av12.group = "With alpha";
    av12.planes.push_back({});
    av12.components[3] = {2, {0}};
    const std::string p = "4:4:4 packed with alpha, ";
    t.packed("vuya", p + "8 bit, V U Y A", "vuya", 8, S444, "VUYA", 1, false, {"ayuv_ms"});
    t.packed("ayuv", p + "8 bit, A Y U V", "ayuv", 8, S444, "AYUV");
    t.packed("ayuv64le", p + "16 bit, A Y U V", "ayuv", 16, S444, "AYUV", 1, false, {"ayuv64"});
    t.packed("ayuv64be", p + "16 bit, A Y U V, big endian", "ayuv-be", 16, S444, "AYUV", 1, true);
    t.packed("uyva", p + "8 bit, U Y V A", "uyva", 8, S444, "UYVA", 1, false, {"v408"});
    t.packed("yuva444packed", p + "8 bit, Y U V A", "yuva444packed", 8, S444, "YUVA", 1, false, {"yuva32"});
    XvFormat &y410 = t.add("y410le", p + "10 bit with 2 bits of alpha in 32 bits, U Y V A", "With alpha", "uyva-y410", 10, S444, {"y410"});
    y410.planes = {{.groupBytes = 4}};
    y410.components = {{{0, {10}}, {0, {0}}, {0, {20}}, {.plane = 0, .bits = {30}, .depth = 2}}};
    t.packed("y412le", p + "12 bit in the high bits, U Y V A", "uyva", 12, S444, "UYVA", 1, false, {"y412"});
    t.packed("y412be", p + "12 bit in the high bits, U Y V A, big endian", "uyva-be", 12, S444, "UYVA", 1, true);
    t.packed("y416le", p + "16 bit, U Y V A", "uyva", 16, S444, "UYVA", 1, false, {"y416"});
    return std::move(t.formats);
}

std::string lower(std::string_view s)
{
    std::string out(s);
    std::ranges::transform(out, out.begin(), [](unsigned char c) { return char(std::tolower(c)); });
    return out;
}

size_t roundUp(size_t value, size_t to) { return to > 1 ? (value + to - 1) / to * to : value; }

} // namespace

std::string XvFormat::sampling() const
{
    if (!hasChroma())
        return "4:0:0";
    for (const Sampling &s : {S444, S440, S422, S420, S411, S410})
        if (s.w == log2ChromaW && s.h == log2ChromaH)
            return s.name;
    return "?";
}

double XvFormat::bitsPerPixel() const
{
    double bytes = 0;
    for (const XvPlaneFormat &p : planes) {
        const XvPlaneFormat &rows = p.lumaStride ? planes[0] : p; // whose rows these are as long as
        double perPixel = double(rows.groupBytes) / (rows.groupSamples * p.groupRows);
        if (p.chroma)
            perPixel /= p.lumaStride ? 1 << log2ChromaH : 1 << (log2ChromaW + log2ChromaH);
        bytes += perPixel;
    }
    return bytes * 8;
}

std::span<const XvFormat> xvFormats()
{
    static const std::vector<XvFormat> formats = build();
    return formats;
}

const XvFormat *xvFindFormat(std::string_view name)
{
    static const auto index = [] {
        std::unordered_map<std::string, const XvFormat *> map;
        for (const XvFormat &f : xvFormats())
            map.emplace(f.id, &f);
        for (const XvFormat &f : xvFormats())
            for (const std::string &a : f.aliases)
                map.emplace(a, &f); // an id wins over an alias
        return map;
    }();
    const auto it = index.find(lower(name));
    return it == index.end() ? nullptr : it->second;
}

bool xvMeansFullRange(std::string_view name)
{
    const std::string s = lower(name);
    return s.starts_with("yuvj") || (s.size() == 4 && s.starts_with("j4"));
}

const XvFormat *xvPlanarFormat(int log2ChromaW, int log2ChromaH, bool chroma, bool alpha, int depth)
{
    std::string id = "gray";
    if (!chroma && alpha)
        return depth == 8 ? xvFindFormat("ya8") : depth == 16 ? xvFindFormat("ya16le") : nullptr;
    if (chroma) {
        id.clear();
        for (const Sampling &s : {S444, S440, S422, S420, S411, S410})
            if (s.w == log2ChromaW && s.h == log2ChromaH)
                id = std::string(alpha ? "yuva" : "yuv") + s.digits + "p";
    }
    if (id.empty())
        return nullptr;
    return xvFindFormat(depth > 8 ? id + std::to_string(depth) + "le" : id);
}

const XvFormat *xvFormatWithDepth(const XvFormat &format, int depth)
{
    if (format.depth == depth)
        return &format;
    std::string family = format.family;
    // 8 bit has no byte order. Formats with another arrangement of the bits have the usual one with 8 bit.
    const auto find = [&](const std::string &name) -> const XvFormat * {
        for (const XvFormat &f : xvFormats())
            if (f.family == name && f.depth == depth)
                return &f;
        return nullptr;
    };
    if (const XvFormat *f = find(family))
        return f;
    if (const size_t dash = family.find('-'); dash != std::string::npos)
        if (const XvFormat *f = find(family.substr(0, dash)))
            return f;
    const auto planar = [&](bool alpha) { return xvPlanarFormat(format.log2ChromaW, format.log2ChromaH, format.hasChroma(), alpha, depth); };
    const XvFormat *f = planar(format.hasAlpha());
    return f || format.hasChroma() ? f : planar(false); // luma with alpha only exists with 8 and 16 bit
}

XvFrameLayout xvFrameLayout(const XvFormat &f, int width, int height, const XvRowOptions &o)
{
    XvFrameLayout layout;
    if (width <= 0 || height <= 0 || o.align < 1 || o.stride < 0 || o.sliceHeight < 0 || (o.sliceHeight && o.sliceHeight < height))
        return layout;
    const int slice = o.sliceHeight ? o.sliceHeight : height;
    size_t offset = 0;
    for (const XvPlaneFormat &p : f.planes) {
        const int columns = p.chroma ? -(-width >> f.log2ChromaW) : width;
        const size_t used = size_t((columns + p.groupSamples - 1) / p.groupSamples) * size_t(p.groupBytes);
        size_t stride = used;
        if (p.lumaStride && !layout.planes.empty()) {
            stride = layout.planes[0].stride;
        } else {
            if (o.stride) { // the other planes have the same number of pixels per row
                const XvPlaneFormat &y = f.planes[0];
                stride = size_t(o.stride) * size_t(p.groupBytes) * size_t(y.groupSamples)
                    / (size_t(p.groupSamples) * size_t(y.groupBytes) << (p.chroma ? f.log2ChromaW : 0));
            }
            stride = roundUp(roundUp(stride, size_t(p.strideAlign)), size_t(o.align));
            stride = roundUp(stride, size_t(std::max(p.tileWidth, 1)) * (p.tiling == XvTiling::ZOrder ? 2 : 1));
        }
        if (stride < used)
            return {};
        int rows = p.chroma ? -(-slice >> f.log2ChromaH) : (slice + p.groupRows - 1) / p.groupRows;
        rows = int(roundUp(size_t(rows), size_t(std::max(p.tileHeight, 1))));
        if (p.cycle) { // all planes together
            layout.planes.push_back({size_t(p.cycleFirst) * stride, stride, rows});
            offset = std::max(offset, size_t((rows + p.cycleRows - 1) / p.cycleRows) * size_t(p.cycle) * stride);
            continue;
        }
        layout.planes.push_back({offset, stride, rows});
        offset += stride * size_t(rows);
    }
    layout.size = offset;
    return layout;
}

} // namespace xv
