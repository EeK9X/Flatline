#include "core/motion_capture_check.h"

#include <algorithm>
#include <cmath>
#include <sstream>

namespace spikebuster::core {

std::vector<CaptureLine> ParseCaptureLog(const std::string& text) {
    std::vector<CaptureLine> lines;
    std::istringstream in(text);
    std::string row;
    while (std::getline(in, row)) {
        std::istringstream fields(row);
        CaptureLine line;
        int newCycle = 0, latched = 0, hold = 0;
        if (!(fields >> line.picture >> line.windowStart >> newCycle >> latched >> hold >> line.missed >> line.saved)) continue;
        fields >> line.wakeMs;
        line.newCycle = newCycle != 0;
        line.latched = latched != 0;
        line.hold = hold != 0;
        lines.push_back(line);
    }
    return lines;
}

CadenceCheck CheckCadence(const std::vector<CaptureLine>& lines, int ratio) {
    CadenceCheck check;
    int step = 0;           // Pictures of the running cycle seen so far; 0: no cycle is running.
    bool resync = true;     // After a held picture (or at the log's start): wait for the next cycle start.
    double start = 0;
    bool late = false;
    auto fault = [&](const CaptureLine& line) {
        ++check.broken;
        if (check.firstBroken < 0) check.firstBroken = line.picture;
        step = 0;
        resync = true;      // One fault, not one per picture after it.
    };
    for (const auto& line : lines) {
        ++check.pictures;
        check.missed += line.missed;
        if (line.hold) {
            // Whatever was running ended in an evenly lit picture.
            ++check.held;
            step = 0;
            resync = true;
            continue;
        }
        if (line.newCycle) {
            const bool unfinished = step > 0;
            step = 1;
            start = line.windowStart;
            late = !line.latched;
            resync = false;
            if (unfinished) { fault(line); step = 1; resync = false; }
        } else if (step == 0) {
            if (!resync) fault(line);   // A strobed picture outside any cycle.
            continue;
        } else if (std::fabs(line.windowStart - (start + step)) > 1e-3) {
            fault(line);                // Out of order.
            continue;
        } else {
            ++step;
        }
        if (step == ratio) {
            ++check.cycles;
            if (late) ++check.lateCycles;
            step = 0;
        }
    }
    return check;
}

double RowLightSpread(const std::vector<std::vector<double>>& pictures) {
    if (pictures.empty() || pictures[0].empty()) return -1;
    const size_t rows = pictures[0].size();
    std::vector<double> sum(rows, 0.0);
    for (const auto& picture : pictures) {
        if (picture.size() != rows) return -1;
        for (size_t r = 0; r < rows; ++r) sum[r] += picture[r];
    }
    const auto [low, high] = std::minmax_element(sum.begin(), sum.end());
    double mean = 0;
    for (double v : sum) mean += v;
    mean /= static_cast<double>(rows);
    if (mean <= 1e-6) return -1;
    return (*high - *low) / mean;
}

} // namespace spikebuster::core
