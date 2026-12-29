// Conversion between the bytes of a file and 16 bit samples, for every XvFormat

#include "XvPixel/XvFormat.h"
#include "XvPixel/XvParallel.h"
#include "XvPixel/XvPicture.h"

#include <algorithm>
#include <cstring>

namespace xv {

namespace {

constexpr int RowsPerPart = 16;

// A run of samples with a constant distance: bytes from one to the next, and where the bits are
struct Access {
    int step;  // bytes
    int bytes; // 1 to 3 that contain the sample
    int shift; // to the lowest bit, after the bytes are combined
    bool bigEndian;
    unsigned mask;
};

Access accessTo(const XvFormat &f, int groupBytes, int bit)
{
    const int inByte = bit & 7;
    const int bytes = (inByte + f.depth + 7) / 8;
    return {groupBytes, bytes, f.bigEndian ? bytes * 8 - inByte - f.depth : inByte, f.bigEndian, (1u << f.depth) - 1};
}

template <int Bytes, bool BigEndian>
void read(const uint8_t *p, const Access &a, uint16_t *out, int outStep, int count)
{
    for (int i = 0; i < count; ++i, p += a.step, out += outStep) {
        unsigned v = p[0];
        if constexpr (Bytes == 2)
            v = BigEndian ? v << 8 | p[1] : v | unsigned(p[1]) << 8;
        if constexpr (Bytes == 3)
            v = BigEndian ? v << 16 | unsigned(p[1]) << 8 | p[2] : v | unsigned(p[1]) << 8 | unsigned(p[2]) << 16;
        *out = uint16_t(v >> a.shift & a.mask);
    }
}

template <int Bytes, bool BigEndian>
void write(uint8_t *p, const Access &a, const uint16_t *in, int inStep, int count)
{
    for (int i = 0; i < count; ++i, p += a.step, in += inStep) {
        const unsigned v = std::min<unsigned>(*in, a.mask) << a.shift;
        for (int b = 0; b < Bytes; ++b)
            p[b] |= uint8_t(v >> 8 * (BigEndian ? Bytes - 1 - b : b));
    }
}

void readSamples(const uint8_t *p, const Access &a, uint16_t *out, int outStep, int count)
{
    if (outStep == 1 && a.step == 1 && a.bytes == 1 && a.shift == 0 && a.mask == 255) { // 8 bit planes
        for (int i = 0; i < count; ++i)
            out[i] = p[i];
        return;
    }
    if (outStep == 1 && a.step == 2 && a.bytes == 2 && !a.bigEndian) { // 16 bit words
        std::memcpy(out, p, size_t(count) * 2);
        for (int i = 0; i < count; ++i)
            out[i] = uint16_t(out[i] >> a.shift & a.mask);
        return;
    }
    switch (a.bytes * 2 + a.bigEndian) {
    case 2: return read<1, false>(p, a, out, outStep, count);
    case 3: return read<1, true>(p, a, out, outStep, count);
    case 4: return read<2, false>(p, a, out, outStep, count);
    case 5: return read<2, true>(p, a, out, outStep, count);
    case 6: return read<3, false>(p, a, out, outStep, count);
    default: return read<3, true>(p, a, out, outStep, count);
    }
}

// The bytes have to be 0 before
void writeSamples(uint8_t *p, const Access &a, const uint16_t *in, int inStep, int count)
{
    if (inStep == 1 && a.step == 1 && a.bytes == 1 && a.shift == 0 && a.mask == 255) {
        for (int i = 0; i < count; ++i)
            p[i] = uint8_t(std::min<uint16_t>(in[i], 255));
        return;
    }
    switch (a.bytes * 2 + a.bigEndian) {
    case 2: return write<1, false>(p, a, in, inStep, count);
    case 3: return write<1, true>(p, a, in, inStep, count);
    case 4: return write<2, false>(p, a, in, inStep, count);
    case 5: return write<2, true>(p, a, in, inStep, count);
    case 6: return write<3, false>(p, a, in, inStep, count);
    default: return write<3, true>(p, a, in, inStep, count);
    }
}

int columnsOf(const XvFormat &f, const XvPlaneFormat &p, int width) { return p.chroma ? -(-width >> f.log2ChromaW) : width; }

// Number of samples i < columns with i % n == k
int countOf(int columns, int n, int k) { return (columns - k + n - 1) / n; }

// Copies one row between a plane that consists of tiles and a buffer
template <bool ToTiles, class Tiled, class Linear>
void copyTiledRow(const XvPlaneFormat &p, size_t stride, Tiled *plane, int y, Linear *row, size_t bytes)
{
    const size_t tileBytes = size_t(p.tileWidth) * size_t(p.tileHeight);
    Tiled *tile = plane + size_t(y / p.tileHeight) * stride * size_t(p.tileHeight) + size_t(y % p.tileHeight) * size_t(p.tileWidth);
    for (size_t x = 0; x < bytes; x += size_t(p.tileWidth), tile += tileBytes) {
        const size_t n = std::min(size_t(p.tileWidth), bytes - x);
        if constexpr (ToTiles)
            std::memcpy(tile, row + x, n);
        else
            std::memcpy(row + x, tile, n);
    }
}

} // namespace

XvPicture xvUnpack(const XvFormat &f, const XvFrameLayout &layout, int width, int height, const uint8_t *data)
{
    XvPicture picture(width, height, f.depth, f.log2ChromaW, f.log2ChromaH, f.hasChroma(), f.hasAlpha());
    for (int plane = 0; plane < int(f.planes.size()); ++plane) {
        const XvPlaneFormat &p = f.planes[size_t(plane)];
        const XvFrameLayout::Plane &l = layout.planes[size_t(plane)];
        const int planeRows = p.chroma ? -(-height >> f.log2ChromaH) : height;
        const int planeColumns = columnsOf(f, p, width);
        const size_t rowBytes = size_t((planeColumns + p.groupSamples - 1) / p.groupSamples) * size_t(p.groupBytes);
        xvParallelFor(planeRows, RowsPerPart, [&](int begin, int end) {
            std::vector<uint8_t> linear(p.tileWidth ? rowBytes : 0);
            for (int y = begin; y < end; ++y) {
                const uint8_t *row = data + l.offset + size_t(y) * l.stride;
                if (p.tileWidth) {
                    copyTiledRow<false>(p, l.stride, data + l.offset, y, linear.data(), rowBytes);
                    row = linear.data();
                }
                for (int c = 0; c < 4; ++c) {
                    const XvComponentFormat &component = f.components[size_t(c)];
                    if (component.plane != plane)
                        continue;
                    const uint8_t *from = row + (component.secondHalf ? l.stride / 2 : 0);
                    const int n = int(component.bits.size());
                    for (int k = 0; k < n; ++k) {
                        const int bit = component.bits[size_t(k)];
                        readSamples(from + bit / 8, accessTo(f, p.groupBytes, bit), picture.row(c, y) + k, n,
                                    countOf(picture.planeWidth(c), n, k));
                    }
                }
            }
        });
    }
    return picture;
}

void xvPack(const XvPicture &picture, const XvFormat &f, const XvFrameLayout &layout, uint8_t *data)
{
    for (int plane = 0; plane < int(f.planes.size()); ++plane) {
        const XvPlaneFormat &p = f.planes[size_t(plane)];
        const XvFrameLayout::Plane &l = layout.planes[size_t(plane)];
        const int planeRows = p.chroma ? -(-picture.height() >> f.log2ChromaH) : picture.height();
        const int planeColumns = columnsOf(f, p, picture.width());
        const int groups = (planeColumns + p.groupSamples - 1) / p.groupSamples;
        const size_t rowBytes = size_t(groups) * size_t(p.groupBytes);
        if (l.rows > planeRows || p.tileWidth)
            std::memset(data + l.offset, 0, l.stride * size_t(l.rows));
        xvParallelFor(planeRows, RowsPerPart, [&](int begin, int end) {
            std::vector<uint8_t> linear(p.tileWidth ? rowBytes : 0);
            std::vector<uint16_t> missing; // a component that the picture does not have
            for (int y = begin; y < end; ++y) {
                uint8_t *row = p.tileWidth ? linear.data() : data + l.offset + size_t(y) * l.stride;
                std::memset(row, 0, p.tileWidth ? rowBytes : l.stride);
                for (int c = 0; c < 4; ++c) {
                    const XvComponentFormat &component = f.components[size_t(c)];
                    if (component.plane != plane)
                        continue;
                    const int columns = c == 1 || c == 2 ? -(-picture.width() >> f.log2ChromaW) : picture.width();
                    const uint16_t *from = nullptr;
                    if (picture.hasPlane(c)) {
                        from = picture.row(c, y);
                    } else {
                        missing.assign(size_t(columns), uint16_t(c == 3 ? (1 << f.depth) - 1 : 1 << (f.depth - 1)));
                        from = missing.data();
                    }
                    uint8_t *to = row + (component.secondHalf ? l.stride / 2 : 0);
                    const int n = int(component.bits.size());
                    for (int k = 0; k < n; ++k) {
                        const int bit = component.bits[size_t(k)];
                        writeSamples(to + bit / 8, accessTo(f, p.groupBytes, bit), from + k, n, countOf(columns, n, k));
                    }
                }
                for (const auto &[first, count] : f.ones)
                    for (int g = 0; g < groups; ++g)
                        for (int bit = first; bit < first + count; ++bit)
                            row[g * p.groupBytes + bit / 8] |= uint8_t(1 << (f.bigEndian ? 7 - bit % 8 : bit % 8));
                if (p.tileWidth)
                    copyTiledRow<true>(p, l.stride, data + l.offset, y, row, rowBytes);
            }
        });
    }
}

} // namespace xv
