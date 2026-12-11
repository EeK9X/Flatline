#include "precise_wait.h"

#include <algorithm>

namespace spikebuster::core {

PreciseWait::PreciseWait(double ticksPerSecond, bool highResolutionTimer)
    : m_tps(ticksPerSecond > 0 ? ticksPerSecond : 1.0),
      m_minSpin(m_tps * 0.0002),
      m_maxSpin(m_tps * 0.002),
      // CREATE_WAITABLE_TIMER_HIGH_RESOLUTION: about 0.5 ms accuracy; the old timer about 1-2 ms.
      m_spin(m_tps * (highResolutionTimer ? 0.0008 : 0.002)) {}

PreciseWait::Step PreciseWait::Next(double remaining, bool preWake) const {
    Step step;
    if (remaining <= 0) return step;
    if (remaining <= m_spin) { step.kind = Step::Spin; return step; }
    step.kind = Step::Sleep;
    const double lead = m_tps * kPreWakeMs / 1000.0;
    if (preWake && remaining > m_spin + lead) {
        step.ticks = remaining - m_spin - lead;   // The long sleep: ends one lead early.
    } else {
        step.ticks = remaining - m_spin;
        step.shortSleep = preWake;
    }
    return step;
}

void PreciseWait::Slept(const Step& step, double actual, bool preWake) {
    if (step.kind != Step::Sleep) return;
    if (preWake && !step.shortSleep) return;   // The long sleep's lateness falls inside the lead.
    const double late = actual - step.ticks;
    m_overshoot = m_overshoot * 0.95 + std::max(0.0, late) * 0.05;
    m_spin = std::clamp(std::max(m_overshoot * 1.5, late > m_spin ? late * 1.1 : 0.0) + m_minSpin, m_minSpin, m_maxSpin);
}

} // namespace spikebuster::core
