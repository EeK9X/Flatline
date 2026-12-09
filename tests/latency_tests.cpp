#include "check.h"

#include "core/latency.h"
#include "core/text.h"

#include <cmath>
#include <limits>

using namespace spikebuster::core;

#define CHECK_NEAR(actual, expected, tolerance) CHECK(std::fabs((actual) - (expected)) <= (tolerance))

namespace {
LatencySample Frame(uint64_t qpc, float render, float present, float input = 0, float click = 0, float pc = 0, float frameMs = 7.2f) {
    LatencySample s;
    s.qpc = qpc;
    s.frameMs = frameMs;
    s.Set(LatencyMetric::Render, render);
    s.Set(LatencyMetric::Present, present);
    s.Set(LatencyMetric::Input, input);
    s.Set(LatencyMetric::Click, click);
    s.Set(LatencyMetric::Pc, pc);
    return s;
}
} // namespace

TEST(LatencyEveryMetricHasNameTipAndLabel) {
    for (int i = 0; i < kLatencyMetricCount; ++i) {
        const auto m = static_cast<LatencyMetric>(i);
        CHECK(LatencyMetricName(m)[0] != 0);
        CHECK(LatencyMetricOsdLabel(m)[0] != 0);
        const std::wstring tip = LatencyMetricTip(m);
        CHECK(tip.size() > 40);
        CHECK(EndSentences(tip) == tip);   // 1.53: every tooltip sentence ends with a period.
    }
    CHECK(LatencyNeedsInputTracking(LatencyMetric::Pc));
    CHECK(LatencyNeedsInputTracking(LatencyMetric::Click));
    CHECK(!LatencyNeedsInputTracking(LatencyMetric::Render));
    CHECK(!LatencyNeedsInputTracking(LatencyMetric::Present));
}

TEST(LatencySampleRejectsMissingAndAbsurdValues) {
    LatencySample s;
    s.Set(LatencyMetric::Render, -1);
    s.Set(LatencyMetric::Present, 0);
    s.Set(LatencyMetric::Input, 1e9);
    s.Set(LatencyMetric::Click, 0.0 / 1.0);
    CHECK_EQ(s.Get(LatencyMetric::Render), 0.0f);
    CHECK_EQ(s.Get(LatencyMetric::Present), 0.0f);
    CHECK_EQ(s.Get(LatencyMetric::Input), 0.0f);
    s.Set(LatencyMetric::Pc, std::numeric_limits<double>::quiet_NaN());
    CHECK_EQ(s.Get(LatencyMetric::Pc), 0.0f);
}

TEST(LatencyAccumulatorAveragesOnlyMeasuredFrames) {
    LatencyAccumulator a;
    for (int i = 0; i < 40; ++i) a.Add(Frame(static_cast<uint64_t>(i) * 72000, 20.0f, 4.0f, i % 2 ? 30.0f : 0.0f));
    const auto s = a.Summary();
    CHECK_EQ(s.frames, size_t{40});
    CHECK_NEAR(s.Value(LatencyMetric::Render), 20.0, 1e-6);
    CHECK_NEAR(s.Value(LatencyMetric::Present), 4.0, 1e-6);
    CHECK_EQ(s.count[static_cast<size_t>(LatencyMetric::Input)], size_t{20});
    CHECK_NEAR(s.Value(LatencyMetric::Input), 30.0, 1e-6);
    CHECK(s.Value(LatencyMetric::Click) < 0);   // No clicks: shown as "—".
    CHECK(s.Value(LatencyMetric::Pc) < 0);
    CHECK_NEAR(s.avgFps, 1000.0 / 7.2, 1e-3);
}

TEST(LatencyNeedsEnoughSamplesBeforeShowingAnAverage) {
    LatencyAccumulator a;
    for (int i = 0; i < 29; ++i) a.Add(Frame(static_cast<uint64_t>(i), 10, 2));
    CHECK(a.Summary().Value(LatencyMetric::Render) < 0);
    a.Add(Frame(30, 10, 2));
    CHECK(a.Summary().Value(LatencyMetric::Render) > 0);
}

TEST(LatencyFilterGpuTimeIsAveraged) {
    LatencyAccumulator a;
    a.AddFilterGpu(0.4);
    a.AddFilterGpu(0.6);
    a.AddFilterGpu(-1);   // Phosphor reports -1 when unknown.
    const auto s = a.Summary();
    CHECK_EQ(s.filterReadings, size_t{2});
    CHECK_NEAR(s.filterGpuMs, 0.5, 1e-9);
}

TEST(LatencyWindowKeepsRecentFramesAndLongerInput) {
    LatencyWindow w;
    w.SetQpcFrequency(1000);   // 1 tick = 1 ms.
    // 10 seconds of frames at 100 fps: render 30 ms in the first 8 s, 10 ms in the last 2 s.
    for (uint64_t t = 0; t < 10000; t += 10) {
        const float render = t < 8000 ? 30.0f : 10.0f;
        const float input = (t >= 6000 && t < 6500) ? 25.0f : 0.0f;   // Input 3.5 to 4 s ago.
        w.Add(Frame(t, render, 3.0f, input, 0, 0, 10.0f));
    }
    const auto s = w.Summary();
    CHECK_NEAR(s.Value(LatencyMetric::Render), 10.0, 0.5);   // Last 2 s only.
    CHECK_NEAR(s.Value(LatencyMetric::Input), 25.0, 1e-6);   // Input looks back 5 s.
    CHECK_NEAR(s.avgFps, 100.0, 1e-6);
    CHECK(OsdLatencyChoice(s) == LatencyMetric::Input);
}

TEST(LatencyOverlayPrefersPcThenInputThenRender) {
    LatencySummary s;
    CHECK(OsdLatencyChoice(s) == LatencyMetric::Count);
    s.count[static_cast<size_t>(LatencyMetric::Render)] = 100; s.avgMs[static_cast<size_t>(LatencyMetric::Render)] = 12;
    CHECK(OsdLatencyChoice(s) == LatencyMetric::Render);
    s.count[static_cast<size_t>(LatencyMetric::Input)] = 50; s.avgMs[static_cast<size_t>(LatencyMetric::Input)] = 20;
    CHECK(OsdLatencyChoice(s) == LatencyMetric::Input);
    s.count[static_cast<size_t>(LatencyMetric::Pc)] = 10; s.avgMs[static_cast<size_t>(LatencyMetric::Pc)] = 22;
    CHECK(OsdLatencyChoice(s) == LatencyMetric::Pc);
}

TEST(LatencyOverlayChoiceNeverStepsDown) {
    LatencySummary s;
    s.count[static_cast<size_t>(LatencyMetric::Render)] = 100; s.avgMs[static_cast<size_t>(LatencyMetric::Render)] = 12;
    CHECK(OsdLatencyChoice(s, LatencyMetric::Input) == LatencyMetric::Input);   // Mouse stopped: stay on input lag.
    CHECK(OsdLatencyChoice(s, LatencyMetric::Count) == LatencyMetric::Render);
    s.count[static_cast<size_t>(LatencyMetric::Pc)] = 10; s.avgMs[static_cast<size_t>(LatencyMetric::Pc)] = 22;
    CHECK(OsdLatencyChoice(s, LatencyMetric::Input) == LatencyMetric::Pc);       // Reflex data: step up.
}

TEST(LatencyChangeMattersNeedsHalfAMillisecondAndFivePercent) {
    CHECK(!LatencyChangeMatters(2.0, 2.4));
    CHECK(LatencyChangeMatters(2.0, 2.6));
    CHECK(!LatencyChangeMatters(20.0, 20.9));   // Under 5% of 20 ms.
    CHECK(LatencyChangeMatters(20.0, 21.1));
    CHECK(!LatencyChangeMatters(-1, 3));
}

TEST(LatencyFormatting) {
    CHECK_EQ(FormatLatencyMs(12.34), std::wstring(L"12.3 ms"));
    CHECK_EQ(FormatLatencyMs(-1), std::wstring(L"—"));
    CHECK_EQ(FormatLatencyDelta(10.0, 11.44), std::wstring(L"+1.4 ms"));
    CHECK_EQ(FormatLatencyDelta(10.0, 9.7), std::wstring(L"−0.3 ms"));
    CHECK_EQ(FormatLatencyDelta(10.0, 10.02), std::wstring(L"±0.0 ms"));
    CHECK_EQ(FormatLatencyDelta(-1, 10.0), std::wstring(L"—"));
}

TEST(LatencyFairnessNoteOnlyWhenFrameRatesDiffer) {
    LatencySummary a, b;
    a.avgFps = 138; b.avgFps = 137;
    CHECK(LatencyFairnessNote(a, b).empty());
    b.avgFps = 120;
    const auto note = LatencyFairnessNote(a, b);
    CHECK(note.find(L"138 to 120 fps") != std::wstring::npos);
    b.avgFps = 0;
    CHECK(LatencyFairnessNote(a, b).empty());
}
