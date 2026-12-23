// Flatline core (1.90, Experimental): a cap that steps down in heavy scenes.
//
// The user's cap stays the highest value, and the user picks the lowest. LoadCap
// places up to four steps between them and picks the one the game can hold:
//
//   - Down: when a third of the last frames were not finished one frame time after
//     they started (by the CPU or the GPU), the cap drops to a step the game reaches.
//     Not when it runs far below the lowest cap: no step would help there (a cutscene
//     locked to 30 fps, for example), and not in the first 8 seconds after a
//     pause of a second or more (loading), when games often stutter in any scene.
//   - Up: when every measured frame would fit a higher step with 10% room for 15
//     seconds, the cap glides up to it. A raise that fails within a minute doubles
//     the next wait, up to 2 minutes.
//   - Up, as a try: a GPU with time to spare lowers its clock, so at a lowered cap its
//     frames take longer than they would at a higher one. After a minute in which the
//     next step would fit a GPU about 15% faster, the cap goes up one step anyway. A try
//     that fails within a minute doubles the wait for the next one, up to 8 minutes.
//
// A game that works on two frames at once can hold a cap its frames don't fit in one after
// another, and is lowered too. Waiting until it falls behind was tried and dropped: a GPU
// just short of its limit still releases frames on time while they reach the screen
// unevenly (6% of them in the simulation, 0.1% this way), and the two look the same here.
//
// The wait after a pause and the tries follow what BFI Presenter's automatic cap (artzox,
// GPL-3.0) ran into in real games: ideas only, no code taken.
//
// Few, rare changes on purpose: following the load second by second keeps moving the
// frame rate, which is what flat frame times and OLED displays need least
// (tests/load_cap_tests.cpp compares both).
//
// Runs inside FlatlinePacer.dll, once per frame. No Windows headers: unit tested on
// any platform. Times are ticks (QueryPerformanceCounter in the DLL).
#pragma once

#include <array>
#include <cstdint>
#include <string>

namespace spikebuster::core {

// What the DLL is doing (PacerBlock::loadCapState).
enum class LoadCapState : int32_t {
    Off = 0,        // Not asked, or not in a frame the limiter paces.
    Running = 1,
    NoSignal = 2,   // The GPU can't be asked (OpenGL before 3.2, a Vulkan queue that only shows frames): the normal cap.
    LateLoad = 3,   // 1.95: Vulkan, and Flatline came after the game set it up: the normal cap until the game restarts.
};

// One frame, reported when the game is let go for its next one.
struct LoadCapFrame {
    int64_t now = 0;              // When the game is let go.
    double intervalTicks = 0;     // The frame time the limiter holds now.
    double cpuTicks = 0;          // The game's frame start to its Present.
    bool gpuPending = false;      // The GPU is still working on this frame.
    double workTicks = -1;        // Frame start to the GPU's finish; -1: not measured for this frame.
};

class LoadCap {
public:
    explicit LoadCap(int64_t ticksPerSecond);

    // The user's cap and lowest cap, in fps. A change starts over at the user's cap.
    // lowFps <= 0, or a lowest cap within 5% of the cap: off, TargetFps() is the cap.
    void Configure(double topFps, double lowFps);
    void OnFrame(const LoadCapFrame& frame);
    void Reset();

    bool Active() const { return m_steps > 1; }
    double TargetFps() const { return m_fps; }           // The cap to hold now (moves slowly on the way up).
    double StepFps() const { return m_step[static_cast<size_t>(m_level)]; }
    double StepFps(int step) const { return m_step[static_cast<size_t>(step)]; }
    int Steps() const { return m_steps; }
    // The longest a frame may take for the next step up to be worth a try; 0 at the top step.
    double TryTicks() const { return m_level + 1 < m_steps ? kTryRoom * m_tps / m_step[static_cast<size_t>(m_level + 1)] : 0; }
    uint32_t Drops() const { return m_drops; }
    uint32_t Raises() const { return m_raises; }
    uint64_t Missed() const { return m_missedAll; }
    double WorkTicks() const { return m_work; }          // Slow end (90th percentile) of the measured frames; 0 before enough.
    double HoldSeconds() const { return m_hold; }
    double TrySeconds() const { return m_tryHold; }

    static constexpr int kMaxSteps = 4;
    static constexpr int kSampleEvery = 8;               // One frame in this many is timed to the GPU's finish.
    static constexpr double kHoldSeconds = 15, kMaxHoldSeconds = 120;
    static constexpr double kRoom = 0.90;                // A higher step must fit in this much of its frame time.
    static constexpr double kSettleSeconds = 8;          // No step down this long after
    static constexpr double kLongPauseSeconds = 1;       // a pause this long. Shorter hitches may come all the time in a heavy scene.
    static constexpr double kTrySeconds = 60, kMaxTrySeconds = 480;
    static constexpr double kTryRoom = 1.05;             // kRoom for a GPU whose lower clock makes frames about 15% longer.

private:
    void ClearFrames();
    void ClearSamples();

    static constexpr int kFrames = 45;
    static constexpr int kSamples = 24;

    double m_tps;
    double m_top = 0, m_low = 0;
    std::array<double, kMaxSteps> m_step{};              // Lowest first.
    int m_steps = 1;
    int m_level = 0;
    double m_fps = 0;

    std::array<bool, kFrames> m_missed{};
    std::array<double, kFrames> m_gap{};                 // Time between frames.
    int m_frames = 0, m_frameAt = 0;
    std::array<double, kSamples> m_works{};
    int m_samples = 0, m_sampleAt = 0;
    double m_work = 0;

    int64_t m_last = 0;
    int64_t m_changed = 0;       // Last change of step.
    int64_t m_raisedAt = 0;      // Last raise (0: none).
    int64_t m_settled = 0;       // No step down before this (after a pause).
    int64_t m_trySince = 0;      // The next step is worth a try since (0: it isn't now).
    bool m_tried = false;        // The last raise was a try.
    int64_t m_roomSince = 0;     // Room for a higher step since (0: none now).
    int m_roomStep = 0;          // The highest step that fitted all that time.
    double m_hold = kHoldSeconds;
    double m_tryHold = kTrySeconds;
    uint32_t m_drops = 0, m_raises = 0;
    uint64_t m_missedAll = 0;
};

// Why a game that has the setting on keeps its normal cap (the app side).
struct LoadCapSituation {
    bool antiCheat = false;
    bool gameReflex = false;
    bool frameGeneration = false;
    bool motionClarity = false;
    bool driverPacing = false;
    double capFps = 0;
    int lowFps = 0;
};
enum class LoadCapBlock { None, AntiCheat, GameReflex, FrameGeneration, MotionClarity, DriverPacing, NoRoom };
LoadCapBlock LoadCapBlocked(const LoadCapSituation& s);
// One sentence for the tooltip and the report; empty for None.
const wchar_t* LoadCapBlockText(LoadCapBlock block);

// Why the cap isn't lowered although nothing above stops it (LoadCapState::NoSignal).
const wchar_t* LoadCapNoSignalText(uint32_t dllVersion);

// "104 of 138 fps" while the cap is lowered, "138 fps" at the top.
std::wstring LoadCapText(int nowFps, int capFps);

constexpr int kLoadCapDefaultLowFps = 90;   // Above the VRR ranges where OLEDs flicker most, and where G-SYNC Pulsar starts.
constexpr int kLoadCapMinFps = 30, kLoadCapMaxFps = 240;
constexpr uint32_t kLoadCapDll = 19000;     // FlatlinePacer.dll 1.90 and later.
constexpr uint32_t kLoadCapAllApisDll = 19500;   // 1.95: Direct3D 9 and 10, Vulkan and OpenGL too, not only Direct3D 11 and 12.

} // namespace spikebuster::core
