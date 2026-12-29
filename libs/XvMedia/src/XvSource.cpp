#include "XvMedia/XvSource.h"

#include <algorithm>
#include <cmath>

namespace xv {

XvRational xvFrameRate(double fps)
{
    if (!(fps > 0) || fps > 100000)
        return {25, 1};
    const double whole = std::round(fps);
    if (std::fabs(fps - whole) < 0.0005)
        return {int(whole), 1};
    if (std::fabs(fps - whole * 1000 / 1001) < 0.006) // 23.976, 29.97, 59.94
        return {int(whole) * 1000, 1001};
    return {int(std::lround(fps * 1000)), 1000};
}

double XvSource::timeOf(int64_t frame) const
{
    return double(frame) * m_info.frameRate.den / std::max(m_info.frameRate.num, 1);
}

int64_t XvSource::frameAt(double seconds) const
{
    const auto frame = int64_t(std::floor(seconds * m_info.frameRate.value() + 1e-6));
    return std::clamp<int64_t>(frame, 0, std::max<int64_t>(m_info.frameCount - 1, 0));
}

std::unique_ptr<XvSource> xvOpenMedia(const std::string &location, const XvVlcOptions &options, const XvProgressFunction &progress,
                                      std::string &error)
{
    bool canceled = false;
    const auto watch = [&](const XvProgress &p) {
        const XvContinue answer = progress ? progress(p) : XvContinue::Yes;
        canceled |= answer == XvContinue::Cancel;
        return answer;
    };
    if (auto source = xvOpenFFmpeg(location, watch, error))
        return source;
    if (canceled)
        return nullptr;
    const std::string first = error;
    if (auto source = xvOpenVlc(location, options, watch, error)) {
        error.clear();
        return source;
    }
    if (!canceled)
        error = "FFmpeg: " + first + "\nlibVLC: " + error;
    return nullptr;
}

} // namespace xv
