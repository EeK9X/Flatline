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
    bool addedOutside = false; // Some were added outside the game (Fluid Motion Frames, Lossless Scaling), where the FPS row doesn't count them.
    bool Generating() const { return known && shownFps > realFps; }
    double GeneratedFps() const { return Generating() ? shownFps - realFps : 0; }
    double Multiplier() const { return known && realFps > 0 ? shownFps / realFps : 0; }
};

// The overlay's GENERATED row: "+128 (4x)" while frames are generated ("1.5x" between whole steps), "0" while none are.
// 2.06: up to 2.05 "128 · 4x", which reads as 128 times 4.
// The number is what is left of the rounded total, so real and generated add up. Empty when unknown.
std::wstring GeneratedFpsText(const FrameGenRates& rates);
// The overlay's TOTAL FPS row (2.07): real and generated together, as rounded for the rows above it.
// Empty where the FPS row already is that total.
std::wstring TotalFpsText(const FrameGenRates& rates);

// Keeps the last seconds of presents and events and works out the rates.
class FrameGenMeter {
public:
    void Reset();
    void SetQpcFrequency(uint64_t ticksPerSecond) { if (ticksPerSecond) m_frequency = ticksPerSecond; }
    void AddPresent(uint64_t qpc, uint64_t swapChain);
    void AddEvent(const FrameGenEvent& event);
    FrameGenRates Rates(uint32_t tools) const;
    uint64_t NewestPresent() const { return m_newestPresent; }   // 0: none yet.

private:
    void Trim(uint64_t newest);

    uint64_t m_frequency = 10'000'000;
    uint64_t m_newest = 0;
    uint64_t m_newestPresent = 0;
    std::deque<FrameGenEvent> m_presents;   // `value` is the swap chain.
    std::deque<FrameGenEvent> m_events;
};

// One reading a second, for the Analyzer, the report, the session log and the frame CSV (2.03).
struct FrameGenSample {
    uint64_t qpc = 0;          // Newest present in the reading.
    FrameGenRates rates;       // Unknown too where nothing that generates frames was found.
    bool found = false;        // Something in the game could generate frames.
};

struct FrameGenSummary {
    size_t samples = 0;
    bool known = false;        // At least half of the readings could tell real frames apart.
    bool found = false;        // Something that generates frames was there in one of them.
    double generatingPct = 0;  // Share of the readings with frames being generated.
    // Averages over the readings with generated frames, so a menu without them doesn't blur the
    // multiplier; over the ones without when frame generation wasn't used.
    double realFps = 0, shownFps = 0;
    FrameGenRates Rates() const { return {known, realFps, shownFps}; }
};

// "43 / 129 \u00B7 4x", "Not used", "None found", or a dash when unknown or not measured yet.
// "None found" isn't "Not used": FSR 3 built into a game's exe has no DLL to find.
std::wstring FrameGenSummaryText(const FrameGenSummary& summary);

class FrameGenHistory {
public:
    void Reset() { m_samples.clear(); }
    // Skipped while no new frame came (a pause, a loading screen). `tools`: what the rates were worked out with.
    void Add(uint64_t qpc, FrameGenRates rates, uint32_t tools);
    FrameGenSummary Summary() const { return SummaryFrom(0); }
    FrameGenSummary Recent(double seconds, uint64_t qpcFrequency) const;
    const std::vector<FrameGenSample>& Samples() const { return m_samples; }

private:
    FrameGenSummary SummaryFrom(uint64_t qpc) const;
    std::vector<FrameGenSample> m_samples;   // In time order.
};
// The reading that covers a frame at `qpc` (they look back one second); null when none does.
const FrameGenSample* FrameGenSampleAt(const std::vector<FrameGenSample>& samples, uint64_t qpc, uint64_t qpcFrequency);

} // namespace spikebuster::core
