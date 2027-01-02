// Flatline core (2.24): Hide tearing, on a display with a fixed refresh rate.
//
// A tear shows where the display is drawing when one frame replaces another. Two ways to hide it, both
// with the limiter's clock tied to the display's refreshes instead of a timer:
//
//   Whole frames (the normal way). Each frame is handed over just before a refresh, and the graphics API
//   is asked to swap whole frames only (DXGI sync interval 1, OpenGL swap interval 1). Nothing can tear.
//   Vulkan and Direct3D 9 are asked as the game sets up its graphics (pacer/whole_frames.h); a game that
//   did so before has the tear line meanwhile.
//   What makes V-Sync slow is finished frames waiting in line. Here the game can't run ahead, so none do,
//   until the GPU needs so long that a frame misses its refresh. Then one frame waits, which keeps the
//   motion even, and the line is emptied again once there is room (TearHider::Shown).
//
//   Tear line (the advanced choice, as RTSS scanline sync does it). The swap is timed for the blank
//   between two refreshes, where the tear isn't seen. A frame that isn't ready then goes up at once, with a tear. Least lag of all.
//
// RefreshPhase knows where the display is from a few readings a second of the line it draws, and whether
// it keeps its own time at all: with G-SYNC or FreeSync it follows the game, there is no tearing to hide,
// and Flatline leaves it alone.
//
// No Windows headers: unit tested on any platform. Times are ticks (QueryPerformanceCounter in the DLL).
#pragma once

#include <cstdint>
#include <string>

#include "core/refresh_pacing.h"

namespace spikebuster::core {

enum class TearHideWay : int32_t { Off = 0, WholeFrames = 1, TearLine = 2 };

// What the DLL is doing (PacerBlock::tearState).
enum class TearHideState : int32_t {
    Off = 0,
    Checking = 1,      // Watching whether the display keeps its own time.
    WholeFrames = 2,
    TearLine = 3,
    Varies = 4,        // The refresh follows the game (G-SYNC, FreeSync): left alone.
    NoDisplay = 5,     // Windows doesn't say where the display is.
    TearLineOnce = 6,  // 2.26: the tear line, and whole frames from the game's next start on.
};

// A refresh that starts its blank at `anchor`, and one every `period` after it.
struct RefreshGrid {
    double anchor = 0;
    double period = 0;
    double At(double time) const;       // The blank nearest to `time`.
    double AtOrAfter(double time) const;
    double AtOrBefore(double time) const;
};

class RefreshPhase {
public:
    enum class Verdict { Looking, Steady, Varies };

    // A display mode: its refresh period, the lines it shows, and all lines with the blank.
    void Reset(double period, int shownLines, int allLines);
    // The display was drawing `line` (0 is the top one shown) at `now`.
    void Add(double now, int line);
    Verdict Now() const { return m_verdict; }
    RefreshGrid Grid() const { return {m_anchor, m_period}; }
    double BlankShare() const { return m_all > 0 ? 1.0 - static_cast<double>(m_shown) / m_all : 0; }

    static constexpr int kLook = 24;             // Readings before the first verdict.
    static constexpr double kTolerance = 0.03;   // Of a refresh.

private:
    double m_period = 0, m_anchor = 0;
    double m_nominal = 0;   // The mode's own period. The real one differs a little: no two clocks agree.
    int m_shown = 0, m_all = 0;
    int m_readings = 0;
    uint32_t m_off = 0;   // The last 32 readings, bit set: not where the one before said.
    Verdict m_verdict = Verdict::Looking;
};

// The game gets every refresh, every 2nd, every 3rd ...: the highest rate that isn't above `capFps` (0: every one).
// A cap a little below a rate counts as that rate, since 59 at 60 Hz means all of them.
int RefreshShare(double refreshHz, double capFps);
// The cap to take the share from. One that leaves room for G-SYNC (`recommendedFps`, 138 at 144 Hz) or is above that
// means every refresh, which is 0: without G-SYNC there is no room to leave, and half the rate isn't what was asked for.
double TearHideCap(double capFps, double recommendedFps);

// Plans when each frame is handed over. One frame: Slot(), wait, Handed(), the game's present, then Shown() when known.
class TearHider {
public:
    explicit TearHider(int64_t ticksPerSecond);

    void Reset();
    // When the frame that is ready now may go (at or before `now`: at once). `trim`: moves the tear line, in
    // refreshes, down for more than 0. `blank`: the blank's share of a refresh. Both for TearLine only.
    int64_t Slot(int64_t now, const RefreshGrid& grid, int share, TearHideWay way, double trim = 0, double blank = 0);
    // It was let go. `gpuDone`: the GPU had finished it by then.
    void Handed(int64_t at, bool gpuDone);
    // How long the game's present call took: the tear line is that much later than the call.
    void CallTook(double ticks);
    // Whole frames: a frame went up `behind` refreshes after the one it was for (0: on time). Windows' compositor
    // can take one refresh for every frame; that one isn't counted once emptying the line has shown it stays.
    void Shown(int behind, int64_t now);

    int64_t NextSlot() const;       // For Low latency's early start.
    double IntervalTicks() const { return m_share * m_grid.period; }
    double Target() const { return m_target; }   // The refresh the last frame was for.
    double BeforeTicks() const { return m_before; }
    int Behind() const { return m_behind; }
    uint64_t Repeats() const { return m_repeats; }   // Times a frame came too late for its refresh.
    uint64_t Drains() const { return m_drains; }     // Times the line of waiting frames was emptied.

    static constexpr double kLastMomentMs = 0.3;     // A frame handed over later than this before a refresh misses it.
    static constexpr double kFirstWaitS = 2, kLongestWaitS = 300;

private:
    double Before(TearHideWay way, double trim, double blank) const;
    double Next() const;        // The refresh after the newest frame's that the next one is for.

    double m_tps;
    RefreshGrid m_grid;
    TearHideWay m_way = TearHideWay::Off;
    int m_share = 1;
    PresentLead m_lead;
    double m_call = 0;          // The present call's length, smoothed.
    double m_before = 0;        // This frame goes this long before its refresh.
    double m_target = 0;        // The refresh the newest frame is for (0: none yet).
    double m_landed = 0;        // The one it can be up at.
    bool m_gpuDone = false;
    bool m_skip = false;        // The next frame waits one refresh more, so that no frame waits in line.
    int m_behind = 0, m_usual = 0;
    double m_behindSince = 0, m_ignoreUntil = 0, m_drainedAt = 0, m_wait = kFirstWaitS;
    uint64_t m_repeats = 0, m_drains = 0;
};

// What a DXGI present has to say to put up whole frames only.
constexpr uint32_t kDxgiDoNotWait = 0x8, kDxgiAllowTearing = 0x200;   // DXGI_PRESENT_*; pacer_dll.cpp checks the values.
struct WholeFramePresent { uint32_t syncInterval, flags; };
constexpr WholeFramePresent WholeFrameArguments(uint32_t syncInterval, uint32_t flags) {
    // Tearing is only allowed with interval 0. DO_NOT_WAIT may be refused when the line is full, and the game then sends the
    // same frame again: it would be held for a refresh twice.
    return {syncInterval ? syncInterval : 1u, flags & ~(kDxgiAllowTearing | kDxgiDoNotWait)};
}

constexpr uint32_t kTearHideDll = 22400;   // FlatlinePacer.dll 2.24 and later.

// What keeps Hide tearing from running in a game although its switch is on.
enum class TearHideBlock { None, MotionClarity, NvidiaPacing, FrameGeneration, LoadCap };

// The switch's tooltip: what it does, or why it does nothing now. `running`: the game runs with Flatline's limiter.
const wchar_t* TearHideText(TearHideBlock block, TearHideState state, bool running, bool oldDll);
// For the report.
const wchar_t* TearHideStateName(TearHideState state);

} // namespace spikebuster::core
