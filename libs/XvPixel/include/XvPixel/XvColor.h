#pragma once

#include "XvPixelExport.h"

#include <span>
#include <string>

namespace xv {

enum class XvMatrix { Unknown, BT601, BT709, BT2020, SMPTE240M, FCC, YCgCo };
enum class XvPrimaries { Unknown, BT709, BT601_525, BT601_625, BT2020, DciP3, DisplayP3, BT470M, Film };
// BT709 stands for all SDR video curves (BT.601, BT.709, BT.2020 SDR); they are shown with BT.1886
enum class XvTransfer { Unknown, BT709, SRGB, Gamma22, Gamma28, Linear, PQ, HLG };
enum class XvRange { Unknown, Limited, Full };
// Where the chroma samples are between the luma samples
enum class XvChromaSite { Unknown, Left, Center, TopLeft, Top, BottomLeft, Bottom };

struct XvColorInfo {
    XvMatrix matrix = XvMatrix::Unknown;
    XvPrimaries primaries = XvPrimaries::Unknown;
    XvTransfer transfer = XvTransfer::Unknown;
    XvRange range = XvRange::Unknown;
    XvChromaSite site = XvChromaSite::Unknown;
    double peakNits = 0; // brightest pixel of HDR material (MaxCLL or mastering display), 0 = unknown

    bool operator==(const XvColorInfo &) const = default;
    bool isHdr() const { return transfer == XvTransfer::PQ || transfer == XvTransfer::HLG; }
};

// Replaces everything unknown by what is usual for this picture size
XVPIXEL_API XvColorInfo xvResolveColor(XvColorInfo color, int width, int height);
// Fields that are set in `over` replace those of `base`
XVPIXEL_API XvColorInfo xvOverrideColor(XvColorInfo base, const XvColorInfo &over);

XVPIXEL_API XvColorInfo xvColorSdr709();
XVPIXEL_API XvColorInfo xvColorSdr601(bool lines625);
XVPIXEL_API XvColorInfo xvColorSdr2020();
XVPIXEL_API XvColorInfo xvColorHdr10();
XVPIXEL_API XvColorInfo xvColorHlg();

XVPIXEL_API const char *xvName(XvMatrix v);
XVPIXEL_API const char *xvName(XvPrimaries v);
XVPIXEL_API const char *xvName(XvTransfer v);
XVPIXEL_API const char *xvName(XvRange v);
XVPIXEL_API const char *xvName(XvChromaSite v);
// "BT.709, limited" or "HDR10 PQ, BT.2020, limited"
XVPIXEL_API std::string xvDescribe(const XvColorInfo &color);

// Transfer functions between signal (0..1) and light. PQ: 1.0 = 10000 nits; HLG: scene light 0..1
XVPIXEL_API double xvPqToLinear(double signal);
XVPIXEL_API double xvLinearToPq(double light);
XVPIXEL_API double xvHlgToScene(double signal);
XVPIXEL_API double xvSceneToHlg(double light);

} // namespace xv
