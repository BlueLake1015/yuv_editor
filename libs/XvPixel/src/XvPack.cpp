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

Access accessTo(const XvFormat &f, int groupBytes, int bit, int depth)
{
    const int inByte = bit & 7;
    const int bytes = (inByte + depth + 7) / 8;
    return {groupBytes, bytes, f.bigEndian ? bytes * 8 - inByte - depth : inByte, f.bigEndian, (1u << depth) - 1};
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

// Reads row `part` of a component, whose groups are at `row`
void readComponent(const XvFormat &f, const XvComponentFormat &c, int groupBytes, const uint8_t *row, int part, int parts, uint16_t *out, int columns)
{
    const int n = int(c.bits.size()) / parts, step = c.columnStep, stored = (columns + step - 1) / step;
    const int depth = c.depth ? c.depth : f.depth;
    for (int k = 0; k < n; ++k) {
        const int bit = c.bits[size_t(part * n + k)];
        readSamples(row + bit / 8, accessTo(f, groupBytes, bit, depth - c.lowCount), out + k * step, n * step, countOf(stored, n, k));
    }
    if (c.lowCount) {
        std::vector<uint16_t> low(static_cast<size_t>(stored));
        for (int k = 0; k < n; ++k) {
            const int bit = c.lowBits[size_t(k)];
            readSamples(row + bit / 8, accessTo(f, groupBytes, bit, c.lowCount), low.data() + k, n, countOf(stored, n, k));
        }
        for (int x = 0; x < stored; ++x)
            out[x * step] = uint16_t(out[x * step] << c.lowCount | low[size_t(x)]);
    }
    if (depth != f.depth) {
        const int most = (1 << depth) - 1, all = (1 << f.depth) - 1;
        for (int x = 0; x < columns; x += step)
            out[x] = uint16_t((out[x] * all + most / 2) / most);
    }
    if (step == 2) // the columns between
        for (int x = 1; x < columns; x += 2)
            out[x] = x + 1 < columns ? uint16_t((out[x - 1] + out[x + 1] + 1) / 2) : out[x - 1];
}

void writeComponent(const XvFormat &f, const XvComponentFormat &c, int groupBytes, uint8_t *row, int part, int parts, const uint16_t *in, int columns)
{
    const int n = int(c.bits.size()) / parts, step = c.columnStep, stored = (columns + step - 1) / step;
    const int depth = c.depth ? c.depth : f.depth;
    const auto write = [&](const std::vector<int> &bits, int first, int count, const uint16_t *from, int fromStep) {
        for (int k = 0; k < n; ++k) {
            const int bit = bits[size_t(first + k)];
            writeSamples(row + bit / 8, accessTo(f, groupBytes, bit, count), from + k * fromStep, n * fromStep, countOf(stored, n, k));
        }
    };
    if (depth == f.depth && !c.lowCount)
        return write(c.bits, part * n, depth, in, step);
    const unsigned most = (1u << depth) - 1, all = (1u << f.depth) - 1;
    std::vector<uint16_t> high(static_cast<size_t>(stored)), low(high.size());
    for (size_t x = 0; x < high.size(); ++x) {
        const unsigned v = (std::min<unsigned>(in[x * size_t(step)], all) * most + all / 2) / all;
        high[x] = uint16_t(v >> c.lowCount);
        low[x] = uint16_t(v & ((1u << c.lowCount) - 1));
    }
    write(c.bits, part * n, depth - c.lowCount, high.data(), 1);
    if (c.lowCount)
        write(c.lowBits, 0, c.lowCount, low.data(), 1);
}

// Where the tile in column x and row y of the tiles comes in the plane
size_t tileIndex(XvTiling tiling, size_t x, size_t y, size_t across, size_t down)
{
    if (tiling != XvTiling::ZOrder || (y == down - 1 && !(y & 1)))
        return y * across + x;
    // Two rows of tiles:  0 1  6 7  8 9 ...
    //                     2 3  4 5  10 11 ...
    const size_t pair = (y & ~size_t(1)) * across + x / 2 * 4, inPair = x & 1;
    const bool mirrored = x / 2 & 1, lower = y & 1;
    return pair + (lower != mirrored ? 2 : 0) + inPair;
}

// Copies one row between a plane that consists of tiles and a buffer
template <bool ToTiles, class Tiled, class Linear>
void copyTiledRow(const XvPlaneFormat &p, const XvFrameLayout::Plane &layout, Tiled *plane, int y, Linear *row, size_t bytes)
{
    const auto copy = [](Tiled *tile, Linear *line, size_t n) {
        if constexpr (ToTiles)
            std::memcpy(tile, line, n);
        else
            std::memcpy(line, tile, n);
    };
    const size_t width = size_t(p.tileWidth), height = size_t(p.tileHeight), inTile = size_t(y) % height;
    const size_t across = layout.stride / width, down = size_t(layout.rows) / height;
    for (size_t i = 0; i * width < bytes; ++i) {
        Tiled *tile = plane + tileIndex(p.tiling, i, size_t(y) / height, across, down) * width * height;
        Linear *line = row + i * width;
        if (p.tiling != XvTiling::Mt2110R && p.tiling != XvTiling::Mt2110T) {
            copy(tile + inTile * width, line, std::min(width, bytes - i * width));
            continue;
        }
        // 80 bytes for 4 rows. The buffer has 16 bytes with the high bits and 4 with the low bits.
        tile += inTile / 4 * 80;
        const size_t r = inTile % 4;
        copy(tile + 16 + r * 16, line, 16);
        if (p.tiling == XvTiling::Mt2110R) {
            copy(tile + r * 4, line + 16, 4);
            continue;
        }
        if constexpr (!ToTiles)
            std::memset(line + 16, 0, 4);
        for (size_t x = 0; x < 16; ++x) {
            if constexpr (ToTiles)
                tile[x] |= uint8_t((line[16 + x / 4] >> x % 4 * 2 & 3) << r * 2);
            else
                line[16 + x / 4] |= uint8_t((tile[x] >> r * 2 & 3) << x % 4 * 2);
        }
    }
}

// The rows of a plane as they are stored; a row of the file can have more than one row of the picture
int storedRows(const XvFormat &f, const XvPlaneFormat &p, int height) { return p.chroma ? -(-height >> f.log2ChromaH) : (height + p.groupRows - 1) / p.groupRows; }

size_t rowOffset(const XvFormat &f, const XvPlaneFormat &p, const XvFrameLayout::Plane &layout, int rows, int row)
{
    int at = f.bottomUp ? rows - 1 - row : row;
    if (p.cycle)
        at = at / p.cycleRows * p.cycle + at % p.cycleRows;
    return layout.offset + size_t(at) * layout.stride;
}

int partsOf(const XvPlaneFormat &p, int component) { return component == 1 || component == 2 ? 1 : p.groupRows; }

// Rows that have bytes in common must be written by the same thread
int rowsTogether(const XvPlaneFormat &p) { return p.tiling == XvTiling::Mt2110T ? 4 : 1; }

} // namespace

XvPicture xvUnpack(const XvFormat &f, const XvFrameLayout &layout, int width, int height, const uint8_t *data)
{
    XvPicture picture(width, height, f.depth, f.log2ChromaW, f.log2ChromaH, f.hasChroma(), f.hasAlpha());
    for (int plane = 0; plane < int(f.planes.size()); ++plane) {
        const XvPlaneFormat &p = f.planes[size_t(plane)];
        const XvFrameLayout::Plane &l = layout.planes[size_t(plane)];
        const int planeRows = storedRows(f, p, height);
        const int planeColumns = columnsOf(f, p, width);
        const size_t rowBytes = size_t((planeColumns + p.groupSamples - 1) / p.groupSamples) * size_t(p.groupBytes);
        xvParallelFor(planeRows, RowsPerPart, [&](int begin, int end) {
            std::vector<uint8_t> linear(p.tileWidth ? rowBytes : 0);
            for (int y = begin; y < end; ++y) {
                const uint8_t *row = p.tileWidth ? linear.data() : data + rowOffset(f, p, l, planeRows, y);
                if (p.tileWidth)
                    copyTiledRow<false>(p, l, data + l.offset, y, linear.data(), rowBytes);
                for (int c = 0; c < 4; ++c) {
                    const XvComponentFormat &component = f.components[size_t(c)];
                    if (component.plane != plane)
                        continue;
                    const uint8_t *from = row + (component.secondHalf ? l.stride / 2 : 0);
                    const int parts = partsOf(p, c);
                    for (int part = 0; part < parts && y * parts + part < picture.planeHeight(c); ++part)
                        readComponent(f, component, p.groupBytes, from, part, parts, picture.row(c, y * parts + part), picture.planeWidth(c));
                }
            }
        });
    }
    return picture;
}

void xvPack(const XvPicture &picture, const XvFormat &f, const XvFrameLayout &layout, uint8_t *data)
{
    bool gaps = false; // bytes that belong to no row of the picture
    for (size_t i = 0; i < f.planes.size(); ++i)
        gaps |= f.planes[i].tileWidth || layout.planes[i].rows > storedRows(f, f.planes[i], picture.height()) || f.planes[i].cycle;
    if (gaps)
        std::memset(data, 0, layout.size);
    for (int plane = 0; plane < int(f.planes.size()); ++plane) {
        const XvPlaneFormat &p = f.planes[size_t(plane)];
        const XvFrameLayout::Plane &l = layout.planes[size_t(plane)];
        const int planeRows = storedRows(f, p, picture.height());
        const int planeColumns = columnsOf(f, p, picture.width());
        const int groups = (planeColumns + p.groupSamples - 1) / p.groupSamples;
        const size_t rowBytes = size_t(groups) * size_t(p.groupBytes);
        const int together = rowsTogether(p);
        xvParallelFor((planeRows + together - 1) / together, RowsPerPart / together, [&](int begin, int end) {
            std::vector<uint8_t> linear(p.tileWidth ? rowBytes : 0);
            std::vector<uint16_t> missing; // a component that the picture does not have
            for (int y = begin * together; y < std::min(end * together, planeRows); ++y) {
                uint8_t *row = p.tileWidth ? linear.data() : data + rowOffset(f, p, l, planeRows, y);
                std::memset(row, 0, p.tileWidth ? rowBytes : l.stride);
                for (int c = 0; c < 4; ++c) {
                    const XvComponentFormat &component = f.components[size_t(c)];
                    if (component.plane != plane)
                        continue;
                    const int columns = c == 1 || c == 2 ? -(-picture.width() >> f.log2ChromaW) : picture.width();
                    if (!picture.hasPlane(c))
                        missing.assign(size_t(columns), uint16_t(c == 3 ? (1 << f.depth) - 1 : 1 << (f.depth - 1)));
                    uint8_t *to = row + (component.secondHalf ? l.stride / 2 : 0);
                    const int parts = partsOf(p, c), rows = c == 1 || c == 2 ? -(-picture.height() >> f.log2ChromaH) : picture.height();
                    for (int part = 0; part < parts && y * parts + part < rows; ++part)
                        writeComponent(f, component, p.groupBytes, to, part, parts,
                                       picture.hasPlane(c) ? picture.row(c, y * parts + part) : missing.data(), columns);
                }
                for (const auto &[first, count] : f.ones)
                    for (int g = 0; g < groups; ++g)
                        for (int bit = first; bit < first + count; ++bit)
                            row[g * p.groupBytes + bit / 8] |= uint8_t(1 << (f.bigEndian ? 7 - bit % 8 : bit % 8));
                if (p.tileWidth)
                    copyTiledRow<true>(p, l, data + l.offset, y, row, rowBytes);
            }
        });
    }
}

} // namespace xv
