#include "core/tear_hide.h"

#include <algorithm>
#include <bit>
#include <cmath>

namespace spikebuster::core {

double RefreshGrid::At(double time) const { return period > 0 ? anchor + std::round((time - anchor) / period) * period : time; }
double RefreshGrid::AtOrAfter(double time) const { return period > 0 ? anchor + std::ceil((time - anchor) / period) * period : time; }
double RefreshGrid::AtOrBefore(double time) const { return period > 0 ? anchor + std::floor((time - anchor) / period) * period : time; }

void RefreshPhase::Reset(double period, int shownLines, int allLines) {
    *this = RefreshPhase{};
    if (!(period > 0) || shownLines <= 0 || allLines < shownLines) return;
    m_period = m_nominal = period;
    m_shown = shownLines;
    m_all = allLines;
}

void RefreshPhase::Add(double now, int line) {
    if (m_period <= 0 || line < 0 || line >= m_shown) return;
    const double blank = now + static_cast<double>(m_shown - line) / m_all * m_period;   // This refresh's blank starts then.
    if (!m_readings++) { m_anchor = blank; return; }
    const double expected = Grid().At(blank);
    const bool off = std::fabs(blank - expected) > kTolerance * m_period;
    m_off = m_off << 1 | (off ? 1u : 0u);
    // One odd reading (a thread held up between its two clock readings) moves nothing. Two in a row: the refresh moved.
    if (!off) {
        const double refreshes = std::max(1.0, std::round((expected - m_anchor) / m_period));
        m_anchor = expected + (blank - expected) * 0.25;
        m_period = std::clamp(m_period + 0.05 * (blank - expected) / refreshes, m_nominal * 0.995, m_nominal * 1.005);
    }
    else if (m_off & 2u) m_anchor = blank;
    if (m_readings <= kLook) return;
    const int recent = std::popcount(m_off & 0xFFFFu);
    if (recent >= 4) m_verdict = Verdict::Varies;
    else if (!(m_off & 0xFFFFFFu)) m_verdict = Verdict::Steady;
    else if (m_verdict == Verdict::Looking && recent <= 1) m_verdict = Verdict::Steady;
}

int RefreshShare(double refreshHz, double capFps) {
    if (!(refreshHz > 0) || !(capFps > 0)) return 1;
    constexpr double kSlack = 1.03, kLowestFps = 20;
    int share = std::max(1, static_cast<int>(std::ceil(refreshHz / (capFps * kSlack))));
    while (share > 1 && refreshHz / share < kLowestFps) --share;
    return share;
}

double TearHideCap(double capFps, double recommendedFps) { return recommendedFps > 0 && capFps >= recommendedFps ? 0 : capFps; }

TearHider::TearHider(int64_t ticksPerSecond) : m_tps(ticksPerSecond > 0 ? static_cast<double>(ticksPerSecond) : 1.0) { Reset(); }

void TearHider::Reset() {
    const double tps = m_tps;
    const double call = m_call;
    const uint64_t repeats = m_repeats, drains = m_drains;
    m_grid = {};
    m_way = TearHideWay::Off;
    m_share = 1;
    m_lead.Reset(tps / 1000);
    m_call = call;
    m_before = m_target = m_landed = 0;
    m_gpuDone = m_skip = false;
    m_behind = m_usual = 0;
    m_behindSince = m_ignoreUntil = m_drainedAt = 0;
    m_wait = kFirstWaitS;
    m_repeats = repeats;
    m_drains = drains;
}

double TearHider::Before(TearHideWay way, double trim, double blank) const {
    if (way == TearHideWay::WholeFrames) return std::min(m_lead.lead, m_grid.period * PresentLead::kMaxShare);
    // A little into the blank, so neither an early nor a late swap shows at once.
    return std::min(m_call, m_grid.period * 0.25) - (trim + blank * 0.25) * m_grid.period;
}

int64_t TearHider::Slot(int64_t now, const RefreshGrid& grid, int share, TearHideWay way, double trim, double blank) {
    if (!(grid.period > 0) || way == TearHideWay::Off) return now;
    if (way != m_way || share != m_share || std::fabs(grid.period - m_grid.period) > 0.001 * grid.period) {
        Reset();   // Another way, rate or display.
        m_way = way;
        m_share = std::max(1, share);
    }
    m_grid = grid;
    m_before = Before(way, trim, blank);
    const double t = static_cast<double>(now);
    const double first = grid.AtOrAfter(t + m_before);   // The first refresh this frame can wait for.
    if (m_target <= 0) m_target = first;
    else {
        double next = grid.At(m_target + m_share * grid.period);
        if (way == TearHideWay::WholeFrames) next = std::max(next, grid.At(m_landed + grid.period));   // Two frames never meet at one refresh.
        if (m_skip) next = grid.At(next + grid.period);
        if (t - next > grid.period) next = way == TearHideWay::WholeFrames ? first : grid.AtOrBefore(t + m_before);   // A stall: start again from here.
        m_target = next;
    }
    m_skip = false;
    return static_cast<int64_t>(std::llround(m_target - m_before));
}

void TearHider::Handed(int64_t at, bool gpuDone) {
    m_gpuDone = gpuDone;
    if (m_target <= 0) return;
    const double t = static_cast<double>(at);
    if (m_way == TearHideWay::WholeFrames) m_landed = std::max(m_target, m_grid.AtOrAfter(t + kLastMomentMs * m_tps / 1000));
    else m_landed = m_target;
}

void TearHider::CallTook(double ticks) {
    if (ticks < 0 || ticks > m_tps * 0.004) return;   // Held up: says nothing about the next one.
    m_call = m_call > 0 ? m_call * 0.95 + ticks * 0.05 : ticks;
}

void TearHider::Shown(int behind, int64_t nowTicks) {
    if (m_way != TearHideWay::WholeFrames || m_grid.period <= 0) return;
    const double now = static_cast<double>(nowTicks);
    if (now < m_ignoreUntil) return;   // Frames from before the line was emptied.
    if (behind < m_usual) m_usual = std::max(0, behind);
    behind = std::max(0, behind - m_usual);
    if (behind > m_behind) {
        ++m_repeats;
        if (m_gpuDone) m_lead.Landed(true, m_grid.period);   // It was ready, so it was handed over too late for this display.
    } else if (!behind) {
        m_lead.Landed(false);
    }
    m_behind = behind;
    if (!behind) {
        m_behindSince = 0;
        if (m_drainedAt > 0 && now - m_drainedAt > 60 * m_tps) { m_wait = kFirstWaitS; m_drainedAt = 0; }
        return;
    }
    if (m_behindSince <= 0) {
        m_behindSince = now;
        // Emptied for nothing: the GPU still needs the extra refresh. Look again later and later.
        if (m_drainedAt > 0 && now - m_drainedAt < 10 * m_tps) m_wait = std::min(m_wait * 2, kLongestWaitS);
    }
    const bool cameBack = m_drainedAt > 0 && m_behindSince - m_ignoreUntil < 4 * m_grid.period * m_share;   // With the first frames after it was emptied.
    if (behind == 1 && !m_usual && m_gpuDone && cameBack && now - m_behindSince >= m_wait * m_tps) {
        m_usual = 1;   // The GPU is in time and it came back at once: the compositor's refresh, not a waiting frame.
        m_behind = 0;
        m_behindSince = 0;
        return;
    }
    // One frame may wait. Two never: that only adds lag.
    if (behind >= 2 || now - m_behindSince >= m_wait * m_tps) {
        m_skip = true;
        ++m_drains;
        if (behind < 2) m_drainedAt = now;
        m_behindSince = 0;
        m_ignoreUntil = now + 4 * m_grid.period * m_share;
    }
}

int64_t TearHider::NextSlot() const {
    if (m_target <= 0) return 0;
    double next = m_grid.At(m_target + m_share * m_grid.period);
    if (m_way == TearHideWay::WholeFrames) next = std::max(next, m_grid.At(m_landed + m_grid.period));
    if (m_skip) next += m_grid.period;
    return static_cast<int64_t>(std::llround(next - m_before));
}

const wchar_t* TearHideText(TearHideBlock block, TearHideState state, bool running, bool oldDll) {
    if (!running) return L"No tearing, with less lag than V-Sync, on screens without G-SYNC or FreeSync. Turn V-Sync off in the game.";
    if (oldDll) return L"Restart the game to hide tearing.";
    switch (block) {
    case TearHideBlock::MotionClarity: return L"Not needed: motion clarity doesn't tear.";
    case TearHideBlock::NvidiaPacing: return L"Doesn't work with NVIDIA pacing. Pick Smooth or Low latency.";
    case TearHideBlock::FrameGeneration: return L"Doesn't work with frame generation.";
    case TearHideBlock::LoadCap: return L"Doesn't work with Lower the cap in heavy scenes.";
    case TearHideBlock::None: break;
    }
    switch (state) {
    case TearHideState::Off: return L"Starts with the next frame.";
    case TearHideState::Checking: return L"Checking the screen's refresh rate.";
    case TearHideState::WholeFrames: return L"Working: the screen only gets whole frames.";
    case TearHideState::TearLine: return L"Working: tears are kept off the screen. Some can show when the GPU is maxed out.";
    case TearHideState::Varies: return L"Not needed: G-SYNC or FreeSync already prevents tearing here.";
    case TearHideState::NoDisplay: return L"Windows doesn't report this screen's timing, so tearing can't be hidden.";
    }
    return L"";
}

const wchar_t* TearHideStateName(TearHideState state) {
    switch (state) {
    case TearHideState::Off: return L"off";
    case TearHideState::Checking: return L"checking the display";
    case TearHideState::WholeFrames: return L"whole frames";
    case TearHideState::TearLine: return L"tear line";
    case TearHideState::Varies: return L"left alone, the refresh rate follows the game";
    case TearHideState::NoDisplay: return L"no display timing from Windows";
    }
    return L"unknown";
}

} // namespace spikebuster::core
