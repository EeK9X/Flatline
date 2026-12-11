// Flatline core: the limiter's precise wait (FlatlinePacer.dll's Waiter).
//
// A frame waits on a high-resolution waitable timer for most of the time, then
// spins (keeps the CPU busy) for the last part, because the timer wakes late.
// How late is learned, and the spin covers it.
//
// Pre-wake (1.62 test, after gamescope 055902c, SteamOS 3.9.8, BSD-2-Clause, no
// code copied): a long sleep lets the CPU drop into its deepest idle state, and
// leaving that state makes some wakeups 0.3-0.7 ms late. So the spin has to
// cover those, every frame. With pre-wake, the long sleep ends kPreWakeMs early
// and a second, short sleep covers the rest: the CPU stays in a light idle state
// it leaves at once, so the timer is late by less and the spin can be shorter.
// Only the short sleeps teach the spin, since only they end next to the deadline.
//
// Pure logic in arbitrary ticks: no Windows headers, unit tested on any platform.
#pragma once

#include <cstdint>

namespace spikebuster::core {

class PreciseWait {
public:
    explicit PreciseWait(double ticksPerSecond, bool highResolutionTimer = true);

    static constexpr double kPreWakeMs = 1.0;   // How early the long sleep ends with pre-wake.

    struct Step {
        enum Kind { Done, Sleep, Spin } kind = Done;
        double ticks = 0;         // Sleep: how long.
        bool shortSleep = false;  // Sleep: the pre-wake's second, short sleep.
    };
    // What to do with `remaining` ticks to the deadline.
    Step Next(double remaining, bool preWake) const;
    // After a Sleep step: it lasted `actual` ticks. Learns the timer's lateness.
    void Slept(const Step& step, double actual, bool preWake);

    double SpinTicks() const { return m_spin; }

private:
    double m_tps;
    double m_minSpin, m_maxSpin;
    double m_spin;           // Spin this long before the deadline.
    double m_overshoot = 0;  // Smoothed timer lateness.
};

} // namespace spikebuster::core
