#include "core/sdr_hdr.h"

#include <algorithm>
#include <cmath>

namespace spikebuster::core {

double SdrDecode(double v, bool srgb) {
    v = std::clamp(v, 0.0, 1.0);
    if (!srgb) return std::pow(v, 2.2);
    return v <= 0.04045 ? v / 12.92 : std::pow((v + 0.055) / 1.055, 2.4);
}

double SdrHdrExpand(double y, double paperNits, double peakNits, double amount) {
    y = std::clamp(y, 0.0, 1.0);
    const double base = y * paperNits;
    if (peakNits <= paperNits || y <= kSdrHdrKnee || amount <= 0) return base;
    const double t = (y - kSdrHdrKnee) / (1.0 - kSdrHdrKnee);
    return base + std::min(amount, 1.0) * (peakNits - paperNits) * std::pow(t, kSdrHdrShoulderPow);
}

double SdrHdrBrightness(const double rgb[3], SdrHdrHighlights highlights) {
    const double luma = 0.2126 * rgb[0] + 0.7152 * rgb[1] + 0.0722 * rgb[2];
    if (highlights != SdrHdrHighlights::BrightColors) return luma;
    const double m = std::max({rgb[0], rgb[1], rgb[2]});
    return m + (luma - m) * (2.0 / 3.0);
}

void SdrHdrColors(double rgb[3], int percent, double limit) {
    if (percent <= kSdrHdrColorsDefault) return;
    static constexpr double kTo2020[3][3]{{0.627404, 0.329283, 0.043313}, {0.069097, 0.919540, 0.011362}, {0.016391, 0.088013, 0.895595}};
    static constexpr double kFrom2020[3][3]{{1.660491, -0.587641, -0.072850}, {-0.124550, 1.132900, -0.008349}, {-0.018151, -0.100579, 1.118730}};
    const auto times = [](const double m[3][3], const double in[3], double out[3]) {
        for (int i = 0; i < 3; ++i) out[i] = m[i][0] * in[0] + m[i][1] * in[1] + m[i][2] * in[2];
    };
    const double luma = 0.2126 * rgb[0] + 0.7152 * rgb[1] + 0.0722 * rgb[2];
    const double top = std::max({limit, rgb[0], rgb[1], rgb[2]}), amount = std::min(percent, kSdrHdrColorsMax) / 100.0;
    double wide[3], pushed[3];
    for (int i = 0; i < 3; ++i) pushed[i] = luma + (rgb[i] - luma) * amount;
    times(kTo2020, pushed, wide);
    for (double& v : wide) v = std::max(v, 0.0);
    const double most = std::max({wide[0], wide[1], wide[2]});
    if (most > top) for (double& v : wide) v *= top / most;
    times(kFrom2020, wide, rgb);
}

double SdrHdrSceneAmount(double meanBase, double meanExtra, double budgetNits) {
    if (budgetNits <= 0 || meanExtra <= 0) return 1.0;
    return std::clamp((budgetNits - meanBase) / meanExtra, 0.0, 1.0);
}

double SdrHdrSmooth(double previous, double target) {
    const double rate = target < previous ? 0.25 : 0.05;
    return previous + (target - previous) * rate;
}

double SdrHdrBudgetNits(bool limit, double fullFrameNits, double paperNits, double peakNits) {
    if (!limit) return 0;
    const double budget = fullFrameNits > 0 ? fullFrameNits : 0.4 * peakNits;
    return std::max(budget, paperNits);
}

int SdrHdrPeakFor(int chosenNits, int displayPeakNits) {
    const int top = std::max(displayPeakNits, kSdrHdrMinPeakNits);
    const int chosen = chosenNits > 0 ? chosenNits : kSdrHdrDefaultPeakNits;
    return std::clamp(chosen, kSdrHdrMinPeakNits, top);
}

} // namespace spikebuster::core
