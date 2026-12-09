#include "hdr_fix.h"

#include <algorithm>
#include <cmath>

namespace spikebuster::core {

namespace {
constexpr double kM1 = 0.1593017578125, kM2 = 78.84375, kC1 = 0.8359375, kC2 = 18.8515625, kC3 = 18.6875;
}

double PqFromNits(double nits) {
    const double y = std::pow(std::clamp(nits / 10000.0, 0.0, 1.0), kM1);
    return std::pow((kC1 + kC2 * y) / (1.0 + kC3 * y), kM2);
}

double NitsFromPq(double signal) {
    const double p = std::pow(std::clamp(signal, 0.0, 1.0), 1.0 / kM2);
    return 10000.0 * std::pow(std::max(p - kC1, 0.0) / (kC2 - kC3 * p), 1.0 / kM1);
}

double SrgbEncode(double linear) {
    linear = std::clamp(linear, 0.0, 1.0);
    return linear <= 0.0031308 ? linear * 12.92 : 1.055 * std::pow(linear, 1.0 / 2.4) - 0.055;
}

// BT.709 -> BT.2020 (ITU-R BT.2087), rows give BT.2020 R, G, B.
constexpr double k709To2020[3][3] = {
    {0.627403895934699, 0.329283038377884, 0.043313065687417},
    {0.069097289358232, 0.919540395075459, 0.011362315566309},
    {0.016391438875150, 0.088013307877226, 0.895595253247624},
};

double Bt2390(double nits, double targetNits, double sourceNits) {
    if (nits <= 0) return 0;
    if (targetNits <= 0 || targetNits >= sourceNits) return nits;
    const double sourcePq = PqFromNits(sourceNits);
    const double e1 = PqFromNits(nits) / sourcePq;
    if (e1 >= 1.0) return targetNits;
    const double maxLum = PqFromNits(targetNits) / sourcePq;
    const double ks = std::max(0.0, 1.5 * maxLum - 0.5);
    if (e1 <= ks) return nits;   // Below the knee: unchanged.
    double e2;
    {
        const double t = (e1 - ks) / (1.0 - ks), t2 = t * t, t3 = t2 * t;
        e2 = (2 * t3 - 3 * t2 + 1) * ks + (t3 - 2 * t2 + t) * (1 - ks) + (-2 * t3 + 3 * t2) * maxLum;
    }
    return std::min(NitsFromPq(e2 * sourcePq), targetNits);
}

double HdrFixSourceNits(int gamePeakNits, double gain) {
    const double peak = gamePeakNits > 0 ? std::min<double>(gamePeakNits, kHdrMaxNits) : kHdrMaxNits;
    return std::clamp(peak * gain, 1.0, kHdrMaxNits);
}

bool HdrFixNeedsFit(double sourceNits, double targetNits) { return targetNits >= 100 && sourceNits > targetNits + 0.5; }

HdrFixParams MakeHdrFixParams(const HdrFixSettings& s, double displayPeakNits) {
    HdrFixParams p;
    p.on = s.on;
    if (!s.on) return p;
    p.blackFloor = s.blackFloor;
    p.gain = std::clamp(s.brightnessPct, 50, 200) / 100.0;
    p.sourceNits = HdrFixSourceNits(s.gamePeakNits, p.gain);
    if (s.tonemap) {
        const double peak = s.peakNits > 0 ? s.peakNits : displayPeakNits;
        const double target = peak >= 100 ? std::min(peak, kHdrMaxNits) : 0;
        p.targetNits = HdrFixNeedsFit(p.sourceNits, target) ? target : 0;
    }
    return p;
}

double MaxChannelBt2020(const double rgb[3], bool scrgb) {
    if (!scrgb) return std::max({rgb[0], rgb[1], rgb[2]});
    double m = -1e300;
    for (const auto& row : k709To2020) m = std::max(m, row[0] * rgb[0] + row[1] * rgb[1] + row[2] * rgb[2]);
    return m;
}

void ApplyHdrFix(const HdrFixParams& p, double rgb[3], bool scrgb) {
    if (!p.on) return;
    for (int i = 0; i < 3; ++i) {
        if (p.blackFloor && rgb[i] > 0 && rgb[i] < p.whiteNits) rgb[i] = p.whiteNits * std::pow(SrgbEncode(rgb[i] / p.whiteNits), 2.2);
        rgb[i] *= p.gain;
    }
    if (p.targetNits > 0) {
        const double m = MaxChannelBt2020(rgb, scrgb);
        if (m > 0) {
            const double scale = Bt2390(m, p.targetNits, p.sourceNits) / m;
            for (int i = 0; i < 3; ++i) rgb[i] *= scale;
        }
    }
}

} // namespace spikebuster::core
