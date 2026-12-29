#include "XvResample.h"

#include <algorithm>
#include <cmath>
#include <numbers>

namespace xv {

namespace {

double kernel(XvFilter filter, double x)
{
    x = std::fabs(x);
    switch (filter) {
    case XvFilter::Nearest:
    case XvFilter::Area: return x <= 0.5 ? 1 : 0;
    case XvFilter::Bilinear: return std::max(1 - x, 0.0);
    case XvFilter::Bicubic: // Catmull-Rom
        return x < 1 ? (1.5 * x - 2.5) * x * x + 1 : x < 2 ? ((-0.5 * x + 2.5) * x - 4) * x + 2 : 0;
    case XvFilter::Lanczos: {
        if (x < 1e-9)
            return 1;
        const double p = std::numbers::pi * x;
        return x < 3 ? 3 * std::sin(p) * std::sin(p / 3) / (p * p) : 0;
    }
    }
    return 0;
}

double radius(XvFilter filter)
{
    switch (filter) {
    case XvFilter::Nearest:
    case XvFilter::Area: return 0.5;
    case XvFilter::Bilinear: return 1;
    case XvFilter::Bicubic: return 2;
    case XvFilter::Lanczos: return 3;
    }
    return 1;
}

} // namespace

XvAxis xvMakeAxis(int size, double a, double b, int low, int high, XvFilter filter)
{
    XvAxis axis;
    axis.size = size;
    axis.first.resize(size_t(size));
    const auto isWhole = [](double v) { return std::fabs(v - std::round(v)) < 1e-6; };

    if (std::fabs(a - 1) < 1e-9 && isWhole(b) && int(std::lround(b)) >= low && int(std::lround(b)) + size - 1 <= high) {
        axis.copy = true;
        for (int i = 0; i < size; ++i)
            axis.first[size_t(i)] = int(std::lround(b)) + i;
        axis.weights.assign(size_t(size), 1.0f);
        return axis;
    }
    if (filter == XvFilter::Nearest) {
        for (int i = 0; i < size; ++i)
            axis.first[size_t(i)] = std::clamp(int(std::floor(a * i + b + 0.5 + 1e-9)), low, high);
        axis.weights.assign(size_t(size), 1.0f);
        return axis;
    }

    const double scale = std::max(a, 1.0); // a wider filter against aliasing when the picture gets smaller
    const double reach = radius(filter) * scale + (filter == XvFilter::Area ? 0.5 : 0);
    axis.taps = std::min(int(std::ceil(reach * 2)) + 1, high - low + 1);
    axis.weights.assign(size_t(size) * size_t(axis.taps), 0.0f);
    std::vector<double> sums(size_t(axis.taps), 0.0);
    for (int i = 0; i < size; ++i) {
        const double center = a * i + b;
        const int from = int(std::ceil(center - reach)), to = int(std::floor(center + reach));
        const int first = std::clamp(from, low, high - axis.taps + 1);
        std::ranges::fill(sums, 0.0);
        double total = 0;
        for (int k = from; k <= to; ++k) {
            double w;
            if (filter == XvFilter::Area) // the part of the source pixel that is covered
                w = std::max(0.0, std::min(k + 0.5, center + scale / 2) - std::max(k - 0.5, center - scale / 2));
            else
                w = kernel(filter, (k - center) / scale);
            const int index = std::clamp(std::clamp(k, low, high) - first, 0, axis.taps - 1);
            sums[size_t(index)] += w;
            total += w;
        }
        axis.first[size_t(i)] = first;
        for (int t = 0; t < axis.taps; ++t)
            axis.weights[size_t(i) * size_t(axis.taps) + size_t(t)] = float(sums[size_t(t)] / total);
    }
    return axis;
}

namespace {

template <class T>
void horizontal(const T *in, const XvAxis &x, float *out)
{
    const int n = x.size;
    if (x.copy) {
        in += x.first[0];
        for (int i = 0; i < n; ++i)
            out[i] = float(in[i]);
        return;
    }
    const float *w = x.weights.data();
    const int *first = x.first.data();
    switch (x.taps) {
    case 1:
        for (int i = 0; i < n; ++i)
            out[i] = float(in[first[i]]);
        return;
    default:
        for (int i = 0; i < n; ++i, w += x.taps) {
            const T *p = in + first[i];
            float a = 0, b = 0;
            int t = 0;
            for (; t + 1 < x.taps; t += 2) {
                a += w[t] * float(p[t]);
                b += w[t + 1] * float(p[t + 1]);
            }
            if (t < x.taps)
                a += w[t] * float(p[t]);
            out[i] = a + b;
        }
    }
}

template <class T>
void resample(const T *source, int top, ptrdiff_t sourceStride, const XvAxis &x, const XvAxis &y, int begin, int end, float *out,
              ptrdiff_t outStride)
{
    if (y.taps == 1) { // copied or nearest
        for (int i = begin; i < end; ++i, out += outStride) {
            const int row = y.first[size_t(i)];
            if (i > begin && row == y.first[size_t(i - 1)])
                std::copy_n(out - outStride, x.size, out);
            else
                horizontal(source + (row - top) * sourceStride, x, out);
        }
        return;
    }
    // Rows that are already scaled horizontally, in a ring
    const int taps = y.taps;
    thread_local std::vector<float> ring;
    if (ring.size() < size_t(taps) * size_t(x.size))
        ring.resize(size_t(taps) * size_t(x.size));
    std::vector<int> rowIn(size_t(taps), -1);
    for (int i = begin; i < end; ++i, out += outStride) {
        std::fill_n(out, x.size, 0.0f);
        const float *w = y.weights.data() + size_t(i) * size_t(taps);
        for (int t = 0; t < taps; ++t) {
            if (w[t] == 0)
                continue;
            const int row = y.first[size_t(i)] + t, slot = row % taps;
            float *line = ring.data() + size_t(slot) * size_t(x.size);
            if (rowIn[size_t(slot)] != row) {
                horizontal(source + (row - top) * sourceStride, x, line);
                rowIn[size_t(slot)] = row;
            }
            const float weight = w[t];
            for (int c = 0; c < x.size; ++c)
                out[c] += weight * line[c];
        }
    }
}

} // namespace

void xvResampleRows(const uint16_t *source, ptrdiff_t sourceStride, const XvAxis &x, const XvAxis &y, int begin, int end, float *out,
                    ptrdiff_t outStride)
{
    resample(source, 0, sourceStride, x, y, begin, end, out, outStride);
}

void xvResampleRows(const float *source, int sourceTop, ptrdiff_t sourceStride, const XvAxis &x, const XvAxis &y, int begin, int end, float *out,
                    ptrdiff_t outStride)
{
    resample(source, sourceTop, sourceStride, x, y, begin, end, out, outStride);
}

} // namespace xv
