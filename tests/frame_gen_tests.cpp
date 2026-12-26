#include "check.h"
#include "../src/core/frame_analysis.h"
#include "../src/core/frame_gen.h"
#include "../src/core/osd.h"
#include "../src/core/overlays.h"

#include <cmath>
#include <sstream>

using namespace spikebuster::core;

#define CHECK_NEAR(actual, expected, tolerance) CHECK(std::abs((actual) - (expected)) <= (tolerance))

namespace {

constexpr uint64_t kSecond = 10'000'000;
constexpr uint64_t kGame = 0xA, kLauncher = 0xB, kLossless = 0xC;

// `fps` presents a second for `seconds`, from `start` seconds on.
template <class Add>
void Stream(double fps, double seconds, double start, Add add) {
    const auto count = static_cast<int>(fps * seconds);
    for (int i = 0; i < count; ++i) add(static_cast<uint64_t>((start + i / fps) * kSecond) + kSecond, i);
}
void Presents(FrameGenMeter& meter, double fps, double seconds = 2, double start = 0, uint64_t chain = kGame) {
    Stream(fps, seconds, start, [&](uint64_t qpc, int) { meter.AddPresent(qpc, chain); });
}
void Events(FrameGenMeter& meter, FrameGenEventKind kind, double fps, double seconds = 2, double start = 0) {
    Stream(fps, seconds, start, [&](uint64_t qpc, int i) {
        meter.AddEvent({qpc, kind == FrameGenEventKind::OtherPresent ? kLossless : static_cast<uint64_t>(i), kind});
    });
}
// Presents whose type is named: one the game drew, then generated ones, `multiplier` in all.
void TypedPresents(FrameGenMeter& meter, double fps, int multiplier, uint64_t type, double seconds = 2, double start = 0) {
    Stream(fps, seconds, start, [&](uint64_t qpc, int i) {
        meter.AddEvent({qpc - 100, i % multiplier ? type : kFrameTypeOriginal, FrameGenEventKind::TypedPresent});
        meter.AddPresent(qpc, kGame);
    });
}

} // namespace

TEST(DlssFrameGenerationIsCountedFromTheGamesOwnFrameNumbers) {
    for (int multiplier = 2; multiplier <= 6; ++multiplier) {
        FrameGenMeter meter;
        Events(meter, FrameGenEventKind::MarkerPresent, 40);
        Presents(meter, 40.0 * multiplier);
        const auto rates = meter.Rates(kFrameGenDlss);
        CHECK(rates.known);
        CHECK(rates.Generating());
        CHECK_NEAR(rates.realFps, 40.0, 0.5);
        CHECK_NEAR(rates.shownFps, 40.0 * multiplier, 0.5);
        CHECK_EQ(GeneratedFpsText(rates), L"+" + std::to_wstring(40 * (multiplier - 1)) + L" (" + std::to_wstring(multiplier) + L"x)");
    }
}

TEST(GeneratedPresentsMayBeUneven) {
    // Multi frame generation presents its frames in bursts; only how many there are counts.
    FrameGenMeter meter;
    Stream(45, 2, 0, [&](uint64_t qpc, int i) {
        meter.AddEvent({qpc, static_cast<uint64_t>(i), FrameGenEventKind::MarkerPresent});
        for (int k = 0; k < 4; ++k) meter.AddPresent(qpc + static_cast<uint64_t>(k) * 2000, kGame);
    });
    const auto rates = meter.Rates(kFrameGenDlss);
    CHECK_NEAR(rates.realFps, 45.0, 0.5);
    CHECK_NEAR(rates.Multiplier(), 4.0, 0.1);
}

TEST(AFrameNumberCountsOnce) {
    // The same number on several markers (a library that repeats the game's for its own presents).
    FrameGenMeter meter;
    Stream(120, 2, 0, [&](uint64_t qpc, int i) {
        meter.AddEvent({qpc, static_cast<uint64_t>(i / 2), FrameGenEventKind::MarkerPresent});
        meter.AddPresent(qpc, kGame);
    });
    CHECK_NEAR(meter.Rates(kFrameGenDlss).realFps, 60.0, 1.0);
}

TEST(OtherMarkersStandInForMissingPresentMarkers) {
    FrameGenMeter meter;
    Events(meter, FrameGenEventKind::MarkerSimulation, 60);
    Presents(meter, 120);
    CHECK_NEAR(meter.Rates(kFrameGenDlss).realFps, 60.0, 0.5);
}

TEST(FrameGenerationTurnedOffLeavesEveryFrameReal) {
    FrameGenMeter meter;
    Events(meter, FrameGenEventKind::MarkerPresent, 90);
    Presents(meter, 90);
    const auto rates = meter.Rates(kFrameGenDlss);
    CHECK(rates.known);
    CHECK(!rates.Generating());
    CHECK_NEAR(rates.realFps, 90.0, 0.5);
    CHECK_EQ(GeneratedFpsText(rates), std::wstring(L"0"));
}

TEST(MarkersNeverInventFrameGenerationInAGameWithoutIt) {
    // A game that marks every second frame only, with nothing in it that generates frames.
    FrameGenMeter meter;
    Events(meter, FrameGenEventKind::MarkerPresent, 60);
    Presents(meter, 120);
    const auto rates = meter.Rates(kFrameGenAmdDriver);
    CHECK(rates.known);
    CHECK(!rates.Generating());
    CHECK_NEAR(rates.realFps, 120.0, 0.5);
}

TEST(MarkersThatStoppedOrBarelyRunAreNotFrames) {
    FrameGenMeter loading;   // A loading screen: presents go on, the game's frames don't.
    Events(loading, FrameGenEventKind::MarkerPresent, 60, 1.2);
    Presents(loading, 120, 2);
    CHECK(!loading.Rates(kFrameGenDlss).known);
    FrameGenMeter slow;
    Events(slow, FrameGenEventKind::MarkerPresent, 6, 4);
    Presents(slow, 120, 4);
    CHECK(!slow.Rates(kFrameGenDlss).known);
}

TEST(NamedFrameTypesTellRealFromGenerated) {
    // XeSS (50), FSR 4 (101), and a type added later that Flatline has no name for.
    for (const uint64_t type : {uint64_t{50}, uint64_t{101}, uint64_t{150}, uint64_t{77}}) {
        FrameGenMeter meter;
        TypedPresents(meter, 120, 2, type);
        const auto rates = meter.Rates(kFrameGenFsr);
        CHECK(rates.known);
        CHECK_NEAR(rates.realFps, 60.0, 0.5);
        CHECK_EQ(GeneratedFpsText(rates), std::wstring(L"+60 (2x)"));
    }
    FrameGenMeter off;   // Types named, but every frame is the game's.
    TypedPresents(off, 120, 1, 101);
    CHECK(off.Rates(kFrameGenFsr).known);
    CHECK(!off.Rates(kFrameGenFsr).Generating());
}

TEST(OnlyTheGeneratedPresentsMayBeNamed) {
    FrameGenMeter meter;
    Stream(120, 2, 0, [&](uint64_t qpc, int i) {
        meter.AddEvent({qpc - 100, i % 2 ? 50 : kFrameTypeUnspecified, FrameGenEventKind::TypedPresent});
        meter.AddPresent(qpc, kGame);
    });
    const auto rates = meter.Rates(kFrameGenXess);
    CHECK(rates.known);
    CHECK_NEAR(rates.realFps, 60.0, 0.5);
    CHECK_NEAR(rates.shownFps, 120.0, 0.5);
}

TEST(FrameGenerationTurnedOffMidGameIsNoticed) {
    FrameGenMeter meter;
    TypedPresents(meter, 120, 2, 50, 2);
    Presents(meter, 70, 2, 2);
    const auto rates = meter.Rates(kFrameGenXess);
    CHECK(rates.known);
    CHECK(!rates.Generating());
    CHECK_NEAR(rates.realFps, 70.0, 0.5);
}

TEST(FluidMotionFramesAddToThePresents) {
    FrameGenMeter meter;
    Presents(meter, 72);
    Stream(72, 2, 0, [&](uint64_t qpc, int) { meter.AddEvent({qpc, 100, FrameGenEventKind::DriverFrame}); });
    const auto rates = meter.Rates(kFrameGenAmdDriver);
    CHECK_NEAR(rates.realFps, 72.0, 0.5);
    CHECK_NEAR(rates.shownFps, 144.0, 1.0);
}

TEST(FramesTheDriverReportsAgainCountOnce) {
    // The driver may also report the presents of XeSS or FSR; they are in the presents already.
    FrameGenMeter meter;
    TypedPresents(meter, 120, 2, 101);
    Stream(60, 2, 0, [&](uint64_t qpc, int) { meter.AddEvent({qpc, 101, FrameGenEventKind::DriverFrame}); });
    CHECK_NEAR(meter.Rates(kFrameGenFsr | kFrameGenAmdDriver).shownFps, 120.0, 0.5);
}

TEST(LosslessScalingIsMeasuredFromItsOwnWindow) {
    FrameGenMeter meter;
    Presents(meter, 48);
    Events(meter, FrameGenEventKind::OtherPresent, 144);
    const auto rates = meter.Rates(kFrameGenLossless);
    CHECK_NEAR(rates.realFps, 48.0, 0.5);
    CHECK_EQ(GeneratedFpsText(rates), std::wstring(L"+96 (3x)"));

    FrameGenMeter adaptive;   // Its adaptive mode aims at a frame rate, so the step isn't whole.
    Presents(adaptive, 80);
    Events(adaptive, FrameGenEventKind::OtherPresent, 120);
    CHECK_EQ(GeneratedFpsText(adaptive.Rates(kFrameGenLossless)), std::wstring(L"+40 (1.5x)"));

    FrameGenMeter scaling;   // Only scaling: as many frames as the game.
    Presents(scaling, 60);
    Events(scaling, FrameGenEventKind::OtherPresent, 60);
    CHECK(scaling.Rates(kFrameGenLossless).known);
    CHECK(!scaling.Rates(kFrameGenLossless).Generating());

    FrameGenMeter stopped;   // Scaling turned off a second ago.
    Presents(stopped, 60, 3);
    Events(stopped, FrameGenEventKind::OtherPresent, 120, 2.4);
    CHECK(!stopped.Rates(kFrameGenLossless).Generating());
}

TEST(LosslessScalingOnTopOfTheGamesOwnFrameGeneration) {
    FrameGenMeter meter;
    Events(meter, FrameGenEventKind::MarkerPresent, 40);
    Presents(meter, 80);
    Events(meter, FrameGenEventKind::OtherPresent, 160);
    const auto rates = meter.Rates(kFrameGenDlss | kFrameGenLossless);
    CHECK_NEAR(rates.realFps, 40.0, 0.5);
    CHECK_NEAR(rates.shownFps, 160.0, 0.5);
}

TEST(WhatLeavesNoTraceStaysUnknown) {
    // FSR 3 and Smooth Motion in a game without markers: a dash, never a guess.
    for (const uint32_t tools : {kFrameGenFsr, kFrameGenSmoothMotion, kFrameGenUnreadable, kFrameGenDlss}) {
        FrameGenMeter meter;
        Presents(meter, 120);
        CHECK(!meter.Rates(tools).known);
        CHECK(GeneratedFpsText(meter.Rates(tools)).empty());
        Events(meter, FrameGenEventKind::MarkerPresent, 60);   // With markers, they are measured too.
        CHECK_NEAR(meter.Rates(tools).realFps, 60.0, 0.5);
    }
}

TEST(TheGamesOwnSwapChainIsTheBusiestOne) {
    FrameGenMeter meter;
    Presents(meter, 120);
    Presents(meter, 30, 2, 0, kLauncher);
    CHECK_NEAR(meter.Rates(0).shownFps, 120.0, 0.5);
}

TEST(NothingIsShownBeforeThereIsEnoughToMeasure) {
    FrameGenMeter meter;
    CHECK(!meter.Rates(kFrameGenDlss).known);
    meter.AddPresent(kSecond, kGame);
    meter.AddPresent(kSecond + 1000, kGame);
    CHECK(!meter.Rates(0).known);
    Presents(meter, 60);
    CHECK(meter.Rates(0).known);
    meter.Reset();
    CHECK(!meter.Rates(0).known);
}

TEST(RealAndGeneratedAddUpToTheTotal) {
    FrameGenRates rates;
    rates.known = true; rates.realFps = 42.6; rates.shownFps = 170.4;
    CHECK_EQ(GeneratedFpsText(rates), std::wstring(L"+127 (4x)"));   // 43 + 127 = 170.
}

TEST(TheTotalRowShowsOnlyWhenFramesAreAddedOutsideTheGame) {
    // Fluid Motion Frames and Lossless Scaling: the FPS row stays at the game's own rate.
    FrameGenMeter fluid;
    Presents(fluid, 72);
    Stream(72, 2, 0, [&](uint64_t qpc, int) { fluid.AddEvent({qpc, 100, FrameGenEventKind::DriverFrame}); });
    CHECK_EQ(TotalFpsText(fluid.Rates(kFrameGenAmdDriver)), std::wstring(L"144"));
    FrameGenMeter lossless;
    Presents(lossless, 48);
    Events(lossless, FrameGenEventKind::OtherPresent, 144);
    CHECK_EQ(TotalFpsText(lossless.Rates(kFrameGenLossless)), std::wstring(L"144"));
    FrameGenMeter both;   // On top of the game's own DLSS: 40 real, 80 on the FPS row, 160 shown.
    Events(both, FrameGenEventKind::MarkerPresent, 40);
    Presents(both, 80);
    Events(both, FrameGenEventKind::OtherPresent, 160);
    CHECK_EQ(TotalFpsText(both.Rates(kFrameGenDlss | kFrameGenLossless)), std::wstring(L"160"));

    // DLSS, XeSS and FSR add theirs inside the game, so the FPS row is the total, also with Lossless Scaling only scaling.
    FrameGenMeter dlss;
    Events(dlss, FrameGenEventKind::MarkerPresent, 40);
    Presents(dlss, 80);
    Events(dlss, FrameGenEventKind::OtherPresent, 80);
    CHECK(dlss.Rates(kFrameGenDlss | kFrameGenLossless).Generating());
    CHECK_EQ(TotalFpsText(dlss.Rates(kFrameGenDlss | kFrameGenLossless)), std::wstring());
    FrameGenMeter off;
    Presents(off, 60);
    CHECK_EQ(TotalFpsText(off.Rates(kFrameGenAmdDriver)), std::wstring());
    CHECK_EQ(TotalFpsText(FrameGenRates{}), std::wstring());   // Unknown.
}

TEST(FrameGenerationIsFoundFromTheGamesDlls) {
    CHECK_EQ(FrameGenToolsFromModules({L"C:\\Game\\game.exe", L"C:\\Game\\nvngx_dlss.dll", L"C:\\Game\\amd_fidelityfx_upscaler_dx12.dll", L"C:\\Game\\libxess.dll"}), 0u);
    CHECK_EQ(FrameGenToolsFromModules({L"C:\\Game\\NVNGX_DLSSG.dll"}), static_cast<uint32_t>(kFrameGenDlss));
    CHECK_EQ(FrameGenToolsFromModules({L"C:\\ProgramData\\NVIDIA\\NGX\\models\\dlssg\\versions\\20317698\\files\\160_E658700.bin"}), static_cast<uint32_t>(kFrameGenDlss));
    CHECK_EQ(FrameGenToolsFromModules({L"C:\\Game\\libxess_fg.dll"}), static_cast<uint32_t>(kFrameGenXess));
    CHECK_EQ(FrameGenToolsFromModules({L"C:\\Windows\\System32\\DriverStore\\nvpresent64.dll"}), static_cast<uint32_t>(kFrameGenSmoothMotion));
    for (const wchar_t* file : {L"amd_fidelityfx_dx12.dll", L"amd_fidelityfx_vk.dll", L"amd_fidelityfx_framegeneration_dx12.dll", L"ffx_frameinterpolation_x64.dll"})
        CHECK_EQ(FrameGenToolsFromModules({file}), static_cast<uint32_t>(kFrameGenFsr));
    // A DLL that loads later has to be one the game's DLL list is read again for.
    for (const wchar_t* file : {L"nvngx_dlssg.dll", L"sl.dlss_g.dll", L"libxess_fg.dll", L"nvpresent64.dll", L"amd_fidelityfx_dx12.dll", L"ffx_frameinterpolation_x64.dll"}) {
        CHECK(IsFrameGenModuleName(file));
        CHECK(IsWatchedModuleName(file));
    }
}

TEST(RealAndGeneratedFpsIsAnOptionOfItsOwn) {
    CHECK_EQ(std::wstring(OsdItemName(OsdItem::RealFps)), std::wstring(L"Real and generated FPS"));
    for (const auto preset : {OsdPreset::FpsOnly, OsdPreset::Standard, OsdPreset::Detailed}) CHECK(!OsdShows(OsdPresetMask(preset), OsdItem::RealFps));
    CHECK(OsdGroupItems(OsdGroup::Frames)[1] == OsdItem::RealFps);
    CHECK(OsdGroupItems(OsdGroup::Frames, false)[1] == OsdItem::RealFps);
    const OsdMask chosen = kOsdPresetStandard | OsdBit(OsdItem::RealFps);
    CHECK_EQ(MigrateOsdMask(chosen, kOsdMaskVersion), chosen);
}

// The Analyzer, the report, the session log and the frame CSV (2.03).

namespace {
constexpr FrameGenRates kOff{true, 60, 60}, kFour{true, 43, 172}, kUnknown{};
FrameGenHistory History(std::initializer_list<FrameGenRates> seconds) {
    FrameGenHistory history;
    uint64_t qpc = kSecond;
    for (const auto& rates : seconds) history.Add(qpc += kSecond, rates, kFrameGenDlss);
    return history;
}
// Two frames, at 1.5 and 9 seconds, and the session they are in.
std::vector<FrameRecord> TwoFrames() {
    FrameRecord a, b;
    a.presentQpc = kSecond * 3 / 2; b.presentQpc = kSecond * 9;
    a.swapChain = b.swapChain = kGame;
    return {a, b};
}
} // namespace

TEST(SessionAveragesCountOnlyTheTimeFramesWereGenerated) {
    // A minute in a menu without generated frames must not turn 4x into 2x.
    const auto summary = History({kOff, kOff, kFour, kFour}).Summary();
    CHECK(summary.known);
    CHECK_NEAR(summary.generatingPct, 50.0, 0.01);
    CHECK_NEAR(summary.realFps, 43.0, 0.01);
    CHECK_EQ(FrameGenSummaryText(summary), std::wstring(L"43 / 129 \u00B7 4x"));
    CHECK_EQ(FrameGenSummaryText(History({kOff, kOff}).Summary()), std::wstring(L"Not used"));
}

TEST(TheLastTenSecondsLeaveOlderReadingsOut) {
    FrameGenHistory history;
    for (uint64_t i = 1; i <= 30; ++i) history.Add(i * kSecond, i <= 20 ? kOff : kFour, kFrameGenDlss);
    CHECK_EQ(history.Recent(10, kSecond).samples, size_t(10));
    CHECK_NEAR(history.Recent(10, kSecond).generatingPct, 100.0, 0.01);
    CHECK_NEAR(history.Summary().generatingPct, 100.0 / 3, 0.01);
}

TEST(MostlyUnknownReadingsStayUnknown) {
    CHECK(!History({kOff, kUnknown, kUnknown}).Summary().known);
    CHECK_EQ(FrameGenSummaryText(History({kUnknown}).Summary()), std::wstring(L"\u2014"));
    CHECK_EQ(FrameGenSummaryText({}), std::wstring(L"\u2014"));
    CHECK(History({kUnknown, kFour, kFour}).Summary().known);   // The first second has too few frames.
}

TEST(OneStrayReadingIsNotFrameGeneration) {
    // A loading screen can look like it for a second: it must not become the session's result.
    const auto stray = History({kOff, kOff, kFour, kOff, kOff}).Summary();
    CHECK_EQ(FrameGenSummaryText(stray), std::wstring(L"Not used"));
    CHECK_NEAR(stray.realFps, 60.0, 0.01);
    FrameGenHistory hour;   // Three seconds in an hour.
    for (uint64_t i = 1; i <= 3600; ++i) hour.Add(i * kSecond, i >= 100 && i < 103 ? kFour : kOff, kFrameGenDlss);
    CHECK_EQ(FrameGenSummaryText(hour.Summary()), std::wstring(L"Not used"));
}

TEST(TheShareOfTimeCountsUnknownReadings) {
    CHECK_NEAR(History({kUnknown, kUnknown, kFour, kFour, kFour}).Summary().generatingPct, 60.0, 0.01);
}

TEST(NothingFoundIsNotTheSameAsNotUsed) {
    // FSR 3 inside the game's exe has no DLL to find: never say its frames are all real.
    FrameGenHistory history;
    history.Add(kSecond, kOff, 0);
    CHECK_EQ(FrameGenSummaryText(history.Summary()), std::wstring(L"None found"));
    CHECK(!history.Summary().known);
    CHECK(!history.Samples()[0].rates.known);
    history.Add(2 * kSecond, kFour, 0);   // Named by the library itself: found after all.
    CHECK(history.Summary().found);
}

TEST(APauseAddsNoReadings) {
    FrameGenMeter meter;
    FrameGenHistory history;
    Presents(meter, 60);
    for (int i = 0; i < 5; ++i) history.Add(meter.NewestPresent(), meter.Rates(0), 0);
    CHECK_EQ(history.Samples().size(), size_t(1));
    meter.Reset();
    CHECK_EQ(meter.NewestPresent(), uint64_t(0));
}

TEST(RealAndGeneratedFpsReachTheTableTheReportAndTheLog) {
    FrameAnalyzer analyzer;
    analyzer.SetQpcFrequency(kSecond);
    for (const auto& frame : TwoFrames()) analyzer.Add(frame);
    const auto stats = analyzer.Stats();
    const auto summary = History({kOff, kOff, kFour, kFour}).Summary();
    const auto rows = FrameStatsRows(stats, summary);
    CHECK(rows[3].label == std::wstring(L"Real / generated FPS"));
    CHECK_EQ(rows[3].value, std::wstring(L"43 / 129 \u00B7 4x"));
    CHECK(FrameStatsReport(stats, L"S", summary).find(L"\nReal / generated FPS: 43 / 129 \u00B7 4x (50% of the time)\n") != std::wstring::npos);
    CHECK(FrameStatsReport(stats, L"S", History({kUnknown}).Summary()).find(L"can't be told apart in this game") != std::wstring::npos);
    CHECK(FrameStatsReport(stats, L"S").find(L"generated") == std::wstring::npos);
    const auto row = SessionLogRow({}, stats, summary);
    CHECK(row.size() > 17 && row.substr(row.size() - 17) == ",43.0,129.0,50.0\n");
}

TEST(FrameCsvGivesTheReadingOfTheFramesSecond) {
    std::ostringstream out;
    WriteFramesCsv(out, TwoFrames(), kSecond, "Game.exe", 1, History({kFour}).Samples());   // One reading, at 2 seconds.
    std::istringstream lines(out.str());
    std::string header, first, second;
    std::getline(lines, header); std::getline(lines, first); std::getline(lines, second);
    CHECK(header.find(",RealFps,GeneratedFps") != std::string::npos);
    CHECK(first.find(",43.0,129.0") != std::string::npos);
    CHECK(second.find(",NA,NA") != std::string::npos);   // Long after it: no reading for that second.
}
