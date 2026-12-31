// How the import with libVLC finds out which frames it did not get. Without libVLC, for the tests.
#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <optional>
#include <utility>
#include <vector>

namespace xv {

// What another run has of the start or the end of a video and this one has not: (before which picture it
// belongs, which one of the other run). Only if the place is certain, because this one has nothing else there.
inline std::vector<std::pair<size_t, size_t>> findMissing(const std::vector<uint64_t> &have, const std::vector<uint64_t> &other, bool atStart)
{
    // The longest sequence that both have
    const size_t n = have.size(), m = other.size();
    std::vector<std::vector<int>> common(n + 1, std::vector<int>(m + 1, 0));
    for (size_t i = n; i-- > 0;)
        for (size_t j = m; j-- > 0;)
            common[i][j] = have[i] == other[j] ? common[i + 1][j + 1] + 1 : std::max(common[i + 1][j], common[i][j + 1]);
    std::vector<std::pair<size_t, size_t>> missing;
    if (common[0][0] < 2)
        return missing;
    size_t i = 0, j = 0, gapI = 0, gapJ = 0;
    bool open = atStart; // the beginning of the lists is that of the video
    const auto close = [&] {
        if (open && gapI == i)
            for (size_t k = gapJ; k < j; ++k)
                missing.emplace_back(i, k);
    };
    while (i < n && j < m) {
        if (have[i] == other[j]) {
            close();
            open = true;
            gapI = ++i;
            gapJ = ++j;
        } else if (common[i + 1][j] >= common[i][j + 1]) {
            ++i;
        } else {
            ++j;
        }
    }
    if (!atStart) { // the end of the lists is that of the video
        i = n;
        j = m;
        close();
    }
    return missing;
}

// How many frames there should be, if that is known. libVLC counts packets and pictures together, and the end.
// Usually there is one picture per packet, or one of two packets if they contain fields.
//   late: packets that it threw away, not in `counter`; doubts: pictures that may have been repetitions;
//   tooSlow: it has reported trouble
inline std::optional<int64_t> expectedFrames(int64_t counter, int64_t frames, int64_t late, int64_t doubts, bool tooSlow)
{
    if (counter < 2 || frames < 1)
        return {};
    const int64_t both = counter - 1 + late;
    if (frames >= 20 && std::fabs(double(both) / double(frames) - 3) < 0.05)
        return both / 3;
    const int64_t count = both / 2;
    // So many cannot get lost without a message, so it is another kind of video
    if (count - frames > 3 + frames / 50 + doubts && !tooSlow)
        return {};
    return count;
}

} // namespace xv
