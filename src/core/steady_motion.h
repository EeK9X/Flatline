// Flatline core: steady motion's timing (1.97).
//
// Every refresh shows a new picture: the game's newest frame with everything in it
// moved on to where it will be at that moment (core/advance_code.h draws it). This
// file decides how far: the share of a game frame to move on by.
//
// Two times matter. A frame's own time is when the game's world was as the frame
// shows it; Flatline sees only when the game handed the frame over, a little early or
// late each time, so it is smoothed (Stamp). And the time a refresh should show:
// always the same distance (`lag`) behind the refresh itself, so motion runs evenly
// whatever the game's frame rate does. The distance is the shortest at which a frame
// that just came needs no moving on; nothing waits for a later frame.
//
// No Windows headers: unit tested on any platform. Times are in one unit (QPC ticks
// in the DLL).
#pragma once

#include <cstdint>

namespace spikebuster::core {

// After a hitch (AdvanceClock::AfterHitch), a new frame with more of its picture torn than this
// (TornShare, core/advance_code.h) is shown as it is. 2.00: only then. Pixel art comes apart as much in an
// even pan (its layers move by whole pixels: 2, then 3, then 2), and 1.99 showed those frames unmoved.
// Measured: up to 0.07 in camera flicks, 0.11 and more where a picture visibly came apart.
constexpr float kTornMost = 0.1f;

class AdvanceClock {
public:
    // Motion goes on for this many frame intervals after the newest frame at most (a
    // hitch): further than that is guessing, so the picture stops there.
    static constexpr double kMost = 1.25;
    // A frame that comes later than this many seconds after the one before starts over.
    static constexpr double kLongestSeconds = 0.1;

    void Reset(double oneSecond);
    // Every frame the game hands over, at `at`: the frame's own time.
    double Stamp(double at);
    // The frame with this own time was compared with the newest one taken and can be shown
    // from now on. `same`: it repeats that one. False: leave it out. A game that draws 30
    // pictures a second and presents each twice moves on every other frame only; a repeat
    // counts once it stays longer than that (the game stands still).
    bool Take(double own, bool same);
    // How far to move the newest frame on for the refresh at `shows`, in frame intervals
    // (0: as it is; below 0: back, when it came early). Once per refresh, in order.
    double For(double shows, double refresh);

    // The newest frame taken came later than usual after the one before, or a frame or two ago one
    // did: games often move by the time the frame before took, so the jump can come late.
    bool AfterHitch() const { return m_sinceHitch < 3; }

    double interval = 0;     // From the frame before to the newest one; 0: they don't follow each other.
    double lag = 0;          // From a frame's own time to the refresh that shows it as it is.

private:
    double m_second = 0;
    double m_stamp = 0;      // The own time of the last frame handed over,
    double m_period = 0;     // and the game's pace.
    bool m_stamped = false;
    double m_newest = 0;     // The own time of the newest frame taken.
    bool m_have = false;
    double m_usual = 0;      // The interval of late.
    int m_sinceHitch = 0;    // Frames taken since a long one.
    bool m_fresh = false;    // No refresh has shown the newest frame yet.
    double m_shown = 0;      // The refresh before; 0: none yet.
};

} // namespace spikebuster::core
