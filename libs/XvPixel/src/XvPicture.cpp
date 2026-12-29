#include "XvPixel/XvPicture.h"

#include <algorithm>
#include <new>

namespace xv {

XvPicture::XvPicture(int width, int height, int depth, int log2ChromaW, int log2ChromaH, bool chroma, bool alpha)
    : m_width(width), m_height(height), m_depth(depth), m_log2ChromaW(chroma ? log2ChromaW : 0),
      m_log2ChromaH(chroma ? log2ChromaH : 0)
{
    constexpr size_t align = 32; // samples
    const bool present[4] = {true, chroma, chroma, alpha};
    size_t offsets[4] = {}, total = 0;
    for (int p = 0; p < 4; ++p) {
        if (!present[p])
            continue;
        m_planes[p].stride = ptrdiff_t((size_t(planeWidth(p)) + align - 1) / align * align);
        offsets[p] = total;
        total += size_t(m_planes[p].stride) * size_t(planeHeight(p));
    }
    m_samples = std::shared_ptr<uint16_t[]>(static_cast<uint16_t *>(::operator new[](total * 2, std::align_val_t(64))),
                                            [](uint16_t *p) { ::operator delete[](p, std::align_val_t(64)); });
    for (int p = 0; p < 4; ++p)
        if (present[p])
            m_planes[p].data = m_samples.get() + offsets[p];
    m_bytes = total * 2;
}

void XvPicture::fill(int plane, uint16_t value)
{
    for (int y = 0; y < planeHeight(plane); ++y)
        std::fill_n(row(plane, y), planeWidth(plane), value);
}

} // namespace xv
