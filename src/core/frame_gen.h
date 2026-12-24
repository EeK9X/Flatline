// Flatline core: how many frames the game drew itself, and how many frame generation added (2.02).
//
// Every kind of frame generation leaves a different trace, and Flatline reads only what is there
// without going into the game:
//   - DLSS Frame Generation: each generated frame is a present of its own. The game numbers the
//     frames it draws in its NVIDIA PC latency markers, so counting the numbers gives the real ones.
//     The same markers work for any frame generation in a game that sends them.
//   - XeSS Frame Generation, and FSR Frame Generation 4: the library names the type of each present
//     (Intel PresentMon's event provider).
//   - AMD Fluid Motion Frames: the driver adds frames after the present and reports each one there.
//   - Lossless Scaling: a program of its own, whose window presents both kinds. The game's
//     presents are the real frames.
// FSR Frame Generation 3 and NVIDIA Smooth Motion leave nothing in a game without markers. Then the
// numbers stay unknown; halving the frame rate would only be a guess.
//
// No Windows headers: this file builds and is unit tested on any platform.
#pragma once

#include <cstddef>
#include <cstdint>
#include <deque>
#include <string>
#include <vector>

namespace spikebuster::core {

enum class FrameGenEventKind : uint8_t {
    // The game's own markers, one per frame it draws; `value` is the frame's number.
    MarkerSimulation, MarkerRender, MarkerPresent,
    // A present of the game whose type its library named; `value` is the type (kFrameType...).
    TypedPresent,
    // A frame the graphics driver showed on its own; `value` is the type.
    DriverFrame,
    // A present of the other program (Lossless Scaling); `value` is its swap chain.
    OtherPresent,
};

struct FrameGenEvent {
    uint64_t qpc = 0;
    uint64_t value = 0;
    FrameGenEventKind kind = FrameGenEventKind::MarkerPresent;
};

// Intel PresentMon's numbers for a frame's type. Every other number is a kind of generated frame
// (50 XeSS, 100 Fluid Motion Frames, 101 FSR, 150 DLSS), so ones added later count as well.
constexpr uint64_t kFrameTypeUnspecified = 0, kFrameTypeOriginal = 1, kFrameTypeRepeated = 2;
// The only type the driver adds after the present. It may report others too, but those are presents already.
constexpr uint64_t kFrameTypeFluidMotion = 100;
constexpr bool IsGeneratedFrameType(uint64_t type) { return type > kFrameTypeRepeated; }

// What could generate frames in this game.
enum FrameGenTool : uint32_t {
    kFrameGenDlss = 1 << 0,
    kFrameGenFsr = 1 << 1,
    kFrameGenXess = 1 << 2,
    kFrameGenSmoothMotion = 1 << 3,
    kFrameGenAmdDriver = 1 << 4,       // An AMD card: Fluid Motion Frames can be turned on at any time.
    kFrameGenLossless = 1 << 5,        // Lossless Scaling is running.
    kFrameGenUnreadable = 1 << 6,      // Anti-cheat keeps the game's DLLs unknown.
};
// The tools whose DLLs are among the game's loaded modules (full paths or names, any case).
uint32_t FrameGenToolsFromModules(const std::vector<std::wstring>& modules);
// Whether a DLL's file name (lower case) is one FrameGenToolsFromModules looks for.
bool IsFrameGenModuleName(const std::wstring& fileLower);

struct FrameGenRates {
    bool known = false;        // False: nothing in the game tells its real frames apart, or too little was measured yet.
    double realFps = 0;        // Frames the game drew.
    double shownFps = 0;       // Frames sent to the display, real and generated.
    bool Generating() const { return known && shownFps > realFps; }
    double GeneratedFps() const { return Generating() ? shownFps - realFps : 0; }
    double Multiplier() const { return known && realFps > 0 ? shownFps / realFps : 0; }
};

// "128 · 4x" while frames are generated ("1.5x" between whole steps), "0" while none are.
// The number is what is left of the rounded total, so real and generated add up. Empty when unknown.
std::wstring GeneratedFpsText(const FrameGenRates& rates);

// Keeps the last seconds of presents and events and works out the rates.
class FrameGenMeter {
public:
    void Reset();
    void SetQpcFrequency(uint64_t ticksPerSecond) { if (ticksPerSecond) m_frequency = ticksPerSecond; }
    void AddPresent(uint64_t qpc, uint64_t swapChain);
    void AddEvent(const FrameGenEvent& event);
    FrameGenRates Rates(uint32_t tools) const;

private:
    void Trim(uint64_t newest);

    uint64_t m_frequency = 10'000'000;
    uint64_t m_newest = 0;
    std::deque<FrameGenEvent> m_presents;   // `value` is the swap chain.
    std::deque<FrameGenEvent> m_events;
};

} // namespace spikebuster::core
