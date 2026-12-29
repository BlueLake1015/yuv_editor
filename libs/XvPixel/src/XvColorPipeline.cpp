#include "XvColorPipeline.h"

#include <algorithm>
#include <cmath>

namespace xv {

XvMatrix3 xvInverse(const XvMatrix3 &m)
{
    XvMatrix3 r;
    const double det = m[0][0] * (m[1][1] * m[2][2] - m[1][2] * m[2][1]) - m[0][1] * (m[1][0] * m[2][2] - m[1][2] * m[2][0])
        + m[0][2] * (m[1][0] * m[2][1] - m[1][1] * m[2][0]);
    for (size_t i = 0; i < 3; ++i)
        for (size_t j = 0; j < 3; ++j) {
            const size_t a = (j + 1) % 3, b = (j + 2) % 3, c = (i + 1) % 3, d = (i + 2) % 3;
            r[i][j] = (m[a][c] * m[b][d] - m[a][d] * m[b][c]) / det;
        }
    return r;
}

namespace {

XvMatrix3 multiply(const XvMatrix3 &a, const XvMatrix3 &b)
{
    XvMatrix3 r{};
    for (size_t i = 0; i < 3; ++i)
        for (size_t j = 0; j < 3; ++j)
            for (size_t k = 0; k < 3; ++k)
                r[i][j] += a[i][k] * b[k][j];
    return r;
}

std::array<double, 3> multiply(const XvMatrix3 &a, const std::array<double, 3> &v)
{
    std::array<double, 3> r{};
    for (size_t i = 0; i < 3; ++i)
        r[i] = a[i][0] * v[0] + a[i][1] * v[1] + a[i][2] * v[2];
    return r;
}

std::array<double, 3> xyzOfWhite(double x, double y) { return {x / y, 1, (1 - x - y) / y}; }

constexpr double D65x = 0.3127, D65y = 0.3290;

// Tone curves. All get and return nits.
double toneCurve(XvToneCurve curve, double light, double peak, double target)
{
    const double x = std::min(light, peak) / target, p = peak / target;
    switch (curve) {
    case XvToneCurve::Clip: return std::min(light, target);
    case XvToneCurve::Reinhard: return target * x * (1 + x / (p * p)) / (1 + x);
    case XvToneCurve::Hable: {
        const auto f = [](double v) { return (v * (0.15 * v + 0.05) + 0.004) / (v * (0.15 * v + 0.5) + 0.06) - 0.004 / 0.06; };
        return target * f(x) / f(p);
    }
    case XvToneCurve::Mobius: { // unchanged up to 0.3, then rolls off
        constexpr double j = 0.3;
        if (x <= j)
            return target * x;
        const double a = -j * j * (p - 1) / (j * j - 2 * j + p), b = (j * j - 2 * j * p + p) / std::max(p - 1, 1e-6);
        return target * (b * b + 2 * b * j + j * j) / (b - a) * (x + a) / (x + b);
    }
    case XvToneCurve::BT2390: {
        const double top = xvLinearToPq(peak / 10000), e1 = xvLinearToPq(x * target / 10000) / top;
        const double limit = xvLinearToPq(target / 10000) / top, knee = 1.5 * limit - 0.5;
        if (e1 <= knee)
            return x * target;
        const double t = (e1 - knee) / (1 - knee), t2 = t * t, t3 = t2 * t;
        const double e2 = (2 * t3 - 3 * t2 + 1) * knee + (t3 - 2 * t2 + t) * (1 - knee) + (-2 * t3 + 3 * t2) * limit;
        return 10000 * xvPqToLinear(e2 * top);
    }
    }
    return light;
}

// Signal to light for everything but PQ and HLG; 1 is white
double sdrToLight(XvTransfer t, double v)
{
    switch (t) {
    case XvTransfer::SRGB: return v <= 0.04045 ? v / 12.92 : std::pow((v + 0.055) / 1.055, 2.4);
    case XvTransfer::Gamma22: return std::pow(v, 2.2);
    case XvTransfer::Gamma28: return std::pow(v, 2.8);
    case XvTransfer::Linear: return v;
    default: return std::pow(v, 2.4);
    }
}

double lightToSdr(XvTransfer t, double l)
{
    switch (t) {
    case XvTransfer::SRGB: return l <= 0.0031308 ? l * 12.92 : 1.055 * std::pow(l, 1 / 2.4) - 0.055;
    case XvTransfer::Gamma22: return std::pow(l, 1 / 2.2);
    case XvTransfer::Gamma28: return std::pow(l, 1 / 2.8);
    case XvTransfer::Linear: return l;
    default: return std::pow(l, 1 / 2.4);
    }
}

double hlgGamma(double peak) { return 1.2 + 0.42 * std::log10(peak / 1000); }

bool isWide(XvPrimaries p) { return p == XvPrimaries::BT2020 || p == XvPrimaries::DciP3 || p == XvPrimaries::DisplayP3; }

} // namespace

XvMatrix3 xvYuvToRgb(XvMatrix matrix)
{
    double kr = 0.2126, kb = 0.0722;
    switch (matrix) {
    case XvMatrix::YCgCo: return {{{1, -1, 1}, {1, 1, 0}, {1, -1, -1}}};
    case XvMatrix::BT601: kr = 0.299, kb = 0.114; break;
    case XvMatrix::BT2020: kr = 0.2627, kb = 0.0593; break;
    case XvMatrix::SMPTE240M: kr = 0.212, kb = 0.087; break;
    case XvMatrix::FCC: kr = 0.30, kb = 0.11; break;
    default: break;
    }
    const double kg = 1 - kr - kb;
    return {{{1, 0, 2 * (1 - kr)}, {1, -2 * (1 - kb) * kb / kg, -2 * (1 - kr) * kr / kg}, {1, 2 * (1 - kb), 0}}};
}

XvMatrix3 xvPrimariesToXyz(XvPrimaries p)
{
    double c[8] = {0.640, 0.330, 0.300, 0.600, 0.150, 0.060, D65x, D65y}; // red, green, blue, white
    const auto set = [&](std::initializer_list<double> v) { std::ranges::copy(v, c); };
    switch (p) {
    case XvPrimaries::BT601_525: set({0.630, 0.340, 0.310, 0.595, 0.155, 0.070}); break;
    case XvPrimaries::BT601_625: set({0.640, 0.330, 0.290, 0.600, 0.150, 0.060}); break;
    case XvPrimaries::BT2020: set({0.708, 0.292, 0.170, 0.797, 0.131, 0.046}); break;
    case XvPrimaries::DciP3: set({0.680, 0.320, 0.265, 0.690, 0.150, 0.060, 0.314, 0.351}); break;
    case XvPrimaries::DisplayP3: set({0.680, 0.320, 0.265, 0.690, 0.150, 0.060}); break;
    case XvPrimaries::BT470M: set({0.67, 0.33, 0.21, 0.71, 0.14, 0.08, 0.310, 0.316}); break;
    case XvPrimaries::Film: set({0.681, 0.319, 0.243, 0.692, 0.145, 0.049, 0.310, 0.316}); break;
    default: break;
    }
    XvMatrix3 m;
    for (size_t i = 0; i < 3; ++i) {
        const auto v = xyzOfWhite(c[2 * i], c[2 * i + 1]);
        for (size_t j = 0; j < 3; ++j)
            m[j][i] = v[j];
    }
    const auto white = xyzOfWhite(c[6], c[7]);
    const auto scale = multiply(xvInverse(m), white);
    for (auto &row : m)
        for (size_t i = 0; i < 3; ++i)
            row[i] *= scale[i];
    if (c[6] == D65x && c[7] == D65y)
        return m;
    // Bradford adaptation of another white to D65
    const XvMatrix3 cone = {{{0.8951, 0.2664, -0.1614}, {-0.7502, 1.7135, 0.0367}, {0.0389, -0.0685, 1.0296}}};
    const auto from = multiply(cone, white), to = multiply(cone, xyzOfWhite(D65x, D65y));
    XvMatrix3 adapt{};
    for (size_t i = 0; i < 3; ++i)
        adapt[i][i] = to[i] / from[i];
    return multiply(multiply(xvInverse(cone), multiply(adapt, cone)), m);
}

XvCodeScale xvCodeScale(XvRange range, int depth)
{
    const double unit = double(1 << depth) / 256;
    if (range == XvRange::Full)
        return {double((1 << depth) - 1), 0, double((1 << depth) - 1), 128 * unit};
    return {219 * unit, 16 * unit, 224 * unit, 128 * unit};
}

void XvColorPipeline::Affine::apply(float *a, float *b, float *c, int count) const
{
    const float m00 = m[0][0], m01 = m[0][1], m02 = m[0][2], m10 = m[1][0], m11 = m[1][1], m12 = m[1][2], m20 = m[2][0], m21 = m[2][1],
                m22 = m[2][2], o0 = o[0], o1 = o[1], o2 = o[2];
    for (int i = 0; i < count; ++i) {
        const float x = a[i], y = b[i], z = c[i];
        a[i] = m00 * x + m01 * y + m02 * z + o0;
        b[i] = m10 * x + m11 * y + m12 * z + o1;
        c[i] = m20 * x + m21 * y + m22 * z + o2;
    }
}

void XvColorPipeline::prepare(const XvColorInfo &from, int fromDepth, const XvColorInfo &to, const XvToneMapping &tone)
{
    const XvMatrix3 rgb = xvYuvToRgb(from.matrix);
    const XvCodeScale in = xvCodeScale(from.range, fromDepth);
    for (size_t i = 0; i < 3; ++i) {
        m_decode.m[i][0] = float(rgb[i][0] / in.lumaScale);
        m_decode.m[i][1] = float(rgb[i][1] / in.chromaScale);
        m_decode.m[i][2] = float(rgb[i][2] / in.chromaScale);
        m_decode.o[i] = float(-rgb[i][0] * in.lumaOffset / in.lumaScale - (rgb[i][1] + rgb[i][2]) * in.chromaOffset / in.chromaScale);
    }
    if (from.primaries == to.primaries && from.transfer == to.transfer)
        return;
    m_light = true;

    // Light is in nits. SDR white has the brightness that it gets within HDR.
    const double white = tone.sdrWhite > 0 ? tone.sdrWhite : 203;
    constexpr double HlgPeak = 1000;
    double sourcePeak = white;
    constexpr float Low = 1.0f / (1 << 20);
    if (from.transfer == XvTransfer::PQ) {
        sourcePeak = tone.sourcePeak > 0 ? tone.sourcePeak : from.peakNits > 0 ? from.peakNits : 1000;
        m_toLight.build([](double v) { return 10000 * xvPqToLinear(v); }, Low, 1);
    } else if (from.transfer == XvTransfer::HLG) {
        sourcePeak = tone.sourcePeak > 0 ? tone.sourcePeak : HlgPeak;
        m_fromHlg = true;
        const double gamma = hlgGamma(sourcePeak);
        m_toLight.build([&](double v) { return sourcePeak * xvHlgToScene(v); }, Low, 1);
        m_hlgIn.build([&](double y) { return std::pow(y / sourcePeak, gamma - 1); }, 1e-4f, float(sourcePeak), XvCurve::Start::Constant);
    } else {
        m_toLight.build([&](double v) { return white * sdrToLight(from.transfer, v); }, Low, 2);
    }
    double targetPeak = 10000;
    if (to.transfer == XvTransfer::PQ) {
        m_fromLight.build([](double l) { return xvLinearToPq(l / 10000); }, 1e-7f, 10000);
    } else if (to.transfer == XvTransfer::HLG) {
        targetPeak = HlgPeak;
        m_toHlg = true;
        const double gamma = hlgGamma(HlgPeak);
        m_fromLight.build([](double l) { return xvSceneToHlg(l / HlgPeak); }, 1e-7f, float(HlgPeak));
        m_hlgOut.build([&](double y) { return std::pow(y / HlgPeak, (1 - gamma) / gamma); }, 1e-4f, float(HlgPeak), XvCurve::Start::Constant);
    } else {
        targetPeak = white;
        m_fromLight.build([&](double l) { return lightToSdr(to.transfer, l / white); }, float(white) * 1e-7f, float(white) * 4);
    }

    if (from.isHdr() && sourcePeak > targetPeak * 1.001) {
        m_toneMapped = m_scaled = true;
        m_tone.build([&](double l) { return toneCurve(tone.curve, l, sourcePeak, targetPeak) / l; }, 1e-3f, 16384, XvCurve::Start::Constant);
    } else if (!from.isHdr() && to.isHdr() && tone.expandedPeak > white) {
        m_scaled = true;
        const double top = std::min(tone.expandedPeak, targetPeak);
        m_tone.build(
            [&](double l) { // from half of the light on, highlights rise to the new peak without a visible step
                const double x = l / white, s = std::max(std::min(x, 1.0) - 0.5, 0.0) / 0.5;
                return (l + (top - white) * s * s) / l;
            },
            1e-3f, 16384, XvCurve::Start::Constant);
    }

    const XvMatrix3 inXyz = xvPrimariesToXyz(from.primaries), outXyz = xvPrimariesToXyz(to.primaries);
    for (size_t i = 0; i < 3; ++i) {
        m_lumaIn[i] = float(inXyz[1][i]);
        m_lumaOut[i] = float(outXyz[1][i]);
    }
    m_gamut = from.primaries != to.primaries;
    const XvMatrix3 convert = multiply(xvInverse(outXyz), inXyz);
    for (size_t i = 0; i < 3; ++i)
        for (size_t j = 0; j < 3; ++j)
            m_primaries[i][j] = float(convert[i][j]);
    // Colours that the target cannot show lose saturation, not their hue. YUV can carry the few
    // that are just outside when one SDR standard is converted to another.
    m_fit = to.isHdr() || from.isHdr() || (isWide(from.primaries) && !isWide(to.primaries));
    m_maxLight = float(targetPeak);
}

XvColorPipeline::XvColorPipeline(const XvColorInfo &from, int fromDepth, const XvColorInfo &to, int toDepth, const XvToneMapping &tone)
{
    prepare(from, fromDepth, to, tone);
    const XvMatrix3 yuv = xvInverse(xvYuvToRgb(to.matrix));
    const XvCodeScale out = xvCodeScale(to.range, toDepth);
    for (size_t j = 0; j < 3; ++j) {
        m_encode.m[0][j] = float(yuv[0][j] * out.lumaScale);
        m_encode.m[1][j] = float(yuv[1][j] * out.chromaScale);
        m_encode.m[2][j] = float(yuv[2][j] * out.chromaScale);
    }
    m_encode.o[0] = float(out.lumaOffset);
    m_encode.o[1] = m_encode.o[2] = float(out.chromaOffset);
}

XvColorPipeline::XvColorPipeline(const XvColorInfo &from, int fromDepth, const XvRenderSettings &settings)
{
    XvColorInfo to = from;
    if (from.isHdr() ? settings.showHdrAsSdr : isWide(from.primaries) || from.transfer == XvTransfer::Linear) {
        to.primaries = XvPrimaries::BT709;
        to.transfer = XvTransfer::BT709;
    }
    prepare(from, fromDepth, to, settings.tone);
    for (int i = 0; i < 3; ++i)
        m_encode.m[i][i] = 255;
}

void XvColorPipeline::run(float *r, float *g, float *b, int count) const
{
    m_decode.apply(r, g, b, count);
    if (m_light) {
        for (float *p : {r, g, b})
            for (int i = 0; i < count; ++i)
                p[i] = m_toLight(p[i]);
        for (int i = 0; i < count; ++i) {
            float x = r[i], y = g[i], z = b[i];
            if (m_fromHlg) {
                const float k = m_hlgIn(std::max(m_lumaIn[0] * x + m_lumaIn[1] * y + m_lumaIn[2] * z, 0.0f));
                x *= k, y *= k, z *= k;
            }
            if (m_scaled) {
                const float k = m_tone(std::max({x, y, z, 0.0f}));
                x *= k, y *= k, z *= k;
            }
            if (m_gamut) {
                const float u = x, v = y, w = z;
                x = m_primaries[0][0] * u + m_primaries[0][1] * v + m_primaries[0][2] * w;
                y = m_primaries[1][0] * u + m_primaries[1][1] * v + m_primaries[1][2] * w;
                z = m_primaries[2][0] * u + m_primaries[2][1] * v + m_primaries[2][2] * w;
            }
            if (m_fit) {
                const float low = std::min({x, y, z}), high = std::max({x, y, z});
                if (low < 0 || high > m_maxLight) {
                    const float luma = std::clamp(m_lumaOut[0] * x + m_lumaOut[1] * y + m_lumaOut[2] * z, 0.0f, m_maxLight);
                    float keep = 1; // of the saturation
                    if (low < 0)
                        keep = luma / (luma - low);
                    if (high > m_maxLight)
                        keep = std::min(keep, (m_maxLight - luma) / (high - luma));
                    x = luma + keep * (x - luma), y = luma + keep * (y - luma), z = luma + keep * (z - luma);
                }
            }
            if (m_toHlg) {
                const float k = m_hlgOut(std::max(m_lumaOut[0] * x + m_lumaOut[1] * y + m_lumaOut[2] * z, 0.0f));
                x *= k, y *= k, z *= k;
            }
            r[i] = x, g[i] = y, b[i] = z;
        }
        for (float *p : {r, g, b})
            for (int i = 0; i < count; ++i)
                p[i] = m_fromLight(p[i]);
    }
    m_encode.apply(r, g, b, count);
}

} // namespace xv
