#include "XvPixel/XvColor.h"

#include <algorithm>
#include <cmath>

namespace xv {

XvColorInfo xvResolveColor(XvColorInfo c, int width, int height)
{
    const bool sd = width <= 1024 && height <= 576;
    if (c.transfer == XvTransfer::Unknown)
        c.transfer = XvTransfer::BT709;
    const bool wide = c.isHdr() || c.primaries == XvPrimaries::BT2020 || c.matrix == XvMatrix::BT2020;
    if (c.matrix == XvMatrix::Unknown) {
        if (wide)
            c.matrix = XvMatrix::BT2020;
        else if (c.primaries == XvPrimaries::BT709)
            c.matrix = XvMatrix::BT709;
        else
            c.matrix = sd ? XvMatrix::BT601 : XvMatrix::BT709;
    }
    if (c.primaries == XvPrimaries::Unknown) {
        if (wide)
            c.primaries = XvPrimaries::BT2020;
        else if (c.matrix == XvMatrix::BT601)
            c.primaries = height == 576 || height == 288 || height == 144 ? XvPrimaries::BT601_625 : XvPrimaries::BT601_525;
        else
            c.primaries = XvPrimaries::BT709;
    }
    if (c.range == XvRange::Unknown)
        c.range = XvRange::Limited;
    if (c.site == XvChromaSite::Unknown)
        c.site = XvChromaSite::Left;
    return c;
}

XvColorInfo xvOverrideColor(XvColorInfo base, const XvColorInfo &over)
{
    if (over.matrix != XvMatrix::Unknown)
        base.matrix = over.matrix;
    if (over.primaries != XvPrimaries::Unknown)
        base.primaries = over.primaries;
    if (over.transfer != XvTransfer::Unknown)
        base.transfer = over.transfer;
    if (over.range != XvRange::Unknown)
        base.range = over.range;
    if (over.site != XvChromaSite::Unknown)
        base.site = over.site;
    if (over.peakNits > 0)
        base.peakNits = over.peakNits;
    return base;
}

XvColorInfo xvColorSdr709() { return {XvMatrix::BT709, XvPrimaries::BT709, XvTransfer::BT709}; }
XvColorInfo xvColorSdr601(bool lines625)
{
    return {XvMatrix::BT601, lines625 ? XvPrimaries::BT601_625 : XvPrimaries::BT601_525, XvTransfer::BT709};
}
XvColorInfo xvColorSdr2020() { return {XvMatrix::BT2020, XvPrimaries::BT2020, XvTransfer::BT709}; }
XvColorInfo xvColorHdr10() { return {XvMatrix::BT2020, XvPrimaries::BT2020, XvTransfer::PQ}; }
XvColorInfo xvColorHlg() { return {XvMatrix::BT2020, XvPrimaries::BT2020, XvTransfer::HLG}; }

const char *xvName(XvMatrix v)
{
    switch (v) {
    case XvMatrix::Unknown: break;
    case XvMatrix::BT601: return "BT.601";
    case XvMatrix::BT709: return "BT.709";
    case XvMatrix::BT2020: return "BT.2020";
    case XvMatrix::SMPTE240M: return "SMPTE 240M";
    case XvMatrix::FCC: return "FCC";
    case XvMatrix::YCgCo: return "YCgCo";
    }
    return "Unknown";
}

const char *xvName(XvPrimaries v)
{
    switch (v) {
    case XvPrimaries::Unknown: break;
    case XvPrimaries::BT709: return "BT.709";
    case XvPrimaries::BT601_525: return "BT.601 (525 lines)";
    case XvPrimaries::BT601_625: return "BT.601 (625 lines)";
    case XvPrimaries::BT2020: return "BT.2020";
    case XvPrimaries::DciP3: return "DCI-P3";
    case XvPrimaries::DisplayP3: return "Display P3";
    case XvPrimaries::BT470M: return "BT.470 M";
    case XvPrimaries::Film: return "Film";
    }
    return "Unknown";
}

const char *xvName(XvTransfer v)
{
    switch (v) {
    case XvTransfer::Unknown: break;
    case XvTransfer::BT709: return "SDR (BT.1886)";
    case XvTransfer::SRGB: return "sRGB";
    case XvTransfer::Gamma22: return "Gamma 2.2";
    case XvTransfer::Gamma28: return "Gamma 2.8";
    case XvTransfer::Linear: return "Linear";
    case XvTransfer::PQ: return "HDR PQ (ST 2084)";
    case XvTransfer::HLG: return "HDR HLG";
    }
    return "Unknown";
}

const char *xvName(XvRange v)
{
    return v == XvRange::Limited ? "Limited" : v == XvRange::Full ? "Full" : "Unknown";
}

const char *xvName(XvChromaSite v)
{
    switch (v) {
    case XvChromaSite::Unknown: break;
    case XvChromaSite::Left: return "Left";
    case XvChromaSite::Center: return "Center";
    case XvChromaSite::TopLeft: return "Top left";
    case XvChromaSite::Top: return "Top";
    case XvChromaSite::BottomLeft: return "Bottom left";
    case XvChromaSite::Bottom: return "Bottom";
    }
    return "Unknown";
}

std::string xvDescribe(const XvColorInfo &c)
{
    std::string s;
    if (c.transfer == XvTransfer::PQ)
        s = "HDR PQ, ";
    else if (c.transfer == XvTransfer::HLG)
        s = "HDR HLG, ";
    else if (c.transfer != XvTransfer::BT709 && c.transfer != XvTransfer::Unknown)
        s = std::string(xvName(c.transfer)) + ", ";
    s += xvName(c.matrix);
    const bool usual = (c.matrix == XvMatrix::BT709 && c.primaries == XvPrimaries::BT709)
        || (c.matrix == XvMatrix::BT2020 && c.primaries == XvPrimaries::BT2020)
        || (c.matrix == XvMatrix::BT601 && (c.primaries == XvPrimaries::BT601_525 || c.primaries == XvPrimaries::BT601_625));
    if (!usual)
        s += std::string(" with ") + xvName(c.primaries) + " primaries";
    return s + (c.range == XvRange::Full ? ", full range" : ", limited range");
}

namespace {
// SMPTE ST 2084
constexpr double M1 = 2610.0 / 16384, M2 = 2523.0 / 4096 * 128;
constexpr double C1 = 3424.0 / 4096, C2 = 2413.0 / 4096 * 32, C3 = 2392.0 / 4096 * 32;
// ARIB STD-B67
constexpr double HlgA = 0.17883277, HlgB = 0.28466892, HlgC = 0.55991073;
} // namespace

double xvPqToLinear(double v)
{
    const double p = std::pow(std::clamp(v, 0.0, 1.0), 1 / M2);
    return std::pow(std::max(p - C1, 0.0) / (C2 - C3 * p), 1 / M1);
}

double xvLinearToPq(double l)
{
    const double p = std::pow(std::max(l, 0.0), M1);
    return std::pow((C1 + C2 * p) / (1 + C3 * p), M2);
}

double xvHlgToScene(double v)
{
    v = std::max(v, 0.0);
    return v <= 0.5 ? v * v / 3 : (std::exp((v - HlgC) / HlgA) + HlgB) / 12;
}

double xvSceneToHlg(double l)
{
    l = std::max(l, 0.0);
    return l <= 1.0 / 12 ? std::sqrt(3 * l) : HlgA * std::log(12 * l - HlgB) + HlgC;
}

} // namespace xv
