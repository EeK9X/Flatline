// Flatline core: latency readings and the before/after comparison (1.19).
//
// Every value comes from PresentMon 2.6.1's own metrics calculator, per displayed
// frame, so the numbers match PresentMon and the tools built on it (NVIDIA
// FrameView for PC latency):
//   PC latency        msPcLatency            NVIDIA PCL markers (Reflex games only)
//   Input to photon   msAllInputPhotonLatency Windows mouse/keyboard read -> frame on screen
//   Click to photon   msClickToPhotonLatency  the same, mouse clicks only
//   Render latency    msDisplayLatency        frame start on the CPU -> frame on screen
//   Present to photon msUntilDisplayed        the game's Present call -> frame on screen
// None of them include the mouse's own delay or the display's processing: only
// hardware (a photodiode, NVIDIA LDAT or the Reflex Analyzer) can see those.
//
// No Windows headers: this file builds and is unit tested on any platform.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <string>

namespace spikebuster::core {

enum class LatencyMetric : int { Pc = 0, Input, Click, Render, Present, Count };
constexpr int kLatencyMetricCount = static_cast<int>(LatencyMetric::Count);

// Row label on the Analyzer page ("PC latency").
const wchar_t* LatencyMetricName(LatencyMetric metric);
// Tooltip: what the value measures, from where to where, and what it needs.
const wchar_t* LatencyMetricTip(LatencyMetric metric);
// Short overlay label ("PC LATENCY").
const wchar_t* LatencyMetricOsdLabel(LatencyMetric metric);
// Fewest samples before an average is shown (clicks are rare, frames are many).
size_t LatencyMinSamples(LatencyMetric metric);
// Whether the metric needs the opt-in input tracking (Input, Click and PC latency).
bool LatencyNeedsInputTracking(LatencyMetric metric);

// One displayed frame's latencies in milliseconds; 0 (or less) means not measured
// for this frame (no input arrived, no Reflex markers, frame dropped).
struct LatencySample {
    uint64_t qpc = 0;                  // The present's CPU start, the same clock as FrameRecord.
    float frameMs = 0;                 // MsBetweenPresents, for the frame rate each side ran at.
    std::array<float, kLatencyMetricCount> ms{};
    float Get(LatencyMetric m) const { return ms[static_cast<size_t>(m)]; }
    void Set(LatencyMetric m, double value) { ms[static_cast<size_t>(m)] = value > 0 && value < 10000 ? static_cast<float>(value) : 0.0f; }
};

// Averages over a set of samples. Count is per metric because input and clicks
// only appear on some frames.
struct LatencySummary {
    std::array<double, kLatencyMetricCount> avgMs{};
    std::array<size_t, kLatencyMetricCount> count{};
    size_t frames = 0;
    double avgFps = 0;                 // 1000 / average MsBetweenPresents.
    double filterGpuMs = 0;            // Average GPU time of an in-game filter's pass (Phosphor), 0 unknown.
    size_t filterReadings = 0;
    // Average when there are enough samples, otherwise a negative value.
    double Value(LatencyMetric m) const;
};

// Running sums: what one side of the comparison has collected. Constant memory.
class LatencyAccumulator {
public:
    void Reset() { *this = {}; }
    void Add(const LatencySample& sample);
    void AddFilterGpu(double ms);
    LatencySummary Summary() const;
    size_t Frames() const { return m_frames; }

private:
    std::array<double, kLatencyMetricCount> m_sum{};
    std::array<size_t, kLatencyMetricCount> m_count{};
    double m_frameSum = 0;
    size_t m_frameCount = 0;
    size_t m_frames = 0;
    double m_filterSum = 0;
    size_t m_filterCount = 0;
};

// The last few seconds of samples, for the live column and the overlay.
class LatencyWindow {
public:
    explicit LatencyWindow(double seconds = 2.0) : m_seconds(seconds) {}
    void Reset() { m_samples.clear(); }
    void SetQpcFrequency(uint64_t ticksPerSecond) { if (ticksPerSecond) m_frequency = ticksPerSecond; }
    void Add(const LatencySample& sample);
    // Samples within `seconds` of the newest one (input and clicks over a longer span:
    // they only come when the user moves or clicks).
    LatencySummary Summary() const;
    bool Empty() const { return m_samples.empty(); }

private:
    double m_seconds;
    uint64_t m_frequency = 10'000'000;
    std::deque<LatencySample> m_samples;
};

// The overlay's latency row: PC latency when the game reports it, then input lag
// (while input tracking is on and input arrives), then render lag. `current` is the
// session's choice so far (Count: none); the choice only ever moves up that list, so
// the row doesn't flip between input and render lag when the mouse stops.
LatencyMetric OsdLatencyChoice(const LatencySummary& live, LatencyMetric current = LatencyMetric::Count);

// Whether a change is worth coloring: at least 0.5 ms and 5% of the before value.
bool LatencyChangeMatters(double before, double after);

// "12.3 ms", or "—" for a negative value.
std::wstring FormatLatencyMs(double ms);
// The change from `before` to `after`: "+1.4 ms", "−0.3 ms", "±0.0 ms"; "—" when either is missing.
std::wstring FormatLatencyDelta(double before, double after);

// A note under the comparison when the two sides are not like for like (frame
// rates more than 3% apart change latency on their own). Empty when they match.
std::wstring LatencyFairnessNote(const LatencySummary& before, const LatencySummary& after);

// Manual before/after recordings last this long.
constexpr double kLatencyRecordSeconds = 10.0;

} // namespace spikebuster::core
