// Dashed lines from whole-pixel bars, so every dash is the same: Windows' dashed pens
// round each one on its own and cut the last one short (fixed in 2.01).
#pragma once

#include <algorithm>
#include <utility>
#include <vector>

namespace spikebuster::core {

// The dashes from `left` up to `right`, as {left, right}. Only the last can be shorter, where the line ends inside it.
inline std::vector<std::pair<int, int>> DashBars(int left, int right, int dash, int gap) {
    std::vector<std::pair<int, int>> bars;
    for (int x = left; x < right; x += dash + gap) bars.emplace_back(x, std::min(x + dash, right));
    return bars;
}

// The width of a sample line of `count` whole dashes.
constexpr int DashedWidth(int count, int dash, int gap) { return count * dash + (count - 1) * gap; }

// The widest sample line of whole dashes that fits in `width`, two dashes at least.
constexpr int WholeDashesWidth(int width, int dash, int gap) { return DashedWidth(std::max(2, (width + gap) / (dash + gap)), dash, gap); }

}  // namespace spikebuster::core
