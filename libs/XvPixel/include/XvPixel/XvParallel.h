#pragma once

#include "XvPixelExport.h"

#include <functional>

namespace xv {

// Calls work(begin, end) for parts of [0, count) on all processor cores and returns when
// everything is done. A part has at least `grain` items. Can be nested.
XVPIXEL_API void xvParallelFor(int count, int grain, const std::function<void(int begin, int end)> &work);

} // namespace xv
