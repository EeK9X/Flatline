#include "check.h"

#include "core/frame_analysis.h"
#include "core/gsync.h"
#include "core/text.h"

#include <cmath>
#include <iterator>
#include <sstream>

using namespace spikebuster::core;

namespace {
bool Near(double a, double b, double tolerance = 0.15) { return std::fabs(a - b) <= tolerance; }
}

// Published thresholds for a 48 Hz VRR minimum (u/PykeFeed's analysis, reproduced by NvidiaGsyncTweaks).
TEST(LfcDefaultThresholdsMatchTheDriver) {
    const struct { double hz, on, off; } cases[] = {{120, 50.0, 52.8}, {144, 52.5, 55.5}, {240, 58.4, 61.6}, {360, 61.8, 65.2}};
    for (const auto& c : cases) {
        const auto t = LfcDoubling(c.hz, 48, kFrameSplitDefault);
        CHECK(Near(t.onFps, c.on));
        CHECK(Near(t.offFps, c.off));
    }
    const auto sticky = LfcDoubling(360, 48, 0x80000032);
    CHECK(Near(sticky.onFps, 56.5));
    CHECK(Near(sticky.offFps, 70.6));
}

TEST(LfcLowestMultiplierDoublesOnlyBelowTheVrrMinimum) {
    const auto t = LfcDoubling(144, 48, kFrameSplitLowest);
    CHECK(Near(t.onFps, 48.0, 0.05));
    CHECK(Near(t.offFps, 48.0, 0.05));
    CHECK_EQ(LfcMultiplierAt(50, 144, 48, kFrameSplitLowest), 1);
    CHECK_EQ(LfcMultiplierAt(50, 144, 48, kFrameSplitDefault), 2);
    CHECK_EQ(LfcMultiplierAt(30, 360, 48, kFrameSplitDefault), 3);
    CHECK_EQ(LfcMultiplierAt(30, 360, 48, kFrameSplitLowest), 2);
    CHECK_EQ(LfcMultiplierAt(138, 144, 48, kFrameSplitDefault), 1);
}

TEST(LfcCapAdviceOnlyWhereTheDefaultDoubles) {
    CHECK(LfcCapAdvice(60, 144, 48, kFrameSplitDefault).empty());
    CHECK(!LfcCapAdvice(50, 144, 48, kFrameSplitDefault).empty());
    CHECK(LfcCapAdvice(50, 144, 48, kFrameSplitDefault).find(L"100 Hz") != std::wstring::npos);
    CHECK(!LfcCapAdvice(54, 144, 48, kFrameSplitDefault).empty());   // Between on and off.
    CHECK(LfcCapAdvice(50, 144, 48, kFrameSplitLowest).empty());
    CHECK(LfcCapAdvice(40, 144, 48, kFrameSplitDefault).empty());    // Below the minimum: doubling can't be avoided.
}

TEST(GsyncChoicesMapRegistryValues) {
    const auto& split = GsyncTweakFor(GsyncTweakId::FrameDoubling);
    CHECK_EQ(GsyncChoiceFor(split, std::nullopt), 0);
    CHECK_EQ(GsyncChoiceFor(split, kFrameSplitDefault), 0);
    CHECK_EQ(GsyncChoiceFor(split, kFrameSplitLowest), 1);
    CHECK_EQ(GsyncChoiceFor(split, 0x80000032u), -1);
    for (const auto& tweak : GsyncTweaks()) {
        CHECK(!tweak.choices.empty());
        CHECK(!tweak.choices[0].value.has_value());
        CHECK(GsyncTweakFor(tweak.id).valueName == tweak.valueName);
    }
    CHECK_EQ(GsyncEffective(GsyncTweakFor(GsyncTweakId::SmoothingMax), std::nullopt), 3000u);
    CHECK_EQ(FormatFps(52.5), std::wstring(L"52.5"));
    CHECK_EQ(FormatFps(48.0), std::wstring(L"48"));
}

// 1.61 inserted "10 per second" into Cursor refresh rate: older saved indexes must
// still name the same rate, or Flatline would see a "missing" choice and write 10.
TEST(GsyncCursorRateOffersTenAndKeepsOldSavedChoices) {
    const auto& cursor = GsyncTweakFor(GsyncTweakId::CursorRate);
    CHECK_EQ(GsyncChoiceFor(cursor, 10u), 1);
    CHECK_EQ(cursor.choices.size(), size_t{5});
    const uint32_t oldList[] = {30, 15, 20, 60};   // Index 0 is the driver default (30).
    for (int saved = 0; saved < 4; ++saved) {
        const int now = GsyncUpgradeSavedChoice(GsyncTweakId::CursorRate, saved, 1);
        CHECK_EQ(GsyncEffective(cursor, cursor.choices[static_cast<size_t>(now)].value), oldList[saved]);
        CHECK_EQ(GsyncUpgradeSavedChoice(GsyncTweakId::CursorRate, now, kGsyncListVersion), now);
    }
    CHECK_EQ(GsyncUpgradeSavedChoice(GsyncTweakId::CursorRate, -1, 1), -1);   // Set by another tool.
    CHECK_EQ(GsyncUpgradeSavedChoice(GsyncTweakId::SmoothingMax, 2, 1), 2);  // Other lists unchanged.
}

// Smart detection, when another tool turned it on, is reported with what it costs.
TEST(GsyncSmartDetectionReportSaysWhatItDoes) {
    bool found = false;
    for (const auto& watched : GsyncWatchedValues()) {
        if (std::wstring(watched.valueName) != L"vrrSmartDetection") continue;
        found = true;
        const std::wstring meaning = watched.meaning;
        CHECK(meaning.find(L"turns G-SYNC off") != std::wstring::npos);
        CHECK(meaning.find(L';') == std::wstring::npos);   // The report joins entries with "; ".
    }
    CHECK(found);
}

// A steady 50 FPS on a 144 Hz display: the driver doubles by default, not with lowest-fit.
TEST(AnalyzerCountsLfcWithTheDriverModel) {
    auto run = [](uint32_t split) {
        AnalyzerConfig config;
        config.lfcMaxHz = 144;
        config.lfcFrameSplit = split;
        FrameAnalyzer analyzer(config);
        uint64_t qpc = 0;
        for (int i = 0; i < 300; ++i) {
            FrameRecord f;
            qpc += 200'000;   // 20 ms at 10 MHz.
            f.presentQpc = qpc;
            f.swapChain = 1;
            f.msBetweenPresents = 20.0f;
            f.msBetweenDisplayChange = 20.0f;
            f.msUntilDisplayed = 5.0f;
            analyzer.Add(f);
        }
        return analyzer.Stats().lfcCrossings;
    };
    CHECK_EQ(run(kFrameSplitDefault), size_t(1));
    CHECK_EQ(run(kFrameSplitLowest), size_t(0));
}

TEST(GsyncTipsEndTheirSentences) {
    for (const auto& tweak : GsyncTweaks()) CHECK(EndSentences(tweak.tip) == tweak.tip);
}

TEST(PresentMethodNamesAndSuggestion) {
    CHECK(std::wstring(PresentMethodName(0)) == L"Prefer native");
    CHECK(std::wstring(PresentMethodName(1)) == L"Prefer layered on DXGI swapchain");
    CHECK(std::wstring(PresentMethodName(2)) == L"Auto");
    CHECK(std::wstring(PresentMethodName(7)) == L"Unknown");
    // Anything but layered: the switch is there and says it all.
    for (int value : {0, 2, 7}) CHECK(PresentMethodStatus(value).empty());
    // One sentence on screen: at most 15 words, whatever the driver says.
    for (int value : {-1, 0, 1, 2, 7}) {
        std::wistringstream words(PresentMethodStatus(value));
        CHECK(std::distance(std::istream_iterator<std::wstring, wchar_t>(words), {}) <= 15);
    }
    CHECK(PresentMethodStatus(1).find(L"best setting") != std::wstring::npos);
    // EeK (2026-12-10): with the best setting already on, say plainly that it is set and why there's no switch.
    CHECK(PresentMethodStatus(1).find(L"Already set") != std::wstring::npos);
    CHECK(PresentMethodStatus(1).find(L"no switch") != std::wstring::npos);
    CHECK(PresentMethodStatus(1).find(L"is better") == std::wstring::npos);
    CHECK(PresentMethodStatus(-1).find(L"NVIDIA driver") != std::wstring::npos);
    CHECK(EndSentences(PresentMethodTip()) == PresentMethodTip());
}

TEST(FrameDoublingsTooltipNamesTheDisplaysOwnNumbers) {
    CHECK(FrameDoublingTip(144, 48, kFrameSplitDefault) == L"On your 144 Hz display it starts below 52.5 FPS (NVIDIA default) or 48 FPS (Only when needed).");
    CHECK(FrameDoublingTip(144, 48, kFrameSplitLowest) == FrameDoublingTip(144, 48, kFrameSplitDefault));
    CHECK(FrameDoublingTip(144, 48, 0x80000000u).find(L"Only when needed). Now: ") != std::wstring::npos);   // Another tool's value.
    CHECK(FrameDoublingTip(0, 48, kFrameSplitDefault) == GsyncTweakFor(GsyncTweakId::FrameDoubling).tip);   // No display read yet.
}
