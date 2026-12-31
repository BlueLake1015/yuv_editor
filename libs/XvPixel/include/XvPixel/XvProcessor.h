#pragma once

#include "XvColor.h"
#include "XvFormat.h"
#include "XvPicture.h"
#include "XvPixelExport.h"

#include <memory>
#include <mutex>
#include <optional>

namespace xv {

struct XvRect {
    int x = 0, y = 0, width = 0, height = 0;
    bool isEmpty() const { return width <= 0 || height <= 0; }
    bool operator==(const XvRect &) const = default;
};

// Part of a picture in fractions of a pixel
struct XvRectF {
    double x = 0, y = 0, width = 0, height = 0;
};

enum class XvFilter { Nearest, Bilinear, Bicubic, Lanczos, Area };
enum class XvRounding { Nearest, Truncate, Ordered, ErrorDiffusion };
enum class XvToneCurve { BT2390, Mobius, Hable, Reinhard, Clip };

XVPIXEL_API const char *xvName(XvFilter v);
XVPIXEL_API const char *xvName(XvRounding v);
XVPIXEL_API const char *xvName(XvToneCurve v);

struct XvToneMapping {
    XvToneCurve curve = XvToneCurve::BT2390;
    double sourcePeak = 0;   // brightness of the brightest HDR pixel in nits, 0 = from the file
    double sdrWhite = 203;   // brightness of SDR white within HDR in nits (ITU-R BT.2408: 203)
    double expandedPeak = 0; // SDR to HDR: highlights are raised up to this brightness, 0 = not
    bool operator==(const XvToneMapping &) const = default;
};

// What happens to a picture, in this order: crop, scale, convert colours, change the format.
struct XvProcessSettings {
    XvRect crop;                      // empty = whole picture
    int width = 0, height = 0;        // 0 = as cropped
    XvFilter filter = XvFilter::Bicubic;
    const XvFormat *format = nullptr; // nullptr = like the source
    XvColorInfo color;                // target; what is unknown stays as in the source
    XvToneMapping tone;
    XvRounding rounding = XvRounding::Nearest;
    bool operator==(const XvProcessSettings &) const = default;
};

struct XvOutputDescription {
    int width = 0, height = 0;
    XvColorInfo color;
    bool colorConverted = false; // not only YUV samples are rearranged
    bool toneMapped = false;     // brightness is compressed
};

XVPIXEL_API XvOutputDescription xvDescribeOutput(int width, int height, const XvColorInfo &color, const XvProcessSettings &settings);

// Settings that only make what a window shows of the result, to play large pictures in time
struct XvPreview {
    XvProcessSettings settings;
    XvRectF area;                       // what this result shows, in pixels of the whole one
    int wholeWidth = 0, wholeHeight = 0;
    bool reduced = false;               // made smaller; otherwise the samples are those of the whole result
};

// `visible` is the part of the whole result that is drawn with width x height pixels. Nothing is
// returned if the whole result is hardly more work.
XVPIXEL_API std::optional<XvPreview> xvPreviewOf(const XvProcessSettings &settings, int sourceWidth, int sourceHeight, const XvRectF &visible,
                                                 int width, int height);

// Applies settings to pictures. The same object can be used by several threads.
class XVPIXEL_API XvProcessor {
public:
    explicit XvProcessor(XvProcessSettings settings = {});
    ~XvProcessor();
    const XvProcessSettings &settings() const { return m_settings; }
    // Without changes the result shares the samples of the source
    XvPicture process(const XvPicture &source) const;
    // Needs much more time than changing the size or the format
    bool isSlow(const XvPicture &source) const;

private:
    struct Plan;
    std::shared_ptr<const Plan> planFor(const XvPicture &source) const;
    XvProcessSettings m_settings;
    mutable std::mutex m_mutex;
    mutable std::shared_ptr<const Plan> m_plan;
};

} // namespace xv
