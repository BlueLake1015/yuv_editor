#pragma once

#include "XvPixelExport.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace xv {

// How the bytes of a plane with tiles are ordered
enum class XvTiling {
    Rows,    // tiles from left to right, in a tile row by row
    ZOrder,  // 2x2 tiles as a Z, then as a mirrored Z; the last row of tiles from left to right if it has no partner
    Mt2110R, // MediaTek: 4 rows of the low 2 bits, then 4 rows of the high 8 bits, ...
    Mt2110T, // the same, but a byte has the low bits of 4 samples below each other
};

// How a plane is stored: groups of `groupBytes` bytes that hold `groupSamples` columns.
struct XvPlaneFormat {
    bool chroma = false; // has the size of the chroma planes, not that of the picture
    int groupSamples = 1;
    int groupBytes = 1;
    int strideAlign = 1;
    int tileWidth = 0; // in bytes; 0 = not tiled
    int tileHeight = 0;
    XvTiling tiling = XvTiling::Rows;
    bool lumaStride = false; // rows are as long as those of the first plane (IMC1 to IMC4)
    int groupRows = 1;       // rows of luma that a group holds (2: blocks of 2x2 pixels)
    // If the planes take turns (M420): of every `cycle` rows of the frame, this plane has `cycleRows` from `cycleFirst` on
    int cycle = 0;
    int cycleFirst = 0;
    int cycleRows = 0;
};

// Where the samples of a component are. Sample i is in group i / bits.size() of its row, at
// bit bits[i % bits.size()]. That describes planar, interleaved, packed and bit-packed
// formats in the same way. For groups with two rows, `bits` has the first row and then the second.
struct XvComponentFormat {
    int plane = -1; // -1: the format has no such component
    std::vector<int> bits;
    bool secondHalf = false;  // starts in the middle of the row (IMC2, IMC4)
    int depth = 0;            // if it has fewer bits than the format (alpha of Y410), otherwise 0
    int lowCount = 0;         // so many of the lowest bits are not with the others (MIPI), but at `lowBits`
    std::vector<int> lowBits{};
    int columnStep = 1;       // 2: only every second column is stored (Y211)
};

// One way to store a YUV picture in a file.
struct XvFormat {
    std::string id;     // "yuv420p10le"; the same as in FFmpeg if FFmpeg has the format
    std::string name;   // "4:2:0 planar, 10 bit"
    std::string group;  // heading in a list of formats
    std::string family; // formats that only differ in the bit depth
    std::vector<std::string> aliases; // FourCCs and other names, lower case

    int depth = 8;
    int log2ChromaW = 0;
    int log2ChromaH = 0;
    bool bigEndian = false; // bits are counted from the highest bit of the first byte
    std::vector<XvPlaneFormat> planes;
    std::array<XvComponentFormat, 4> components; // Y, U, V, A
    std::vector<std::pair<int, int>> ones;       // unused bits (first, count) of a group that are set to 1
    bool bottomUp = false;                       // the last row comes first

    bool hasChroma() const { return components[1].plane >= 0; }
    bool hasAlpha() const { return components[3].plane >= 0; }
    // "4:2:0"
    XVPIXEL_API std::string sampling() const;
    // Average over a large picture
    XVPIXEL_API double bitsPerPixel() const;
};

// Every known format, in the order for a list
XVPIXEL_API std::span<const XvFormat> xvFormats();
// By id or alias, in any case; nullptr if there is none
XVPIXEL_API const XvFormat *xvFindFormat(std::string_view name);
// Names that also say that the values use the full range: yuvj420p of FFmpeg, J420 of VLC
XVPIXEL_API bool xvMeansFullRange(std::string_view name);
// The planar little endian format, for example 4:2:2 with 10 bit; nullptr if there is none.
// Luma with alpha only exists with both in one plane.
XVPIXEL_API const XvFormat *xvPlanarFormat(int log2ChromaW, int log2ChromaH, bool chroma, bool alpha, int depth);
// The format with another bit depth: nv12 -> p010le, yuyv422 -> y210le. A planar format
// is returned if the family has none with this depth.
XVPIXEL_API const XvFormat *xvFormatWithDepth(const XvFormat &format, int depth);

// Deviations of a file from tightly packed rows, as in dumps of video hardware
struct XvRowOptions {
    int align = 1;       // rows of every plane are padded to a multiple of this many bytes
    int stride = 0;      // bytes per row of the first plane, 0 = automatic
    int sliceHeight = 0; // rows of the first plane, 0 = the height of the picture
    bool operator==(const XvRowOptions &) const = default;
};

struct XvFrameLayout {
    struct Plane {
        size_t offset = 0;
        size_t stride = 0;
        int rows = 0;
    };
    std::vector<Plane> planes;
    size_t size = 0; // bytes per frame, 0 = the options do not fit to the format
};

XVPIXEL_API XvFrameLayout xvFrameLayout(const XvFormat &format, int width, int height, const XvRowOptions &options = {});

class XvPicture;

// Reads a picture from a frame in memory, which has layout.size bytes
XVPIXEL_API XvPicture xvUnpack(const XvFormat &format, const XvFrameLayout &layout, int width, int height, const uint8_t *data);
// The picture must have the depth and the chroma sampling of the format. A missing alpha
// or chroma component is written as opaque or neutral.
XVPIXEL_API void xvPack(const XvPicture &picture, const XvFormat &format, const XvFrameLayout &layout, uint8_t *data);

} // namespace xv
