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

// How a plane is stored: groups of `groupBytes` bytes that hold `groupSamples` columns.
struct XvPlaneFormat {
    bool chroma = false; // has the size of the chroma planes, not that of the picture
    int groupSamples = 1;
    int groupBytes = 1;
    int strideAlign = 1;
    int tileWidth = 0; // in bytes; 0 = not tiled
    int tileHeight = 0;
    bool lumaStride = false; // rows are as long as those of the first plane (IMC1 to IMC4)
};

// Where the samples of a component are. Sample i is in group i / bits.size() of its row, at
// bit bits[i % bits.size()]. That describes planar, interleaved, packed and bit-packed
// formats in the same way.
struct XvComponentFormat {
    int plane = -1; // -1: the format has no such component
    std::vector<int> bits;
    bool secondHalf = false; // starts in the middle of the row (IMC2, IMC4)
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
// The planar little endian format, for example 4:2:2 with 10 bit; nullptr if there is none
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
