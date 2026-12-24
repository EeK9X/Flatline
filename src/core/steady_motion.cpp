#include "core/steady_motion.h"

#include <algorithm>
#include <cmath>

namespace spikebuster::core {

void AdvanceClock::Reset(double oneSecond) {
    *this = {};
    m_second = oneSecond;
}

double AdvanceClock::Stamp(double at) {
    const double gap = at - m_stamp;
    if (!m_stamped || gap <= 0 || gap > kLongestSeconds * m_second) {
        m_stamped = true;
        m_period = 0;
        return m_stamp = at;
    }
    if (m_period <= 0) {
        m_period = gap;
        return m_stamp = at;
    }
    // The hand-over wobbles around the frame's own time: follow the game's pace, and
    // correct it by part of what this frame was off. A frame far off is a real change.
    const double off = at - (m_stamp + m_period);
    const bool jump = std::fabs(off) > 0.35 * m_period;
    const double own = jump ? at : m_stamp + m_period + 0.3 * off;
    m_period = std::max(0.2 * m_period, m_period + (jump ? 0.5 : 0.06) * off);
    return m_stamp = own;
}

bool AdvanceClock::Take(double own, bool same) {
    const double gap = own - m_newest;
    if (m_have && same && interval > 0 && gap < 1.25 * interval) return false;
    interval = m_have && gap > 0 && gap <= kLongestSeconds * m_second ? gap : 0;
    m_newest = own;
    m_have = m_fresh = true;
    if (interval <= 0 || interval > 1.4 * m_usual) m_sinceHitch = 0;
    else if (m_sinceHitch < 3) ++m_sinceHitch;
    // Without the repeats: a game that stands still has them taken further and further apart.
    if (interval > 0 && !same) m_usual = m_usual > 0 ? m_usual + 0.2 * (interval - m_usual) : interval;
    return true;
}

double AdvanceClock::For(double shows, double refresh) {
    if (!m_have) return 0;
    const double since = shows - m_newest;
    if (m_fresh) {
        m_fresh = false;
        // The shortest way to the screen seen lately: at once when a frame gets there
        // sooner, and slowly longer again, so the motion's speed never visibly changes.
        if (m_shown <= 0 || std::fabs(since - lag) > 4 * refresh + 0.05 * m_second) lag = since;
    }
    const double passed = m_shown > 0 ? std::clamp(shows - m_shown, 0.0, 0.05 * m_second) : 0.0;
    if (since < lag) lag = std::max(since, lag - 0.03 * passed);
    else lag += 0.002 * passed;
    m_shown = shows;
    if (interval <= 0) return 0;
    const double advance = (since - lag) / interval;
    return std::clamp(advance, -1.0, kMost);
}

} // namespace spikebuster::core
