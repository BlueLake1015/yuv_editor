#pragma once

#include "XvColor.h"
#include "XvPixelExport.h"

#include <cstddef>
#include <cstdint>
#include <memory>

namespace xv {

// A YUV picture in memory: up to four planes (Y, U, V, A) of 16 bit samples, whatever the
// file format was. The value of a sample is that of the file: 0..1023 with 10 bit.
// Copies share the samples.
class XVPIXEL_API XvPicture {
public:
    XvPicture() = default;
    // The samples are not initialized
    XvPicture(int width, int height, int depth, int log2ChromaW, int log2ChromaH, bool chroma, bool alpha);

    bool isValid() const { return m_width > 0; }
    int width() const { return m_width; }
    int height() const { return m_height; }
    int depth() const { return m_depth; }
    int maxValue() const { return (1 << m_depth) - 1; }
    int log2ChromaW() const { return m_log2ChromaW; }
    int log2ChromaH() const { return m_log2ChromaH; }
    bool hasPlane(int plane) const { return m_planes[plane].data != nullptr; }
    bool hasChroma() const { return hasPlane(1); }
    bool hasAlpha() const { return hasPlane(3); }

    int planeWidth(int plane) const { return isChroma(plane) ? -(-m_width >> m_log2ChromaW) : m_width; }
    int planeHeight(int plane) const { return isChroma(plane) ? -(-m_height >> m_log2ChromaH) : m_height; }
    ptrdiff_t stride(int plane) const { return m_planes[plane].stride; } // in samples
    const uint16_t *row(int plane, int y) const { return m_planes[plane].data + y * m_planes[plane].stride; }
    uint16_t *row(int plane, int y) { return m_planes[plane].data + y * m_planes[plane].stride; }
    // The sample that belongs to the pixel (x, y) of the picture
    int sample(int plane, int x, int y) const
    {
        return isChroma(plane) ? row(plane, y >> m_log2ChromaH)[x >> m_log2ChromaW] : row(plane, y)[x];
    }
    size_t byteCount() const { return m_bytes; }
    void fill(int plane, uint16_t value);

    XvColorInfo color;

private:
    static bool isChroma(int plane) { return plane == 1 || plane == 2; }
    struct Plane {
        uint16_t *data = nullptr;
        ptrdiff_t stride = 0;
    };
    int m_width = 0, m_height = 0, m_depth = 8, m_log2ChromaW = 0, m_log2ChromaH = 0;
    Plane m_planes[4];
    size_t m_bytes = 0;
    std::shared_ptr<uint16_t[]> m_samples;
};

} // namespace xv
