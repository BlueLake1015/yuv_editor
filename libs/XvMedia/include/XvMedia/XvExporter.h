#pragma once

#include "XvMediaExport.h"
#include "XvSource.h"

#include <XvPixel/XvProcessor.h>

#include <functional>
#include <string>

namespace xv {

enum class XvExportKind {
    Raw,          // all frames one after the other in one file
    Y4m,          // YUV4MPEG2: with a header that has the size and the format
    FilePerFrame, // name_000123.yuv
};

struct XvExportOptions {
    std::string path;
    XvExportKind kind = XvExportKind::Raw;
    int64_t first = 0, last = 0; // both are included
    XvProcessSettings settings;  // the format has to be set
    XvColorInfo tags;            // replace what the source says about its colours
    XvRational frameRate;        // for the header of Y4M
};

struct XvExportResult {
    bool ok = false;
    bool canceled = false;
    std::string error;
    int64_t frames = 0;
    uint64_t bytes = 0;
};

// Whether a format can be stored in Y4M
XVMEDIA_API bool xvFitsY4m(const XvFormat &format);
// The name of a file with XvExportKind::FilePerFrame
XVMEDIA_API std::string xvFramePath(const std::string &path, int64_t frame);
// Bytes that an export will write
XVMEDIA_API uint64_t xvExportSize(const XvSourceInfo &info, const XvExportOptions &options);

// Writes frames from `source`. `progress` gets the number of finished frames and returns false
// to cancel. The files appear under their names when everything is complete; otherwise nothing
// remains, and files that existed before are not changed.
XVMEDIA_API XvExportResult xvExport(XvSource &source, const XvExportOptions &options, const std::function<bool(int64_t done, int64_t total)> &progress);

} // namespace xv
