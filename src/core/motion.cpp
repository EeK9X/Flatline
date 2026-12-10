#include "core/motion.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <iterator>

namespace spikebuster::core {

const wchar_t* MotionModeName(MotionMode mode) {
    switch (mode) {
    case MotionMode::BlackFrames: return L"Black frames";
    case MotionMode::CrtBeam: return L"CRT beam";
    case MotionMode::Pulsar: return L"Pulsar-style";
    default: return L"Off";
    }
}

bool MotionOffers120(double refreshHz, bool displayHas120) {
    if (!displayHas120 || !(refreshHz > 125.0) || refreshHz > 1000.0) return false;
    const double ratio = refreshHz / 60.0;
    return std::fabs(ratio - std::round(ratio)) >= std::round(ratio) * 0.03;
}

std::vector<MotionRate> MotionRates(MotionMode mode, double refreshHz, bool displayHas120) {
    std::vector<MotionRate> rates;
    if (mode == MotionMode::Off || !(refreshHz >= 110.0) || refreshHz > 1000.0) return rates;
    auto add = [&](double ratio, bool fractional) {
        MotionRate r;
        r.ratio = ratio;
        r.fractional = fractional;
        r.contentMilliHz = static_cast<int>(std::lround(refreshHz / ratio * 1000.0));
        rates.push_back(r);
    };
    auto add120 = [&] {
        if (!MotionOffers120(refreshHz, displayHas120)) return;
        MotionRate r;
        r.ratio = 2.0;
        r.contentMilliHz = 60000;
        r.displayHz = kMotion120Hz;
        rates.push_back(r);
    };
    if (mode == MotionMode::Pulsar) { add(2.0, false); add120(); return rates; }
    for (int n = 2; n <= kMotionMaxRatio && refreshHz / n >= kMotionMinFlickerHz - 0.5; ++n) add(n, false);
    // 1.58: no rate with a fraction of a refresh per frame (60 fps at 144 Hz was
    // 2.4). Even with perfect timing the light of each scanline then swings
    // below the strobe's own rate (measured in tests/refresh_sim_tests.cpp), so
    // 60 fps games get two whole refreshes at 120 Hz instead (add120).
    add120();
    return rates;
}

MotionRate PickMotionRate(MotionMode mode, double refreshHz, int contentFps, int displayHz, bool displayHas120) {
    const auto rates = MotionRates(mode, refreshHz, displayHas120);
    if (rates.empty()) return {};
    if (displayHz == kMotion120Hz)
        for (const auto& r : rates) if (r.displayHz == kMotion120Hz) return r;
    if (contentFps <= 0) return rates.front();
    // The nearest rate offered. One of the display's own rates wins a tie; the
    // 120 Hz entry is taken when it is nearer (a 60 fps choice saved for the
    // 2.4-refresh rate that 1.58 no longer offers, or on another display).
    auto distance = [&](const MotionRate& r) { return std::abs(r.contentMilliHz - contentFps * 1000); };
    const MotionRate* best = nullptr;
    for (const auto& r : rates)
        if (r.displayHz == 0 && (!best || distance(r) < distance(*best))) best = &r;
    for (const auto& r : rates)
        if (r.displayHz != 0 && (!best || distance(r) < distance(*best))) best = &r;
    return *best;
}

bool MotionAutoFits60(double gameFps) { return gameFps >= 50.0 && gameFps <= 64.0; }

namespace {
std::wstring Number(double value) {
    wchar_t text[32]{};
    if (std::fabs(value - std::round(value)) < 0.05) std::swprintf(text, 32, L"%d", static_cast<int>(std::lround(value)));
    else std::swprintf(text, 32, L"%.1f", value);
    return text;
}
} // namespace

std::wstring MotionRateLabel(MotionMode mode, const MotionRate& rate) {
    if (rate.contentMilliHz <= 0) return L"";
    const std::wstring fps = Number(rate.contentMilliHz / 1000.0) + L" fps";
    if (rate.displayHz > 0) return (mode == MotionMode::Pulsar ? L"Up to " + fps : fps) + L" · display at " + std::to_wstring(rate.displayHz) + L" Hz";
    if (mode == MotionMode::Pulsar) return L"Up to " + fps;
    return fps + L" · " + Number(rate.ratio) + L" refreshes each";
}

double MotionRatio(double refreshHz, double contentHz, bool integerOnly) {
    if (!(refreshHz > 0) || !(contentHz > 0)) return 2.0;
    double ratio = refreshHz / contentHz;
    const double whole = std::round(ratio);
    if (integerOnly || std::fabs(ratio - whole) < whole * 0.03) ratio = whole;
    return std::clamp(ratio, 2.0, static_cast<double>(kMotionMaxRatio));
}

double MotionMinGain(MotionMode mode, double ratio) {
    if (mode == MotionMode::CrtBeam) return 0.3;
    return 1.0 / std::max(1.0, ratio);
}

double MotionDefaultGain(MotionMode mode, double ratio, bool hdr) {
    if (hdr) return 1.0;                         // Headroom above the game's white: as bright as without it, still sharp.
    if (mode == MotionMode::CrtBeam) return ratio < 3.0 ? 0.5 : 0.7;   // Blur Busters: ~0.5 at 120 Hz, ~0.7 at 240 Hz and up.
    return MotionMinGain(mode, ratio);           // Pure black frames.
}

int SubframeSchedule::NextFrame(double& firstWindowStart) {
    const double periodStart = static_cast<double>(frame) * ratio;
    const double periodEnd = periodStart + ratio;
    int count = 0;
    firstWindowStart = static_cast<double>(nextSubframe) - periodStart;
    while (static_cast<double>(nextSubframe + 1) <= periodEnd + 1e-6) { ++nextSubframe; ++count; }
    ++frame;
    // Keep the numbers small: shift both by whole periods once the pair repeats.
    if (frame > 100000 && std::fabs(ratio - std::round(ratio)) < 1e-9) {
        const int64_t whole = static_cast<int64_t>(std::llround(ratio));
        nextSubframe -= frame * whole;
        frame = 0;
    }
    return count;
}

double PulsarBoost(double frameMs, double refreshHz, double maxBoost) {
    if (!(frameMs > 0) || !(refreshHz > 0)) return 1.0;
    const double steady = 2000.0 / refreshHz;
    return std::clamp(frameMs / steady, 1.0, std::max(1.0, maxBoost));
}

double PulsarHold(double frameMs, double refreshHz, double average) {
    if (!(frameMs > 0) || !(refreshHz > 0) || !(average > 0)) return 0.0;
    const double period = 1000.0 / refreshHz;
    if (frameMs <= period * 1.05) return 0.0;
    const double hold = (average * frameMs - period) / (frameMs - period);
    return hold < 0.02 ? 0.0 : std::min(hold, average);
}

void PulsarCadence::Reset(double twoRefreshTime, double oneSecond) {
    twoRefreshes = twoRefreshTime;
    minPeriod = twoRefreshTime * 0.997;
    second = oneSecond > 0 ? oneSecond : 1;
    maxPeriod = std::max(minPeriod, second / 50.0);
    period = minPeriod;
    workPeak = 0;
    slack = 0;
}

bool PulsarCadence::Update(double interval, double lateBy, double waits, double releaseWait, double work) {
    if (!(period > 0) || !(interval > 0)) return false;
    if (work > 0) workPeak = std::max(work, workPeak * 0.99 + work * 0.01);
    // Late: the frame came after its lit refresh was due. At two refreshes the
    // V-SYNC queue sets the pace (frames wait in the present), so a frame counts
    // as late only when the rate fell below that.
    if (lateBy > 0 && interval > twoRefreshes * 1.03) {
        slack = 0;
        // Flatline let the game go too late (without its own wait it was in time): no change.
        if (lateBy <= releaseWait) return false;
        period = std::min(maxPeriod, std::clamp(period + lateBy * 1.5, period * 1.01, period * 1.15));
        return true;
    }
    if (interval - waits < period * 0.8) {
        slack += interval;
        if (slack >= 2.0 * second) period = std::max(minPeriod, period * 0.998);
    } else {
        slack = 0;
    }
    return false;
}

double PulsarCadence::Lead() const {
    if (!(workPeak > 0)) return period;
    return std::clamp(workPeak * 1.3 + second * 0.001, second * 0.0015, period);
}

void MotionPauseGuard::Reset(double oneSecond) {
    *this = MotionPauseGuard{};
    m_second = oneSecond > 0 ? oneSecond : 1;
}

double MotionPauseGuard::ResumeAfter() const {
    static constexpr double kWait[3]{3.0, 10.0, 30.0};
    return kWait[std::clamp(m_level, 0, 2)] * m_second;
}

MotionPauseGuard::Change MotionPauseGuard::Update(double now, double interval, double lateLimit, double keepLimit, bool sustained) {
    // A stall: start the counts over, and wait the full time again when paused.
    if (interval > 0.25 * m_second) {
        m_lateCount = 0;
        m_recentCount = 0;
        m_recentNext = 0;
        m_recentSum = 0;
        m_goodSince = -1;
        return Change::None;
    }
    if (paused) {
        if (interval > 0 && interval <= keepLimit) { if (m_goodSince < 0) m_goodSince = now; }
        else m_goodSince = -1;
        if (m_goodSince >= 0 && now - m_goodSince >= ResumeAfter() && now - m_pausedAt >= ResumeAfter()) {
            paused = false;
            m_resumedAt = now;
            m_lateCount = 0;
            m_recentCount = 0;
            m_recentNext = 0;
            m_recentSum = 0;
            return Change::Resumed;
        }
        return Change::None;
    }
    if (!(interval > 0)) return Change::None;
    // 60 s since the last resume without a pause: back to the short wait.
    if (m_level > 0 && m_resumedAt >= 0 && now - m_resumedAt >= 60.0 * m_second) m_level = 0;
    bool pause = false;
    if (interval > lateLimit) {
        ++late;
        if (!sustained) {
            m_lateTimes[0] = m_lateTimes[1];
            m_lateTimes[1] = m_lateTimes[2];
            m_lateTimes[2] = now;
            m_lateCount = std::min(m_lateCount + 1, 3);
            pause = m_lateCount >= 3 && now - m_lateTimes[0] < 2.0 * m_second;
        }
    }
    if (sustained) {
        constexpr int n = static_cast<int>(sizeof(m_recent) / sizeof(m_recent[0]));
        if (m_recentCount == n) m_recentSum -= m_recent[m_recentNext];
        else ++m_recentCount;
        m_recent[m_recentNext] = interval;
        m_recentSum += interval;
        m_recentNext = (m_recentNext + 1) % n;
        pause = m_recentCount == n && m_recentSum > n * lateLimit;
    }
    if (!pause) return Change::None;
    if (m_resumedAt >= 0 && now - m_resumedAt < 30.0 * m_second) m_level = std::min(m_level + 1, 2);
    paused = true;
    ++pauses;
    m_pausedAt = now;
    m_goodSince = -1;
    return Change::Paused;
}

namespace {
double Overlap(double a0, double a1, double b0, double b1) { return std::max(0.0, std::min(a1, b1) - std::max(a0, b0)); }
} // namespace

double BeamLight(double n0, double n1, double n2, double tube, double ratio, double gain, double windowStart) {
    const double k = ratio * gain;
    const double s = tube * ratio;
    const double a = windowStart, b = windowStart + 1.0;
    return Overlap(s, s + n0 * k, a, b) + Overlap(s - ratio, s - ratio + n1 * k, a, b) + Overlap(s - 2 * ratio, s - 2 * ratio + n2 * k, a, b);
}

CrtScan CrtScanFromInt(int value) {
    if (value == static_cast<int>(CrtScan::Global)) return CrtScan::Global;
    if (value == static_cast<int>(CrtScan::Sharp)) return CrtScan::Sharp;
    return CrtScan::Rolling;
}

int MotionShaderScan(MotionMode mode, CrtScan scan) {
    if (mode != MotionMode::CrtBeam) return 0;
    if (scan == CrtScan::Global) return kShaderScanKeepColors;
    return kShaderScanKeepColors + kShaderScanRolling + (scan == CrtScan::Sharp ? kShaderScanSharp : 0);
}

double SharpenStart(double start) {
    const double whole = std::floor(start);
    const double q = start - whole;
    const double q8 = std::pow(q, 8.0), r8 = std::pow(1.0 - q, 8.0);
    return whole + q8 / (q8 + r8);
}

void BeamLightRgb(const double n0[3], const double n1[3], const double n2[3], double tube, double ratio, double gain,
                  double windowStart, int shaderScan, double out[3], double phase) {
    const double k = ratio * gain;
    const double s = (shaderScan & kShaderScanRolling) ? tube * ratio : 0.0;
    const double a = windowStart, b = windowStart + 1.0;
    const double* frames[3]{n0, n1, n2};
    for (int c = 0; c < 3; ++c) out[c] = 0;
    for (int f = 0; f < 3; ++f) {
        // Sharpened on the refresh grid, which is offset from the frame's start at fractional ratios.
        const double grid = a - std::floor(a);
        const double raw = s - f * ratio;
        const double start = ((shaderScan & kShaderScanSharp) ? SharpenStart(raw - grid) + grid : raw) + phase;
        if (shaderScan & kShaderScanKeepColors) {
            // Every channel follows the brightest one's timing, at its own share.
            const double m = std::max({frames[f][0], frames[f][1], frames[f][2]}) * k;
            if (m <= 0) continue;
            const double share = Overlap(start, start + m, a, b) / m;
            for (int c = 0; c < 3; ++c) out[c] += frames[f][c] * k * share;
        } else {
            for (int c = 0; c < 3; ++c) out[c] += Overlap(start, start + frames[f][c] * k, a, b);
        }
    }
}

double MotionDecode(double encoded, double gamma) { return std::pow(std::clamp(encoded, 0.0, 1.0), gamma); }
double MotionEncode(double linear, double gamma) { return std::pow(std::clamp(linear, 0.0, 1.0), 1.0 / gamma); }

void SubframeMerger::Reset() { *this = SubframeMerger{}; }

void SubframeMerger::AddStarts(const std::vector<int64_t>& qpcs) {
    for (int64_t q : qpcs) {
        if (!m_starts.empty() && q <= m_starts.back()) continue;
        m_starts.push_back(q);
    }
    while (m_starts.size() > 4096) m_starts.pop_front();
}

bool SubframeMerger::Process(FrameRecord& frame, uint64_t qpcFrequency) {
    const auto qpc = static_cast<int64_t>(frame.presentQpc);
    // A start at or before this present, with no present of the swap chain since: this is that game frame.
    bool isStart = false;
    while (!m_starts.empty() && m_starts.front() <= qpc) { m_starts.pop_front(); isStart = true; }
    if (isStart && (!m_active || m_swapChain == frame.swapChain || m_swapChain == 0)) {
        const double previousAdded = m_addedDisplayMs;
        if (m_active && m_lastStartQpc > 0 && qpcFrequency) {
            frame.msBetweenPresents = static_cast<float>(static_cast<double>(qpc - m_lastStartQpc) * 1000.0 / static_cast<double>(qpcFrequency));
            if (frame.msBetweenDisplayChange > 0) frame.msBetweenDisplayChange = static_cast<float>(frame.msBetweenDisplayChange + previousAdded);
        }
        frame.msGpuBusy = static_cast<float>(frame.msGpuBusy + m_addedGpuMs);
        m_active = true;
        m_swapChain = frame.swapChain;
        m_lastStartQpc = qpc;
        m_addedDisplayMs = 0;
        m_addedGpuMs = 0;
        return true;
    }
    if (!m_active || frame.swapChain != m_swapChain) return true;   // Not ours, or motion clarity not running.
    // An added refresh: its display time belongs to the game frame before it.
    if (frame.msBetweenDisplayChange > 0) m_addedDisplayMs += frame.msBetweenDisplayChange;
    m_addedGpuMs += frame.msGpuBusy;
    // A long gap with no new start: motion clarity stopped (or the game paused it). Let frames through again.
    if (qpcFrequency && m_lastStartQpc > 0 && static_cast<double>(qpc - m_lastStartQpc) > static_cast<double>(qpcFrequency) * 0.25) {
        m_active = false;
        m_lastStartQpc = 0;
        m_addedDisplayMs = 0;
        m_addedGpuMs = 0;
        return true;
    }
    return false;
}

std::vector<int64_t> ReadMotionStarts(const PacerBlock& block, uint32_t& seen) {
    const uint32_t count = block.motionStartCount;
    std::vector<int64_t> out;
    if (count == seen) return out;
    uint32_t first = seen;
    if (count - first > kMotionStartRing || count < first) first = count - std::min<uint32_t>(count, kMotionStartRing);
    for (uint32_t i = first; i != count; ++i) out.push_back(block.motionStartQpc[i % kMotionStartRing]);
    seen = count;
    return out;
}

// ---------------------------------------------------------------------------
// LCD image-retention guard (1.34)
// ---------------------------------------------------------------------------

LcdSaverStyle LcdSaverFor(double ratio) {
    const double whole = std::round(ratio);
    if (std::fabs(ratio - whole) > 0.03 || whole < 2) return LcdSaverStyle::Off;
    const int n = static_cast<int>(whole);
    if (n % 2) return LcdSaverStyle::Off;
    return n == 2 ? LcdSaverStyle::Sudden : LcdSaverStyle::Gradual;
}

double LcdSaverPhase(LcdSaverStyle style, double now, double second) {
    if (style == LcdSaverStyle::Off || second <= 0) return 0;
    const double t = now / second;
    auto smooth = [](double x) { x = std::clamp(x, 0.0, 1.0); return x * x * (3 - 2 * x); };
    if (style == LcdSaverStyle::Sudden) {
        // 5 s held, then 0.5 s sliding, alternately toward 1 and back to 0.
        constexpr double kHold = 5.0, kSlide = 0.5, kStep = kHold + kSlide;
        const double cycle = std::fmod(t, 2 * kStep);
        if (cycle < kHold) return 0;
        if (cycle < kStep) return smooth((cycle - kHold) / kSlide);
        if (cycle < kStep + kHold) return 1;
        return 1 - smooth((cycle - kStep - kHold) / kSlide);
    }
    // Gradual: 500 s from 0 to 1, 500 s back.
    constexpr double kHalf = 500.0;
    const double cycle = std::fmod(t, 2 * kHalf);
    return cycle < kHalf ? cycle / kHalf : 2 - cycle / kHalf;
}

// ---------------------------------------------------------------------------
// Shorter present queue (1.33)
// ---------------------------------------------------------------------------

void MotionQueueDepth::Update(double work, bool late, double now, double second) {
    if (work > 0 && work < second) workPeak = std::max(work, workPeak * 0.995);   // Halves in about 140 frames.
    if (late) {
        extra = std::min(kMaxExtra, extra + 1);
        cleanSince = now;
    } else if (cleanSince < 0) {
        cleanSince = now;
    } else if (extra > 0 && now - cleanSince >= 20.0 * second) {
        --extra;
        cleanSince = now;
    }
}

int MotionQueueDepth::Keep(int count, double refresh, double second) const {
    if (refresh <= 0) return count + kMaxExtra;
    const double margin = 0.002 * second;
    const int forWork = static_cast<int>(std::ceil((workPeak + margin) / refresh - 1e-9));
    return std::max(std::max(count, 1), forWork) + extra;
}

double MotionQueueDepth::ReleaseAt(double shownAt, int queued, int count, double refresh, double now, double period, double second) const {
    if (refresh <= 0 || queued < 0 || queued > 16 || shownAt > now || now - shownAt > 0.1 * second) return 0;
    const int keep = Keep(count, refresh, second);
    if (queued <= keep) return 0;
    // Present (newest - keep) starts showing (queued - keep) refreshes after the one on screen.
    const double at = shownAt + (queued - keep) * refresh + 0.0002 * second;
    if (at <= now || at > now + period) return 0;
    return at;
}

// ---------------------------------------------------------------------------
// Bright-scene guard (1.33)
// ---------------------------------------------------------------------------

double AblBinUpper(int bin) {
    if (bin >= kAblBins - 1) return 1e30;
    return std::pow(2.0, (bin - (kAblBins - 2)) / 2.0);   // Half-stop bins up to the peak (bin 14 ends at 1).
}

double AblBudgetNits(double maxFullFrameNits, double peakNits) {
    double budget = maxFullFrameNits >= 80.0 ? maxFullFrameNits : kAblDefaultBudgetNits;
    if (peakNits > 0) budget = std::min(budget, peakNits);
    return budget;
}

namespace {
double AblSamples(const float* bins) {
    double n = 0;
    for (int b = 0; b < kAblBins; ++b) n += std::max(0.0f, bins[2 * b]);
    return n;
}
} // namespace

double AblDemand(const float* bins, double ceiling) {
    const double n = AblSamples(bins);
    if (n <= 0) return 0;
    double light = 0;
    for (int b = 0; b < kAblBins; ++b) {
        const double count = std::max(0.0f, bins[2 * b]);
        const double sum = std::max(0.0f, bins[2 * b + 1]);
        const double lower = b == 0 ? 0.0 : AblBinUpper(b - 1);
        const double upper = AblBinUpper(b);
        if (upper <= ceiling) light += sum;
        else if (lower >= ceiling) light += count * ceiling;
        else light += std::min(sum, count * ceiling);
    }
    return light / n;
}

double AblGameAverage(const float* bins, double lightPerFrame) {
    const double n = AblSamples(bins);
    if (n <= 0 || lightPerFrame <= 0) return 0;
    double sum = 0;
    for (int b = 0; b < kAblBins; ++b) sum += std::max(0.0f, bins[2 * b + 1]);
    return sum / n / lightPerFrame;
}

namespace {
// The lit refresh may average this much (fraction of peak).
double AblAllowed(const float* bins, double peakNits, double budgetNits, double lightPerFrame) {
    if (peakNits <= 0) return 1.0;
    return std::max(budgetNits / peakNits, AblGameAverage(bins, lightPerFrame));
}
} // namespace

double AblTargetCeiling(const float* bins, double peakNits, double budgetNits, double lightPerFrame) {
    const double allowed = AblAllowed(bins, peakNits, budgetNits, lightPerFrame);
    if (AblDemand(bins, 1.0) <= allowed) return 1.0;
    // Demand rises with the ceiling; at ceiling = allowed it can't exceed allowed.
    double lo = std::clamp(allowed, 0.01, 1.0), hi = 1.0;
    for (int i = 0; i < 30; ++i) {
        const double mid = (lo + hi) / 2;
        if (AblDemand(bins, mid) <= allowed) lo = mid; else hi = mid;
    }
    return lo;
}

double AblTargetScale(const float* bins, double peakNits, double budgetNits, double lightPerFrame) {
    const double allowed = AblAllowed(bins, peakNits, budgetNits, lightPerFrame);
    const double n = AblSamples(bins);
    if (n <= 0) return 1.0;
    // Light of the lit refresh with every sample scaled by s, capped at the peak.
    auto demand = [&](double s) {
        double light = 0;
        for (int b = 0; b < kAblBins; ++b) {
            const double count = std::max(0.0f, bins[2 * b]);
            light += std::min<double>(std::max(0.0f, bins[2 * b + 1]) * s, count);
        }
        return light / n;
    };
    if (demand(1.0) <= allowed) return 1.0;
    double lo = 0.05, hi = 1.0;
    for (int i = 0; i < 30; ++i) {
        const double mid = (lo + hi) / 2;
        if (demand(mid) <= allowed) lo = mid; else hi = mid;
    }
    return lo;
}

double AblSmoother::Update(double target) {
    target = std::clamp(target, 0.01, 1.0);
    value += (target - value) * (target < value ? 0.5 : 0.03);
    if (std::fabs(target - value) < 1e-4) value = target;
    return value;
}

} // namespace spikebuster::core
