#include "frame_pacer.h"

#include <algorithm>
#include <cmath>

namespace spikebuster::core {

FramePacer::FramePacer(int64_t ticksPerSecond) : m_tps(ticksPerSecond > 0 ? static_cast<double>(ticksPerSecond) : 1.0) {}

double FramePacer::CatchUpToleranceTicks() const {
    // 0.25 ms, or 2% of the interval when that is longer (low frame rates).
    return std::max(m_tps * 0.00025, m_interval * 0.02);
}

void FramePacer::SetTarget(double fps, bool ramp) {
    if (!(fps > 0)) {
        m_targetFps = 0;
        m_target = 0;
        m_interval = 0;
        m_next = 0;
        return;
    }
    fps = std::clamp(fps, 1.0, 1000.0);
    if (fps == m_targetFps && m_target > 0) return;
    const double target = m_tps / fps;
    const bool wasOff = m_target <= 0;
    m_targetFps = fps;
    m_target = target;
    if (!ramp) {
        m_interval = target;
    } else if (wasOff) {
        // Start from the game's own rate when it runs faster than the cap, so
        // the refresh rate glides down to the cap instead of dropping at once.
        m_interval = (m_observed > 0 && m_observed < target) ? m_observed : target;
    }
    // Ramping on with a running schedule: m_interval keeps its value and moves in Release().
    if (wasOff) m_next = 0;
}

int64_t FramePacer::Deadline(int64_t now) {
    if (m_target <= 0) return now;
    if (m_next <= 0) {
        m_next = static_cast<double>(now);
        return now;
    }
    return static_cast<int64_t>(std::llround(m_next));
}

void FramePacer::Release(int64_t releasedAt) {
    const double t = static_cast<double>(releasedAt);
    if (m_target <= 0) {
        if (m_lastRelease > 0 && releasedAt > m_lastRelease) {
            const double gap = static_cast<double>(releasedAt - m_lastRelease);
            // Ignore pauses (loading, alt-tab) longer than a quarter second.
            if (gap < m_tps * 0.25) m_observed = m_observed > 0 ? m_observed * 0.9 + gap * 0.1 : gap;
        }
        m_lastRelease = releasedAt;
        return;
    }
    m_lastRelease = releasedAt;
    ++m_paced;

    // Ramp: move at most RampStep() of the current interval toward the target.
    if (m_interval <= 0) m_interval = m_target;
    if (m_interval != m_target) {
        const double step = m_interval * RampStep();
        if (std::abs(m_target - m_interval) <= step) m_interval = m_target;
        else m_interval += m_target > m_interval ? step : -step;
    }

    const double scheduled = m_next > 0 ? m_next : t;
    if (t - scheduled > CatchUpToleranceTicks()) {
        // Late frame: restart the schedule from it. No short frames afterward.
        ++m_late;
        m_next = t + m_interval;
    } else {
        // On time (within the tolerance): keep the phase so the interval stays exact.
        m_next = scheduled + m_interval;
    }
}

bool IsOverlayWindowStyle(uint32_t exStyle) {
    const bool clickThrough = (exStyle & kExStyleTransparent) != 0 && (exStyle & kExStyleLayered) != 0;
    return clickThrough || (exStyle & kExStyleNoActivate) != 0;
}

bool TakesPacing(const PacedChain& paced, bool sameChain, bool candidateOverlay) {
    if (sameChain || !paced.known || paced.stale) return true;
    return paced.overlay && !candidateOverlay;
}

} // namespace spikebuster::core
