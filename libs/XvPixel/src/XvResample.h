#pragma once

#include "XvPixel/XvProcessor.h"

#include <cstddef>
#include <cstdint>
#include <vector>

namespace xv {

// Which source samples make up each destination sample in one direction
struct XvAxis {
    int size = 0; // of the destination
    int taps = 1;
    std::vector<int> first;     // [size]
    std::vector<float> weights; // [size * taps]
    bool copy = false;          // every sample is source sample i + first[0]
};

// Destination sample i is at the position a * i + b of the source. Only the source
// samples low..high are used; beyond them the last ones are repeated.
XvAxis xvMakeAxis(int size, double a, double b, int low, int high, XvFilter filter);

// Rows [begin, end) of the destination. `out` is the row `begin`.
void xvResampleRows(const uint16_t *source, ptrdiff_t sourceStride, const XvAxis &x, const XvAxis &y, int begin, int end, float *out,
                    ptrdiff_t outStride);
// The same with floats as source. `source` is the row `sourceTop`; only rows that are needed have to be there.
void xvResampleRows(const float *source, int sourceTop, ptrdiff_t sourceStride, const XvAxis &x, const XvAxis &y, int begin, int end, float *out,
                    ptrdiff_t outStride);

} // namespace xv
