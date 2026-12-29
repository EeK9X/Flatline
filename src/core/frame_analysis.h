// SpikeBuster core: frame-time analysis (Phase 1 Analyzer).
//
// Input rows are the per-frame metrics PresentMon 2.6.1 computes (the same
// values its console tool writes to CSV): MsBetweenPresents,
// MsBetweenDisplayChange and MsUntilDisplayed, keyed by the present's CPU start
// time in QPC ticks. The Windows collector produces them with PresentMon's own
// metrics calculator, and ParsePresentMonCsv reads them back from a PresentMon
// CSV, so both sides of a comparison are analyzed by exactly the same code.
//
// No Windows headers: this file builds and is unit tested on any platform.
#pragma once

#include <algorithm>
#include "frame_gen.h"

#include <cstddef>
#include <cstdint>
#include <iosfwd>
#include <map>
#include <string>
#include <unordered_map>
#include <vector>

namespace spikebuster::core {

// Classification bits set by FrameAnalyzer::Add on each displayed frame.
enum FrameFlag : uint16_t {
    kFrameRated = 1 << 0,     // Enough history to judge flatness, spikes and swings.
    kFrameFlat = 1 << 1,      // Display interval within tolerance of the recent median.
    kFrameSpike = 1 << 2,     // Display interval much longer than the recent median.
    kFrameSwing = 1 << 3,     // Start of a sustained refresh-rate change (see AnalyzerConfig::swingRatio).
    kFrameLfc = 1 << 4,       // Display interval longer than the VRR minimum allows (LFC active).
    kFrameLfcEntry = 1 << 5,  // First frame of an LFC stretch (one LFC crossing).
    kFrameLowRate = 1 << 6,   // Refresh rate below the low-rate threshold (QD-OLED gamma risk).
    // A gap of AnalyzerConfig::pauseMs or more (loading screen, Alt-Tab, a menu that stops
    // drawing): left out of every statistic and counted on its own (FrameStats::pauses).
    kFramePause = 1 << 7,
    // Start of an uneven-pacing episode: display intervals flipping short, long, short
    // (e.g. 16 / 33 / 16 ms) at least unevenMinFlips times in a row (after Stuttometer's
    // cadence judder check, GPL-3.0, github.com/xdr0p/stuttometer).
    kFrameUnevenEntry = 1 << 8,
    // 1.72: set by the caller, kept by Add. The game's frame went to a window that
    // Flatline's motion clarity window covered (MarkCoveredFrames): it was handed
    // over, not shown, so it counts as neither displayed nor dropped.
    kFrameCovered = 1 << 9,
};

struct FrameRecord {
    uint64_t presentQpc = 0;          // CPU start of the present (PresentMon TimeInQPC / CPUStartQPC).
    uint64_t swapChain = 0;           // Swap chain address.
    float msBetweenPresents = 0;      // 0 when unknown.
    float msBetweenDisplayChange = 0; // 0 when not displayed or no previous display.
    float msUntilDisplayed = 0;       // 0 when the frame was not displayed (dropped).
    float msGpuBusy = 0;              // GPU busy time for this frame; 0 when not tracked.
    uint16_t flags = 0;               // FrameFlag bits.

    bool Displayed() const { return msUntilDisplayed > 0; }
};

struct AnalyzerConfig {
    double vrrMinHz = 48.0;          // Bottom of the display's VRR range; below it LFC doubles frames.
    // When the display's refresh rate is known (> 0), LFC is rated with the NVIDIA
    // driver's own multiplier choice (core/gsync.h) on its running frame-time
    // estimate, so frames count as doubled where the driver really doubles them
    // (52.5 FPS at 144 Hz by default), not only below vrrMinHz.
    double lfcMaxHz = 0;
    uint32_t lfcFrameSplit = 0x80000055;   // vrrFrameSplitBehavior in effect.
    double lowRateHz = 80.0;         // Below this, QD-OLED gamma spikes become frequent.
    double flatToleranceMs = 0.5;    // How far from the median still counts as flat.
    double spikeRatio = 1.5;         // Spike: interval > ratio x recent median ...
    double spikeMinExtraMs = 2.0;    // ... and at least this much longer than it.
    // Swing: the average of the last swingFrames intervals moves more than 10%
    // away from the rolling mean of the last referenceFrames. Frame-to-frame jitter that averages out
    // (7.3 / 9.3 / 7.3 ms at 120 fps) is not a swing: the panel's brightness
    // follows the refresh rate over several frames, not single frames.
    double swingRatio = 0.10;
    size_t swingFrames = 4;
    size_t referenceFrames = 120;    // Frames in the rolling median.
    size_t minReferenceFrames = 8;   // Frames needed before a frame is rated.
    // Pause: a gap this long or longer is not gameplay. After it the rolling history starts
    // over, so the first frames of a new scene aren't judged against the old one.
    double pauseMs = 2000.0;
    // Uneven pacing: a flip is a change of at least unevenSwingRatio x the rolling mean, in
    // the opposite direction from the previous change. unevenMinFlips flips in a row start an
    // episode; it ends after unevenGapMs of display time without a flip. VRR jitter (about
    // 10%) stays far below the threshold.
    double unevenSwingRatio = 0.5;
    int unevenMinFlips = 3;
    double unevenGapMs = 500.0;
    // Stats() is asked for again and again while frames arrive: keep the session's statistics up to date in Add,
    // which costs it some time and memory. Off: Stats() goes through every frame.
    bool keepSessionStats = false;
};

// Whether a frame time is a spike (a stutter) next to the median of the frames before it, and the frame time where that starts.
inline bool IsSpike(double ms, double medianMs, const AnalyzerConfig& config = {}) {
    return ms > medianMs * config.spikeRatio && ms - medianMs >= config.spikeMinExtraMs;
}
inline double SpikeLimitMs(double medianMs, const AnalyzerConfig& config = {}) {
    return std::max(medianMs * config.spikeRatio, medianMs + config.spikeMinExtraMs);
}

// 1.72: while Flatline's motion clarity window covers the game, the game's own frames are handed to
// Flatline and never shown themselves, so the display timing PresentMon gives
// them (most "dropped", a "display rate" of 11 Hz, "In LFC 100%") says nothing
// about the screen. Marks them kFrameCovered and clears their display timing.
void MarkCoveredFrames(std::vector<FrameRecord>& frames);

enum class FlickerRisk { Unknown, Low, Moderate, High };
const wchar_t* FlickerRiskName(FlickerRisk risk);

struct FrameStats {
    uint64_t swapChain = 0;      // Swap chain the statistics describe.
    size_t frames = 0;           // Rows (presents) in the range.
    size_t displayed = 0;
    size_t dropped = 0;
    size_t covered = 0;          // 1.72: under Flatline's motion clarity window (kFrameCovered).
    double seconds = 0;          // First to last present.

    // Present cadence (what the game submits): from MsBetweenPresents.
    size_t presentIntervals = 0;
    double avgFrameTimeMs = 0;
    double avgFps = 0;           // 1000 / average frame time, as PresentMon reports it.
    double p50FrameTimeMs = 0;
    double p99FrameTimeMs = 0;
    double p999FrameTimeMs = 0;
    double maxFrameTimeMs = 0;
    double low1Fps = 0;          // 1000 / 99th percentile frame time.
    double low01Fps = 0;         // 1000 / 99.9th percentile frame time.

    // Display cadence (what drives the TV's refresh rate): from MsBetweenDisplayChange.
    size_t displayIntervals = 0;
    double avgDisplayIntervalMs = 0;
    double avgDisplayFps = 0;
    double medianDisplayIntervalMs = 0;
    double p99DisplayIntervalMs = 0;
    double stdDevDisplayMs = 0;
    double displayLow1Fps = 0;

    // Flatness and flicker.
    size_t rated = 0;
    size_t flat = 0;
    double flatnessPct = 0;      // flat / rated, 0..100.
    size_t spikes = 0;
    size_t swings = 0;           // Sustained refresh-rate changes (entries, not frames).
    double swingsPerMinute = 0;
    size_t lfcCrossings = 0;
    double lfcTimePct = 0;       // Share of display time spent in LFC.
    double lowRateTimePct = 0;   // Share of display time below lowRateHz.
    int flickerScore = 0;        // 0..100, higher is worse.
    FlickerRisk flickerRisk = FlickerRisk::Unknown;

    // Pauses (kFramePause), left out of everything above except frames and seconds.
    size_t pauses = 0;
    double pauseSeconds = 0;
    // Uneven-pacing episodes (kFrameUnevenEntry).
    size_t unevenEpisodes = 0;
    double unevenPerMinute = 0;  // Per minute of display time.
};

// Linear-interpolated percentile (p in 0..1) of unsorted values. 0 when empty.
double Percentile(std::vector<float> values, double p);

class FrameAnalyzer {
public:
    explicit FrameAnalyzer(AnalyzerConfig config = {});

    void Reset();
    void SetQpcFrequency(uint64_t ticksPerSecond) { m_qpcFrequency = ticksPerSecond; }
    uint64_t QpcFrequency() const { return m_qpcFrequency; }
    const AnalyzerConfig& Config() const { return m_config; }
    // Display refresh and frame-split value for the LFC model; takes effect from the next frame.
    void SetLfcModel(double maxHz, uint32_t frameSplit) { m_config.lfcMaxHz = maxHz; m_config.lfcFrameSplit = frameSplit; }
    // Low-rate threshold (QD-OLED gamma risk); 0 turns it off, as while motion clarity
    // runs: the TV then refreshes at its full rate whatever the game's frame rate.
    void SetLowRateHz(double hz) { m_config.lowRateHz = hz; }

    // Classifies the frame against its swap chain's recent history and stores it.
    void Add(FrameRecord frame);

    const std::vector<FrameRecord>& Frames() const { return m_frames; }
    bool Truncated() const { return m_truncated; }
    size_t MaxFrames() const { return m_maxFrames; }
    void SetMaxFrames(size_t maxFrames) { m_maxFrames = maxFrames; }

    // Session span in seconds (first to last present across all swap chains).
    double SessionSeconds() const;

    // Whole session, or the last `seconds` before the newest frame.
    FrameStats Stats() const;
    FrameStats RecentStats(double seconds) const;
    // Frames whose present time is in [beginQpc, endQpc]. swapChain 0 picks the busiest.
    FrameStats StatsBetween(uint64_t beginQpc, uint64_t endQpc, uint64_t swapChain = 0) const;

    // Frames of the busiest swap chain in the last `seconds`, oldest first.
    std::vector<FrameRecord> RecentFrames(double seconds) const;

private:
    struct ChainState {
        std::vector<float> history;   // Insertion order (ring).
        double historySum = 0;
        size_t next = 0;
        std::vector<float> sorted;
        float previous = 0;
        bool inLfc = false;
        double lfcEstimate = 0;        // Driver-style running frame-time estimate (ms).
        int lfcMultiplier = 1;
        int lfcHitchCooldown = 0;
        std::vector<float> recent;    // Last swingFrames intervals (ring).
        size_t recentNext = 0;
        bool inSwing = false;
        float lastDelta = 0;          // Previous large change (uneven pacing); 0 = none.
        int flips = 0;                // Flips in a row.
        bool inUneven = false;
        double sinceFlipMs = 0;       // Display time since the last flip, while in an episode.
    };

    // What the statistics of one swap chain are made of, added up frame by frame.
    struct Totals {
        FrameStats counts;            // Its counters, the longest frame and the pauses; the rest is worked out at the end.
        double frameTimeSum = 0, displaySum = 0, displaySquares = 0, lfcTime = 0, lowRateTime = 0;
        uint64_t firstQpc = UINT64_MAX, lastQpc = 0;
        void Add(const FrameRecord& frame);
    };
    // The whole session's, kept up to date by Add (AnalyzerConfig::keepSessionStats), so Stats() costs the same
    // after hours as after a minute. Times are whole clock ticks, so a session has few different ones and counting them keeps the percentiles exact.
    struct SessionTotals : Totals {
        std::map<float, size_t> frameTimes, displayIntervals;   // How many frames had each time.
        void Add(const FrameRecord& frame);
        void ForgetTimes(const FrameRecord& frame);
    };

    void DropOldest(size_t count);
    // The last `seconds` before the newest frame: from the returned index on, frames presented at or after cutoffQpc.
    size_t RecentBegin(double seconds, uint64_t& cutoffQpc) const;
    uint64_t BusiestChain(size_t begin, uint64_t beginQpc, uint64_t endQpc) const;   // 0 when there are no frames.
    FrameStats Summarize(size_t begin, uint64_t beginQpc, uint64_t endQpc, uint64_t swapChain) const;
    template <typename PercentileOf> FrameStats Finish(const Totals& totals, PercentileOf percentile) const;

    AnalyzerConfig m_config;
    uint64_t m_qpcFrequency = 10'000'000;
    std::vector<FrameRecord> m_frames;
    std::unordered_map<uint64_t, ChainState> m_chains;
    std::unordered_map<uint64_t, SessionTotals> m_session;   // By swap chain.
    size_t m_maxFrames = 4'000'000;   // About 8 hours at 138 fps, 128 MB.
    bool m_truncated = false;
};

// Overlay / RTSS line, e.g.
// "FRAMES   138.0 fps · 1% low 131.2 · flat 97.4% · spikes 3 · LFC 0 · flicker LOW".
std::wstring FrameSummaryLine(const FrameStats& stats);

// Multi-line text for the Analyzer page.
// `gen` adds a line on frame generation once it has readings (2.03).
std::wstring FrameStatsReport(const FrameStats& stats, const wchar_t* title, const FrameGenSummary& gen = {});

// The same statistics as label/value rows for the Analyzer table. Always
// kFrameStatsRowCount rows in the same order; values are "—" when unknown.
constexpr size_t kFrameStatsRowCount = 13;
struct FrameStatsRow {
    const wchar_t* label;
    std::wstring value;
};
std::vector<FrameStatsRow> FrameStatsRows(const FrameStats& stats, const FrameGenSummary& gen = {});

// Per-frame CSV export. Column names follow PresentMon where the value is the same.
// RealFps and GeneratedFps are the readings of the second the frame is in, not a label for the frame.
void WriteFramesCsv(std::ostream& out, const std::vector<FrameRecord>& frames, uint64_t qpcFrequency,
    const std::string& application, uint32_t processId, const std::vector<FrameGenSample>& gen = {});

// Session log: one CSV row per session, appended to sessions.csv.
struct SessionInfo {
    std::string startedLocal;    // "2026-11-05 21:14:03"
    std::string application;     // "ff7remake_.exe"
    uint32_t processId = 0;
    bool truncated = false;
};
std::string SessionLogHeader();
std::string SessionLogRow(const SessionInfo& session, const FrameStats& stats, const FrameGenSummary& gen = {});

// Reads a PresentMon 2.x console CSV written with --qpc_time. Needs the columns
// SwapChainAddress, TimeInQPC or CPUStartQPC, MsBetweenPresents, MsBetweenDisplayChange
// and MsUntilDisplayed. Returns false and sets error when the file cannot be used.
bool ParsePresentMonCsv(std::istream& in, std::vector<FrameRecord>& frames, std::string& error);

// Compares SpikeBuster's own measurements with a PresentMon capture of the same run,
// over exactly the time range and swap chain the PresentMon capture covers.
struct PresentMonComparison {
    FrameStats ours;
    FrameStats presentMon;
    double frameCountDiffPct = 0;
    double avgFpsDiffPct = 0;
    double avgDisplayFpsDiffPct = 0;
    double p99FrameTimeDiffPct = 0;
    double p99DisplayDiffPct = 0;
    bool usable = false;   // Both sides have frames for the same swap chain.
    bool match = false;    // All differences within tolerance.
};
PresentMonComparison CompareWithPresentMon(const FrameAnalyzer& ours, const std::vector<FrameRecord>& presentMon);
std::wstring ComparisonReport(const PresentMonComparison& comparison);

} // namespace spikebuster::core
