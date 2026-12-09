// Flatline core: the frame schedule of the live limiter (FlatlinePacer.dll).
//
// The pacer calls Deadline() at its pacing point (just before or just after the
// game's Present), waits until the time it returns, then calls Release() with
// the time it actually let the frame go.
//
// Rules, from docs/PLAN.md section 5 and 6:
//   - One fixed interval: frame N+1 is due exactly one interval after frame N.
//   - No catch-up after a stall. A frame that is later than a small tolerance
//     restarts the schedule from itself, so the refresh rate moves once (the
//     stall) and not twice (stall, then a burst of short frames).
//   - Rate ramping. When the cap changes, or the limiter starts while the game
//     runs faster than the cap, the interval moves toward the new one by at most
//     a small fraction per frame, so an OLED panel's brightness drifts instead
//     of jumping.
//
// Times are in arbitrary ticks (QueryPerformanceCounter in the DLL). No
// Windows headers: this file builds and is unit tested on any platform.
#pragma once

#include <cstdint>

namespace spikebuster::core {

class FramePacer {
public:
    explicit FramePacer(int64_t ticksPerSecond);

    // 0 or less turns pacing off (frames pass straight through). With `ramp`, the
    // interval moves toward the new target by at most RampStep() per frame.
    void SetTarget(double fps, bool ramp);
    double TargetFps() const { return m_targetFps; }
    bool Active() const { return m_target > 0; }

    // When the frame may go. A value at or before `now` means: no wait.
    int64_t Deadline(int64_t now);
    // The time the frame was let go (after the wait).
    void Release(int64_t releasedAt);
    // The next slot, without starting a schedule (0: none yet, or off). Low
    // latency pacing lets the game start a lead before it (1.39).
    int64_t NextSlot() const { return m_target > 0 && m_next > 0 ? static_cast<int64_t>(m_next + 0.5) : 0; }

    // Interval currently applied, in ticks (differs from the target while ramping).
    double IntervalTicks() const { return m_interval; }
    double TargetTicks() const { return m_target; }
    uint64_t LateFrames() const { return m_late; }
    uint64_t PacedFrames() const { return m_paced; }

    // Fraction of the interval the ramp moves per frame (1%).
    static constexpr double RampStep() { return 0.01; }
    // Lateness below this keeps the schedule; above it the schedule restarts.
    double CatchUpToleranceTicks() const;

private:
    double m_tps;
    double m_targetFps = 0;
    double m_target = 0;        // Target interval in ticks; 0 = off.
    double m_interval = 0;      // Interval in use (ramps toward m_target).
    double m_next = 0;          // Next deadline; 0 = none yet.
    int64_t m_lastRelease = 0;
    double m_observed = 0;      // Smoothed interval of the game's own frames while off.
    uint64_t m_late = 0;
    uint64_t m_paced = 0;
};

} // namespace spikebuster::core
