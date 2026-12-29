#pragma once

#include "XvPixel/XvColor.h"
#include "XvPixel/XvProcessor.h"
#include "XvPixel/XvRender.h"

#include <array>
#include <bit>
#include <cstdint>
#include <functional>
#include <vector>

namespace xv {

// A function as a table with 128 entries per power of two, so that it is equally exact for
// dark and bright values. Negative values give the negative result of the positive ones.
class XvCurve {
public:
    enum class Start { Proportional, Constant }; // what is below the first entry
    void build(const std::function<double(double)> &f, float low, float high, Start start = Start::Proportional)
    {
        m_base = std::bit_cast<uint32_t>(low) >> 16;
        m_low = low;
        const uint32_t last = std::bit_cast<uint32_t>(high) >> 16;
        m_table.resize(last - m_base + 2);
        for (uint32_t i = 0; i < m_table.size(); ++i)
            m_table[i] = float(f(double(std::bit_cast<float>((m_base + i) << 16))));
        m_start = start;
        m_slope = start == Start::Proportional ? float(f(low) / low) : 0;
    }
    float operator()(float v) const
    {
        const float x = v < 0 ? -v : v;
        float y;
        if (!(x > m_low)) {
            y = m_start == Start::Constant ? m_table[0] : x * m_slope;
        } else {
            const uint32_t bits = std::bit_cast<uint32_t>(x);
            const uint32_t i = (bits >> 16) - m_base;
            if (i + 1 >= m_table.size())
                y = m_table.back();
            else
                y = m_table[i] + float(bits & 0xffff) * (1.0f / 65536) * (m_table[i + 1] - m_table[i]);
        }
        return v < 0 ? -y : y;
    }

private:
    std::vector<float> m_table;
    uint32_t m_base = 0;
    float m_low = 0, m_slope = 0;
    Start m_start = Start::Proportional;
};

using XvMatrix3 = std::array<std::array<double, 3>, 3>;
XvMatrix3 xvYuvToRgb(XvMatrix matrix); // Y 0..1, U and V -0.5..0.5
XvMatrix3 xvInverse(const XvMatrix3 &m);
XvMatrix3 xvPrimariesToXyz(XvPrimaries p); // relative to D65

// Code values of a component: value = normalized * scale + offset
struct XvCodeScale {
    double lumaScale, lumaOffset, chromaScale, chromaOffset;
};
XvCodeScale xvCodeScale(XvRange range, int depth);

// Converts rows of samples with full chroma resolution.
class XvColorPipeline {
public:
    // To other YUV samples
    XvColorPipeline(const XvColorInfo &from, int fromDepth, const XvColorInfo &to, int toDepth, const XvToneMapping &tone);
    // To R, G, B from 0 to 255 for a monitor
    XvColorPipeline(const XvColorInfo &from, int fromDepth, const XvRenderSettings &settings);

    // In place: Y, U, V become the result
    void run(float *a, float *b, float *c, int count) const;
    bool toneMapped() const { return m_toneMapped; }

    static bool isNeeded(const XvColorInfo &from, const XvColorInfo &to)
    {
        return from.matrix != to.matrix || from.primaries != to.primaries || from.transfer != to.transfer;
    }

private:
    struct Affine {
        float m[3][3], o[3];
        void apply(float *a, float *b, float *c, int count) const;
    };
    void prepare(const XvColorInfo &from, int fromDepth, const XvColorInfo &to, const XvToneMapping &tone);

    Affine m_decode{}, m_encode{};
    bool m_light = false; // the conversion needs linear light
    XvCurve m_toLight, m_fromLight;
    bool m_fromHlg = false, m_toHlg = false;
    XvCurve m_hlgIn, m_hlgOut; // factors of the system gamma
    float m_lumaIn[3]{}, m_lumaOut[3]{};
    bool m_toneMapped = false, m_scaled = false;
    XvCurve m_tone; // factor for the brightest component
    bool m_gamut = false, m_fit = false;
    float m_primaries[3][3]{};
    float m_maxLight = 1e9f;
};

} // namespace xv
