#include "check.h"

#include "core/frame_analysis.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <random>
#include <sstream>

using namespace spikebuster::core;

namespace {

constexpr uint64_t kFrequency = 10'000'000; // 10 MHz, the usual Windows QPC rate.
constexpr uint64_t kChain = 0x1A2B3C;

bool Near(double a, double b, double tolerance = 1e-6) { return std::fabs(a - b) <= tolerance; }

// Appends frames with the given intervals (ms) to the analyzer, displayed, one swap chain.
void Feed(FrameAnalyzer& analyzer, uint64_t& qpc, const std::vector<double>& intervals, uint64_t chain = kChain) {
    for (double ms : intervals) {
        qpc += static_cast<uint64_t>(std::llround(ms * kFrequency / 1000.0));
        FrameRecord f;
        f.presentQpc = qpc;
        f.swapChain = chain;
        f.msBetweenPresents = static_cast<float>(ms);
        f.msBetweenDisplayChange = static_cast<float>(ms);
        f.msUntilDisplayed = 5.0f;
        analyzer.Add(f);
    }
}

std::vector<double> Repeat(double ms, size_t count) { return std::vector<double>(count, ms); }

} // namespace

TEST(PercentileInterpolatesLikeNumpy) {
    CHECK(Near(Percentile({}, 0.5), 0));
    CHECK(Near(Percentile({4.0f}, 0.99), 4));
    CHECK(Near(Percentile({1, 2, 3, 4}, 0.5), 2.5));
    CHECK(Near(Percentile({4, 1, 3, 2}, 0.0), 1));
    CHECK(Near(Percentile({4, 1, 3, 2}, 1.0), 4));
    CHECK(Near(Percentile({10, 20, 30, 40, 50}, 0.25), 20));
    CHECK(Near(Percentile({1, 2, 3, 4, 5, 6, 7, 8, 9, 10}, 0.99), 9.91, 1e-5));
}

TEST(SteadyFramesAreFlatWithLowRisk) {
    FrameAnalyzer analyzer;
    analyzer.SetQpcFrequency(kFrequency);
    uint64_t qpc = 1'000'000;
    Feed(analyzer, qpc, Repeat(7.25, 1000));
    const auto s = analyzer.Stats();
    CHECK_EQ(s.frames, size_t(1000));
    CHECK_EQ(s.displayed, size_t(1000));
    CHECK_EQ(s.dropped, size_t(0));
    CHECK_EQ(s.swapChain, kChain);
    CHECK(Near(s.avgFrameTimeMs, 7.25, 1e-4));
    CHECK(Near(s.avgFps, 1000.0 / 7.25, 1e-2));
    CHECK(Near(s.p99FrameTimeMs, 7.25, 1e-4));
    CHECK(Near(s.stdDevDisplayMs, 0, 1e-3));
    CHECK_EQ(s.rated, size_t(1000 - 8));
    CHECK(Near(s.flatnessPct, 100));
    CHECK_EQ(s.spikes, size_t(0));
    CHECK_EQ(s.swings, size_t(0));
    CHECK_EQ(s.lfcCrossings, size_t(0));
    CHECK_EQ(s.flickerScore, 0);
    CHECK(s.flickerRisk == FlickerRisk::Low);
    CHECK(Near(s.seconds, 999 * 7.25 / 1000.0, 1e-4));
}

TEST(SpikesAreCountedAgainstTheRecentMedian) {
    FrameAnalyzer analyzer;
    analyzer.SetQpcFrequency(kFrequency);
    uint64_t qpc = 0;
    Feed(analyzer, qpc, Repeat(7.25, 200));
    Feed(analyzer, qpc, {30.0});            // stall: spike and an LFC crossing (48 Hz floor = 20.8 ms)
    Feed(analyzer, qpc, Repeat(7.25, 200));
    Feed(analyzer, qpc, {9.0});             // 1.75 ms long: below the 2 ms minimum, not a spike
    Feed(analyzer, qpc, Repeat(7.25, 200));
    const auto s = analyzer.Stats();
    CHECK_EQ(s.spikes, size_t(1));
    CHECK_EQ(s.lfcCrossings, size_t(1));
    // One swing: the 30 ms stall moves the short average far from the median.
    // The 9 ms frame moves it by 6%, under the 10% threshold.
    CHECK_EQ(s.swings, size_t(1));
    CHECK_EQ(s.flat, s.rated - 2);
}

TEST(LfcCrossingsCountEntriesNotFrames) {
    AnalyzerConfig config;
    config.vrrMinHz = 48;
    FrameAnalyzer analyzer(config);
    analyzer.SetQpcFrequency(kFrequency);
    uint64_t qpc = 0;
    Feed(analyzer, qpc, Repeat(16.0, 50));
    Feed(analyzer, qpc, Repeat(25.0, 40));   // 40 Hz: inside LFC for 40 frames
    Feed(analyzer, qpc, Repeat(16.0, 50));
    Feed(analyzer, qpc, Repeat(22.0, 10));   // second LFC stretch
    Feed(analyzer, qpc, Repeat(16.0, 50));
    const auto s = analyzer.Stats();
    CHECK_EQ(s.lfcCrossings, size_t(2));
    const double total = 150 * 16.0 + 40 * 25.0 + 10 * 22.0;
    CHECK(Near(s.lfcTimePct, (40 * 25.0 + 10 * 22.0) / total * 100.0, 1e-3));
    // Everything here is below 80 Hz.
    CHECK(Near(s.lowRateTimePct, 100.0, 1e-6));
    CHECK(s.flickerRisk == FlickerRisk::High || s.flickerRisk == FlickerRisk::Moderate);
}

TEST(FrameToFrameJitterIsNotASwing) {
    // The user's FFVII Remake case: about 120 fps with ±1 ms jitter. Not flat,
    // but the refresh rate does not move over several frames, so no swings.
    FrameAnalyzer analyzer;
    analyzer.SetQpcFrequency(kFrequency);
    uint64_t qpc = 0;
    std::vector<double> jitter;
    for (int i = 0; i < 6000; ++i) jitter.push_back(8.33 + ((i * 7919) % 21 - 10) / 10.0); // 7.33 .. 9.33 ms
    Feed(analyzer, qpc, jitter);
    const auto s = analyzer.Stats();
    CHECK(s.flatnessPct < 60);
    CHECK_EQ(s.swings, size_t(0));
    CHECK(s.flickerRisk == FlickerRisk::Low);
}

TEST(AlternatingFramesAreJitterNotSwings) {
    FrameAnalyzer analyzer;
    analyzer.SetQpcFrequency(kFrequency);
    uint64_t qpc = 0;
    std::vector<double> alternating;
    for (int i = 0; i < 600; ++i) alternating.push_back(i % 2 ? 7.0 : 9.5);
    Feed(analyzer, qpc, alternating);
    const auto s = analyzer.Stats();
    CHECK(s.flatnessPct < 5);
    CHECK_EQ(s.swings, size_t(0));
}

TEST(SustainedRateChangesRaiseFlickerRisk) {
    // 120 fps and 90 fps alternating every half second: the refresh rate really moves.
    FrameAnalyzer analyzer;
    analyzer.SetQpcFrequency(kFrequency);
    uint64_t qpc = 0;
    for (int block = 0; block < 120; ++block) Feed(analyzer, qpc, Repeat(block % 2 ? 11.1 : 8.33, 54));
    const auto s = analyzer.Stats();
    CHECK(s.swings >= 100);
    CHECK(s.swingsPerMinute >= 30);
    CHECK(s.flickerScore >= 45);
    CHECK(s.flickerRisk != FlickerRisk::Low);
}

TEST(DroppedFramesAndBusiestSwapChain) {
    FrameAnalyzer analyzer;
    analyzer.SetQpcFrequency(kFrequency);
    uint64_t qpc = 0;
    Feed(analyzer, qpc, Repeat(10.0, 100));
    uint64_t otherQpc = 0;
    Feed(analyzer, otherQpc, Repeat(100.0, 10), 0x99);
    FrameRecord dropped;
    dropped.presentQpc = qpc + 50'000;
    dropped.swapChain = kChain;
    dropped.msBetweenPresents = 5.0f;
    analyzer.Add(dropped);
    const auto s = analyzer.Stats();
    CHECK_EQ(s.swapChain, kChain);
    CHECK_EQ(s.frames, size_t(101));
    CHECK_EQ(s.dropped, size_t(1));
    CHECK_EQ(s.displayIntervals, size_t(100));
    CHECK_EQ(s.presentIntervals, size_t(101));
    const auto other = analyzer.StatsBetween(0, UINT64_MAX, 0x99);
    CHECK_EQ(other.frames, size_t(10));
}

TEST(RecentStatsCoverOnlyTheWindow) {
    FrameAnalyzer analyzer;
    analyzer.SetQpcFrequency(kFrequency);
    uint64_t qpc = 0;
    Feed(analyzer, qpc, Repeat(20.0, 1000));  // 20 s at 50 fps
    Feed(analyzer, qpc, Repeat(10.0, 1000));  // 10 s at 100 fps
    const auto recent = analyzer.RecentStats(5.0);
    CHECK(Near(recent.avgFps, 100.0, 1e-3));
    CHECK(recent.frames >= 500 && recent.frames <= 502);
    const auto frames = analyzer.RecentFrames(5.0);
    CHECK_EQ(frames.size(), recent.frames);
    CHECK(Near(analyzer.Stats().avgFps, 2000.0 / 30.0, 1e-2));
    CHECK(Near(analyzer.SessionSeconds(), 29.98, 1e-6));
}

TEST(TruncationKeepsNewestFrames) {
    FrameAnalyzer analyzer;
    analyzer.SetQpcFrequency(kFrequency);
    analyzer.SetMaxFrames(100);
    uint64_t qpc = 0;
    Feed(analyzer, qpc, Repeat(10.0, 250));
    CHECK(analyzer.Truncated());
    CHECK(analyzer.Frames().size() <= 100);
    CHECK_EQ(analyzer.Frames().back().presentQpc, qpc);
}

AnalyzerConfig KeepsSessionStats() {
    AnalyzerConfig config;
    config.keepSessionStats = true;
    return config;
}

// 2.10: the session's statistics are added up as frames arrive. They must be the ones a pass over every frame
// gives (StatsBetween still does that), and must not take longer the longer the game runs.
TEST(SessionStatsMatchAPassOverEveryFrame) {
    FrameAnalyzer analyzer(KeepsSessionStats());
    analyzer.SetQpcFrequency(kFrequency);
    analyzer.SetMaxFrames(20'000);   // Reached twice below: the dropped frames leave the statistics too.
    std::mt19937 random(210);
    uint64_t qpc = 0;
    auto check = [&] {
        const auto kept = analyzer.Stats(), pass = analyzer.StatsBetween(0, UINT64_MAX);
        CHECK_EQ(kept.swapChain, pass.swapChain);
        CHECK_EQ(kept.frames, pass.frames);
        CHECK_EQ(kept.seconds, pass.seconds);
        CHECK_EQ(kept.p50FrameTimeMs, pass.p50FrameTimeMs);
        CHECK_EQ(kept.p99FrameTimeMs, pass.p99FrameTimeMs);
        CHECK_EQ(kept.p999FrameTimeMs, pass.p999FrameTimeMs);
        CHECK_EQ(kept.medianDisplayIntervalMs, pass.medianDisplayIntervalMs);
        CHECK_EQ(kept.p99DisplayIntervalMs, pass.p99DisplayIntervalMs);
        CHECK_EQ(kept.stdDevDisplayMs, pass.stdDevDisplayMs);
        CHECK_EQ(kept.pauses, pass.pauses);
        CHECK_EQ(kept.dropped, pass.dropped);
        CHECK_EQ(kept.flickerScore, pass.flickerScore);
        CHECK_EQ(SessionLogRow({}, kept), SessionLogRow({}, pass));
        CHECK_EQ(FrameStatsReport(kept, L"Session"), FrameStatsReport(pass, L"Session"));
    };
    check();
    for (int i = 0; i < 42'000; ++i) {
        const auto ticks = 60'000 + random() % 40'000 + (random() % 100 == 0 ? 200'000 : 0) + (random() % 9'000 == 0 ? 25'000'000 : 0);
        qpc += ticks;
        FrameRecord f;
        f.presentQpc = qpc;
        f.swapChain = i < 200 ? i % 2 : random() % 5 ? 7 : 3;   // First as many of one as of the other.
        f.msBetweenPresents = static_cast<float>(ticks / 10'000.0);
        const bool shown = random() % 50 != 0;
        f.msBetweenDisplayChange = shown ? static_cast<float>((60'000 + random() % 40'000) / 10'000.0) : 0;
        f.msUntilDisplayed = shown ? 5.0f : 0;
        analyzer.Add(f);
        if (i < 12 || i % 6'000 == 199) check();
    }
    CHECK(analyzer.Truncated());
    check();
}

TEST(SessionStatsStayQuickInALongSession) {
    FrameAnalyzer analyzer(KeepsSessionStats());
    analyzer.SetQpcFrequency(kFrequency);
    std::mt19937 random(210);
    uint64_t qpc = 0;
    std::vector<double> intervals(400'000);   // Almost an hour at 120 fps.
    for (double& ms : intervals) ms = 7.0 + (random() % 20'000) / 10'000.0;
    Feed(analyzer, qpc, intervals);
    auto quickest = [](auto stats) {
        double best = 1e9;
        for (int i = 0; i < 3; ++i) {
            const auto start = std::chrono::steady_clock::now();
            CHECK_EQ(stats().frames, size_t(400'000));
            best = std::min(best, std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count());
        }
        return best;
    };
    const double kept = quickest([&] { return analyzer.Stats(); });
    const double pass = quickest([&] { return analyzer.StatsBetween(0, UINT64_MAX); });
    CHECK(kept * 4 < pass);
    // Nor may the frame that reaches the limit, where the oldest ones go: counting all the others again took over a
    // second in a session of eight hours.
    analyzer.SetMaxFrames(400'000);
    const auto start = std::chrono::steady_clock::now();
    Feed(analyzer, qpc, {8.0});
    CHECK(analyzer.Truncated());
    const std::chrono::duration<double, std::milli> atTheLimit = std::chrono::steady_clock::now() - start;
    CHECK(atTheLimit.count() < pass * 4);
}

TEST(SummaryLineAndReport) {
    FrameAnalyzer analyzer;
    analyzer.SetQpcFrequency(kFrequency);
    CHECK_EQ(FrameSummaryLine(analyzer.Stats()), std::wstring(L"FRAMES   waiting for frame data"));
    uint64_t qpc = 0;
    Feed(analyzer, qpc, Repeat(8.0, 500));
    CHECK_EQ(FrameSummaryLine(analyzer.Stats()),
        std::wstring(L"FRAMES   125.0 fps · 1% low 125.0 · flat 100.0% · spikes 0 · LFC 0 · flicker LOW"));
    const auto report = FrameStatsReport(analyzer.Stats(), L"Session");
        CHECK(report.find(L"Session\nFrames: 500 in 4.0 s\n") == 0);
    // Every line stays short enough for the two-column layout.
    std::wstringstream lines(report); std::wstring line; size_t count = 0;
    while (std::getline(lines, line)) { CHECK(line.size() <= 40); ++count; }
    CHECK_EQ(count, size_t(11));
    CHECK(report.find(L"Flicker risk: LOW (0/100)") != std::wstring::npos);
}

TEST(StatsRowsForTable) {
    FrameAnalyzer analyzer;
    analyzer.SetQpcFrequency(kFrequency);
    auto rows = FrameStatsRows(analyzer.Stats());
    CHECK_EQ(rows.size(), kFrameStatsRowCount);
    CHECK_EQ(rows[0].value, std::wstring(L"\u2014"));
    uint64_t qpc = 0;
    Feed(analyzer, qpc, Repeat(8.0, 500));
    rows = FrameStatsRows(analyzer.Stats());
    CHECK_EQ(rows.size(), kFrameStatsRowCount);
    CHECK_EQ(rows[0].value, std::wstring(L"500 in 4.0 s"));
    CHECK_EQ(rows[2].value, std::wstring(L"125.0 fps"));
    CHECK_EQ(rows[10].value, std::wstring(L"0 / 0"));
    CHECK_EQ(rows[12].value, std::wstring(L"LOW (0/100)"));
    for (const auto& row : rows) CHECK(row.value.size() <= 22);
}

TEST(FramesCsvHasPresentMonStyleColumns) {
    FrameAnalyzer analyzer;
    analyzer.SetQpcFrequency(kFrequency);
    uint64_t qpc = 1000;
    Feed(analyzer, qpc, Repeat(10.0, 2));
    FrameRecord dropped;
    dropped.presentQpc = qpc + 100'000;
    dropped.swapChain = kChain;
    dropped.msBetweenPresents = 10.0f;
    analyzer.Add(dropped);
    std::ostringstream out;
    WriteFramesCsv(out, analyzer.Frames(), kFrequency, "game, deluxe.exe", 42);
    std::istringstream lines(out.str());
    std::string header, first, second, third;
    std::getline(lines, header); std::getline(lines, first); std::getline(lines, second); std::getline(lines, third);
    CHECK(header.rfind("Application,ProcessID,SwapChainAddress,TimeInQPC,TimeInSeconds,MsBetweenPresents,MsBetweenDisplayChange,MsUntilDisplayed,Dropped", 0) == 0);
    CHECK_EQ(first, std::string("\"game, deluxe.exe\",42,0x1A2B3C,101000,0.000000,10.0000,10.0000,5.0000,0,0,0,0,0,0,0,0,0,0,NA,NA"));
    CHECK(second.rfind("\"game, deluxe.exe\",42,0x1A2B3C,201000,0.010000,", 0) == 0);
    CHECK(third.find(",NA,NA,1,") != std::string::npos);
}

TEST(SessionLogRowMatchesHeader) {
    FrameAnalyzer analyzer;
    analyzer.SetQpcFrequency(kFrequency);
    uint64_t qpc = 0;
    Feed(analyzer, qpc, Repeat(8.0, 300));
    SessionInfo info{"2026-11-05 21:14:03", "ff7remake_.exe", 1234, false};
    const auto header = SessionLogHeader();
    const auto row = SessionLogRow(info, analyzer.Stats());
    auto commas = [](const std::string& text) { size_t n = 0; for (char c : text) n += c == ','; return n; };
    CHECK_EQ(commas(row), commas(header));
    CHECK(row.rfind("2026-11-05 21:14:03,ff7remake_.exe,1234,2.4,300,0,125.00,", 0) == 0);
    CHECK(row.find(",LOW,0,0,0,0.0,NA,NA,NA\n") != std::string::npos);
}

namespace {

// A trimmed PresentMon 2.6.1 console CSV (default metrics, --qpc_time).
const char* kPresentMonCsv =
    "Application,ProcessID,SwapChainAddress,PresentRuntime,SyncInterval,PresentFlags,AllowsTearing,PresentMode,"
    "TimeInQPC,MsBetweenSimulationStart,MsBetweenPresents,MsBetweenDisplayChange,MsInPresentAPI,MsRenderPresentLatency,"
    "MsUntilDisplayed,CPUStartQPC,MsBetweenAppStart,MsCPUBusy,MsCPUWait\r\n"
    "ff7remake_.exe,1234,0x1A2B3C,DXGI,0,512,1,Hardware Composed: Independent Flip,1000,NA,7.2500,NA,0.1,3.2,9.5,1000,7.25,6.0,1.25\r\n"
    "ff7remake_.exe,1234,0x1A2B3C,DXGI,0,512,1,Hardware Composed: Independent Flip,73500,NA,7.2500,7.2500,0.1,3.2,9.5,73500,7.25,6.0,1.25\r\n"
    "ff7remake_.exe,1234,0x1A2B3C,DXGI,0,512,1,Hardware Composed: Independent Flip,146000,NA,7.2500,NA,0.1,3.2,NA,146000,7.25,6.0,1.25\r\n";

} // namespace

TEST(ParsesPresentMonConsoleCsv) {
    std::istringstream in(std::string("\xEF\xBB\xBF") + kPresentMonCsv);
    std::vector<FrameRecord> frames;
    std::string error;
    CHECK(ParsePresentMonCsv(in, frames, error));
    CHECK_EQ(frames.size(), size_t(3));
    CHECK_EQ(frames[0].presentQpc, uint64_t(1000));
    CHECK_EQ(frames[0].swapChain, kChain);
    CHECK(Near(frames[0].msBetweenPresents, 7.25));
    CHECK(Near(frames[0].msBetweenDisplayChange, 0));
    CHECK(frames[0].Displayed());
    CHECK(Near(frames[1].msBetweenDisplayChange, 7.25));
    CHECK(!frames[2].Displayed());
}

TEST(RejectsPresentMonCsvWithoutQpcTime) {
    std::istringstream in("Application,ProcessID,SwapChainAddress,TimeInSeconds,MsBetweenPresents\nx,1,0x1,0.5,7.0\n");
    std::vector<FrameRecord> frames;
    std::string error;
    CHECK(!ParsePresentMonCsv(in, frames, error));
    CHECK(error.find("--qpc_time") != std::string::npos);
    std::istringstream empty("");
    CHECK(!ParsePresentMonCsv(empty, frames, error));
}

TEST(ComparisonUsesPresentMonTimeRangeAndMatches) {
    FrameAnalyzer ours;
    ours.SetQpcFrequency(kFrequency);
    uint64_t qpc = 0;
    // SpikeBuster ran longer than PresentMon: 2 s of slower frames before and after.
    Feed(ours, qpc, Repeat(16.0, 125));
    const size_t start = ours.Frames().size();
    Feed(ours, qpc, Repeat(7.25, 2000));
    const size_t end = ours.Frames().size();
    Feed(ours, qpc, Repeat(16.0, 125));
    std::vector<FrameRecord> presentMon(ours.Frames().begin() + static_cast<std::ptrdiff_t>(start),
        ours.Frames().begin() + static_cast<std::ptrdiff_t>(end));
    const auto c = CompareWithPresentMon(ours, presentMon);
    CHECK(c.usable);
    CHECK(c.match);
    CHECK_EQ(c.ours.frames, size_t(2000));
    CHECK_EQ(c.presentMon.frames, size_t(2000));
    CHECK(Near(c.avgFpsDiffPct, 0));
    CHECK(ComparisonReport(c).rfind(L"MATCH", 0) == 0);
}

TEST(ComparisonFlagsDisagreement) {
    FrameAnalyzer ours;
    ours.SetQpcFrequency(kFrequency);
    uint64_t qpc = 0;
    Feed(ours, qpc, Repeat(7.25, 1000));
    std::vector<FrameRecord> presentMon = ours.Frames();
    for (auto& f : presentMon) { f.msBetweenPresents = 8.0f; f.msBetweenDisplayChange = 8.0f; }
    const auto c = CompareWithPresentMon(ours, presentMon);
    CHECK(c.usable);
    CHECK(!c.match);
    CHECK(ComparisonReport(c).rfind(L"DIFFERENT", 0) == 0);
    const auto none = CompareWithPresentMon(ours, {});
    CHECK(!none.usable);
}

// Golden numbers (1.56): a 60 fps game with one 33 ms stutter every 100 frames,
// against a reference computed outside Flatline (NumPy-style linear percentiles):
// mean 16.83366 ms, 59.4048 fps, p99 16.83366 ms, p99.9 33.333 ms, 10 spikes.
TEST(GoldenSixtyFpsWithStutters) {
    FrameAnalyzer analyzer;
    analyzer.SetQpcFrequency(kFrequency);
    uint64_t qpc = 1'000'000;
    std::vector<double> intervals;
    for (int i = 0; i < 1000; ++i) intervals.push_back(i % 100 == 50 ? 33.333 : 16.667);
    Feed(analyzer, qpc, intervals);
    const auto s = analyzer.Stats();
    CHECK(Near(s.avgFrameTimeMs, 16.83366, 1e-3));
    CHECK(Near(s.avgFps, 59.40479, 5e-3));
    CHECK(Near(s.p50FrameTimeMs, 16.667, 1e-3));
    CHECK(Near(s.p99FrameTimeMs, 16.83366, 2e-3));
    CHECK(Near(s.p999FrameTimeMs, 33.333, 1e-3));
    CHECK(Near(s.maxFrameTimeMs, 33.333, 1e-3));
    CHECK(Near(s.low01Fps, 1000.0 / 33.333, 5e-3));
    CHECK_EQ(s.spikes, size_t(10));
    CHECK_EQ(s.dropped, size_t(0));
}

// Stuttometer-style pause filter (1.61): a loading screen or Alt-Tab is not a stutter.
TEST(PausesAreLeftOutOfTheStatistics) {
    FrameAnalyzer analyzer;
    analyzer.SetQpcFrequency(kFrequency);
    uint64_t qpc = 0;
    Feed(analyzer, qpc, Repeat(8.0, 500));
    Feed(analyzer, qpc, {6000.0});   // A 6 s loading screen.
    Feed(analyzer, qpc, Repeat(8.0, 500));
    const auto s = analyzer.Stats();
    CHECK_EQ(s.frames, size_t(1001));
    CHECK_EQ(s.pauses, size_t(1));
    CHECK(Near(s.pauseSeconds, 6.0, 1e-3));
    CHECK(Near(s.maxFrameTimeMs, 8.0, 1e-4));
    CHECK(Near(s.low01Fps, 125.0, 1e-2));
    CHECK_EQ(s.spikes, size_t(0));
    CHECK(Near(s.flatnessPct, 100));
    CHECK(FrameStatsReport(s, L"Session").find(L"Pauses 1 (6.0 s)") != std::wstring::npos);
    const auto rows = FrameStatsRows(s);
    CHECK(rows[10].label == std::wstring(L"Uneven pacing / pauses"));
    CHECK(rows[10].value == std::wstring(L"0 / 1 (6.0 s)"));
    // A gap just under the cutoff is still a (huge) spike.
    FrameAnalyzer other;
    other.SetQpcFrequency(kFrequency);
    qpc = 0;
    Feed(other, qpc, Repeat(8.0, 500));
    Feed(other, qpc, {1900.0});
    CHECK_EQ(other.Stats().pauses, size_t(0));
    CHECK_EQ(other.Stats().spikes, size_t(1));
}

TEST(APauseStartsTheHistoryOver) {
    // A new scene at a different frame rate isn't judged against the old one.
    FrameAnalyzer analyzer;
    analyzer.SetQpcFrequency(kFrequency);
    uint64_t qpc = 0;
    Feed(analyzer, qpc, Repeat(8.0, 300));
    Feed(analyzer, qpc, {3000.0});
    Feed(analyzer, qpc, Repeat(16.0, 300));
    CHECK_EQ(analyzer.Stats().spikes, size_t(0));
    CHECK_EQ(analyzer.Stats().swings, size_t(0));
}

// Stuttometer-style uneven pacing (1.61): frame times flipping short, long, short.
TEST(UnevenPacingCountsEpisodesNotFrames) {
    FrameAnalyzer analyzer;
    analyzer.SetQpcFrequency(kFrequency);
    uint64_t qpc = 0;
    Feed(analyzer, qpc, Repeat(16.7, 200));
    for (int i = 0; i < 100; ++i) Feed(analyzer, qpc, {16.7, 33.3});   // 2 s of 16 / 33 judder.
    Feed(analyzer, qpc, Repeat(16.7, 120));                             // 2 s steady: the episode ends.
    for (int i = 0; i < 30; ++i) Feed(analyzer, qpc, {16.7, 33.3});
    const auto s = analyzer.Stats();
    CHECK_EQ(s.unevenEpisodes, size_t(2));
    CHECK(s.unevenPerMinute > 0);
    CHECK(FrameStatsReport(s, L"Session").find(L"Uneven pacing 2 ") != std::wstring::npos);
}

TEST(SteadyFramesAndVrrJitterAreNotUnevenPacing) {
    FrameAnalyzer steady;
    steady.SetQpcFrequency(kFrequency);
    uint64_t qpc = 0;
    Feed(steady, qpc, Repeat(16.7, 1000));
    CHECK_EQ(steady.Stats().unevenEpisodes, size_t(0));
    // VRR: about 10% frame-to-frame jitter, alternating, is normal.
    FrameAnalyzer vrr;
    vrr.SetQpcFrequency(kFrequency);
    qpc = 0;
    for (int i = 0; i < 1000; ++i) Feed(vrr, qpc, {8.0, 8.8});
    CHECK_EQ(vrr.Stats().unevenEpisodes, size_t(0));
    // One hitch and back (a single flip) isn't a pattern.
    FrameAnalyzer hitch;
    hitch.SetQpcFrequency(kFrequency);
    qpc = 0;
    Feed(hitch, qpc, Repeat(16.7, 200));
    Feed(hitch, qpc, {40.0});
    Feed(hitch, qpc, Repeat(16.7, 200));
    CHECK_EQ(hitch.Stats().unevenEpisodes, size_t(0));
}

TEST(AFewFramesAroundTheMotionWindowDontRateTheSession) {
    // 2.16: a session almost all under the motion clarity window took its display rate and flicker risk
    // from the few frames shown before the window came up. Both ways of adding up a session are checked.
    const auto session = [](bool keep, int shown, int covered) {
        AnalyzerConfig config;
        config.keepSessionStats = keep;
        FrameAnalyzer analyzer(config);
        analyzer.SetQpcFrequency(kFrequency);
        uint64_t qpc = 1'000'000;
        for (int i = 0; i < shown + covered; ++i) {
            qpc += static_cast<uint64_t>(std::llround(16.67 * kFrequency / 1000.0));
            FrameRecord f;
            f.presentQpc = qpc;
            f.swapChain = kChain;
            f.msBetweenPresents = 16.67f;
            f.msBetweenDisplayChange = i % 2 ? 6.94f : 26.4f;
            f.msUntilDisplayed = 5.0f;
            std::vector<FrameRecord> one{f};
            if (i >= shown) MarkCoveredFrames(one);
            analyzer.Add(one[0]);
        }
        return analyzer.Stats();
    };
    for (const bool keep : {false, true}) {
        const auto s = session(keep, 200, 5000);
        CHECK_EQ(s.frames, size_t(5200));
        CHECK(Near(s.avgFps, 60.0, 0.1));
        CHECK_EQ(s.displayIntervals, size_t(0));
        CHECK_EQ(s.swings + s.spikes + s.unevenEpisodes, size_t(0));
        CHECK(s.flickerRisk == FlickerRisk::Unknown);
        const auto text = FrameStatsReport(s, L"WHOLE SESSION");
        CHECK(text.find(L"Flicker risk") == std::wstring::npos);
        CHECK(text.find(L"not rated while Flatline's motion clarity window covers the game") != std::wstring::npos);
        CHECK(FrameStatsRows(s).back().value == L"\u2014");   // Analyzer tab: a dash.
        // Mostly without the window: rated as before.
        const auto open = session(keep, 5000, 200);
        CHECK_EQ(open.displayIntervals, size_t(5000));
        CHECK(open.flickerRisk != FlickerRisk::Unknown);
    }
}

TEST(CoveredFramesAreNeitherDroppedNorRatedOnTheDisplay) {
    // 1.72: under Flatline's motion clarity window the game's frames are handed over,
    // not shown: the 1.68 check reported "491 dropped", "Display 11.1 Hz", "In LFC 100%".
    FrameAnalyzer analyzer;
    analyzer.SetQpcFrequency(kFrequency);
    uint64_t qpc = 1'000'000;
    std::vector<FrameRecord> frames;
    for (int i = 0; i < 600; ++i) {
        qpc += static_cast<uint64_t>(std::llround(16.67 * kFrequency / 1000.0));
        FrameRecord f;
        f.presentQpc = qpc;
        f.swapChain = kChain;
        f.msBetweenPresents = 16.67f;
        if (i % 6 == 0) { f.msBetweenDisplayChange = 90.0f; f.msUntilDisplayed = 5.0f; }   // What PresentMon reports for a covered window.
        frames.push_back(f);
    }
    MarkCoveredFrames(frames);
    for (const auto& f : frames) analyzer.Add(f);
    const auto s = analyzer.Stats();
    CHECK_EQ(s.frames, size_t(600));
    CHECK_EQ(s.covered, size_t(600));
    CHECK_EQ(s.dropped, size_t(0));
    CHECK_EQ(s.displayed, size_t(0));
    CHECK(Near(s.avgFps, 60.0, 0.1));   // The game's own frame rate is still measured.
    CHECK(Near(s.lfcTimePct, 0.0));
    const auto text = FrameStatsReport(s, L"LAST 10 SECONDS");
    CHECK(text.find(L"dropped") == std::wstring::npos);
    CHECK(text.find(L"In LFC") == std::wstring::npos);
    CHECK(text.find(L"not rated while Flatline's motion clarity window covers the game") != std::wstring::npos);
    // Without the window: the same frames count as dropped, as before.
    FrameAnalyzer plain;
    plain.SetQpcFrequency(kFrequency);
    for (auto f : frames) { f.flags = 0; f.msUntilDisplayed = 0; plain.Add(f); }
    CHECK_EQ(plain.Stats().dropped, size_t(600));
    CHECK_EQ(plain.Stats().covered, size_t(0));
}
