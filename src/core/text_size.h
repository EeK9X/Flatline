#pragma once

// Text size slider stops (1.76): five, with 100% (the default) in the exact middle.
// A saved size that is no longer a stop (175% and 200% from 1.73 and 1.74) loads as 150%;
// anything else unknown loads as 100%.

#include <array>
#include <cstddef>

namespace spikebuster::core {

inline constexpr std::array<int, 5> kTextSizeStops{70, 85, 100, 125, 150};
inline constexpr int kDefaultTextSizeStop = 2;

inline int TextSizeStopFor(int percent) {
    for (size_t i = 0; i < kTextSizeStops.size(); ++i) {
        if (kTextSizeStops[i] == percent) return static_cast<int>(i);
    }
    if (percent == 175 || percent == 200) return static_cast<int>(kTextSizeStops.size()) - 1;
    return kDefaultTextSizeStop;
}

// A slider position (possibly out of range) as a percent.
inline int TextSizeAtStop(int stop) {
    if (stop < 0) stop = 0;
    if (stop > static_cast<int>(kTextSizeStops.size()) - 1) stop = static_cast<int>(kTextSizeStops.size()) - 1;
    return kTextSizeStops[static_cast<size_t>(stop)];
}

// Whether a view `neededW` wide at 100% has room in `roomW` when it may shrink to `smallestPercent`.
inline bool ViewFits(int roomW, int neededW, int smallestPercent) {
    return static_cast<long long>(roomW) * 100 >= static_cast<long long>(neededW) * smallestPercent;
}

}  // namespace spikebuster::core
