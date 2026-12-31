#include "check.h"

#include "core/anticheat.h"
#include "core/frame_pacer.h"
#include "core/game_filter.h"
#include "core/limiter_store.h"
#include "core/pacer_protocol.h"
#include "core/upscaler.h"

#include <cmath>
#include <sstream>
#include <vector>

using namespace spikebuster::core;

namespace {

constexpr int64_t kTps = 10'000'000;   // QueryPerformanceCounter's usual 10 MHz.

// Runs `frames` frames through the pacer. `work[i]` is how long frame i takes
// before it reaches the pacing point; returns the release times.
std::vector<int64_t> Run(FramePacer& pacer, const std::vector<int64_t>& work, int64_t start = 1'000'000) {
    std::vector<int64_t> released;
    int64_t now = start;
    for (const auto w : work) {
        now += w;
        const int64_t deadline = pacer.Deadline(now);
        if (deadline > now) now = deadline;   // A perfect wait.
        pacer.Release(now);
        released.push_back(now);
    }
    return released;
}

} // namespace

TEST(UpscalerDetailNamesQualityAndPreset) {
    CHECK(UpscalerQualityName(4, true) == L"Quality");
    CHECK(UpscalerQualityName(7, true) == L"Ultra perf");
    CHECK(UpscalerQualityName(1, true) == L"DLAA");
    CHECK(UpscalerQualityName(1, false) == L"Native AA");
    CHECK(UpscalerQualityName(0, true).empty());
    CHECK(DlssPresetName(11) == L"K");
    CHECK(DlssPresetName(0) == L"Default");
    CHECK(DlssPresetName(0xFFFFFF) == L"Latest");
    CHECK(DlssPresetName(-1).empty());
    CHECK(UpscalerDetail(L"Q", L"K", L"FG") == L"Q \u00B7 K \u00B7 FG");
    CHECK(UpscalerDetail(L"", L"", L"RR") == L"RR");
    CHECK(UpscalerDetail(L"", L"", L"").empty());
}

TEST(PacerHoldsAnExactInterval) {
    FramePacer pacer(kTps);
    pacer.SetTarget(100, false);   // 100000 ticks.
    const auto r = Run(pacer, std::vector<int64_t>(50, 20'000));   // The game could run at 500 fps.
    for (size_t i = 2; i < r.size(); ++i) CHECK_EQ(r[i] - r[i - 1], int64_t(100'000));
    CHECK_EQ(pacer.LateFrames(), uint64_t(0));
}

TEST(PacerOffPassesFramesThrough) {
    FramePacer pacer(kTps);
    const auto r = Run(pacer, std::vector<int64_t>(10, 20'000));
    for (size_t i = 1; i < r.size(); ++i) CHECK_EQ(r[i] - r[i - 1], int64_t(20'000));
    CHECK(!pacer.Active());
}

TEST(PacerMakesNoCatchUpFramesAfterAStall) {
    FramePacer pacer(kTps);
    pacer.SetTarget(100, false);
    std::vector<int64_t> work(30, 20'000);
    work[10] = 350'000;   // A 35 ms stall.
    const auto r = Run(pacer, work);
    // After the late frame, every interval is a full interval again: no short frames.
    for (size_t i = 11; i < r.size(); ++i) CHECK(r[i] - r[i - 1] >= 100'000);
    CHECK_EQ(r[11] - r[10], int64_t(100'000));
    CHECK_EQ(pacer.LateFrames(), uint64_t(1));
}

TEST(PacerKeepsPhaseWithinTheTolerance) {
    FramePacer pacer(kTps);
    pacer.SetTarget(100, false);
    std::vector<int64_t> work(20, 20'000);
    const auto r1 = Run(pacer, work);
    // A frame 0.1 ms late (below the 0.25 ms tolerance) keeps the schedule.
    int64_t now = r1.back() + 100'000 + 1'000;
    pacer.Deadline(now);
    pacer.Release(now);
    const int64_t next = pacer.Deadline(now + 1);
    CHECK_EQ(next, r1.back() + 200'000);
    CHECK_EQ(pacer.LateFrames(), uint64_t(0));
}

// SteamOS 3.9.8 (gamescope 261b9be): a VRR cap that schedules from each late release
// drifts slow (72 fps ran at 71.4-71.9). Flatline keeps the phase, so wake-up jitter
// below the tolerance must not lower the average rate.
TEST(PacerAverageHoldsTheCapUnderWakeJitter) {
    FramePacer pacer(kTps);
    pacer.SetTarget(72, false);
    int64_t now = 1'000'000, first = 0;
    uint32_t seed = 12345;
    const int frames = 3000;
    for (int i = 0; i < frames; ++i) {
        now += 20'000;                                     // The game could run at 500 fps.
        const int64_t deadline = pacer.Deadline(now);
        seed = seed * 1664525u + 1013904223u;
        const int64_t late = static_cast<int64_t>(seed >> 8) % 2'001;   // 0 to 0.2 ms late.
        if (deadline > now) now = deadline + late;
        pacer.Release(now);
        if (i == 0) first = now;
    }
    const double fps = (frames - 1) * static_cast<double>(kTps) / static_cast<double>(now - first);
    CHECK(std::abs(fps - 72.0) < 0.01);
    CHECK_EQ(pacer.LateFrames(), uint64_t(0));
}

// SteamOS 3.9.8 (gamescope 62707e1): a 30 fps game under a 60 fps cap at 120 Hz could
// settle at 24 fps. Flatline's cap is a clock, not a refresh count: a game slower than
// the cap is never held.
TEST(PacerNeverSlowsAGameThatCapsItselfBelowTheCap) {
    FramePacer pacer(kTps);
    pacer.SetTarget(60, false);
    const auto r = Run(pacer, std::vector<int64_t>(600, 333'333));   // The game's own 30 fps.
    for (size_t i = 1; i < r.size(); ++i) CHECK_EQ(r[i] - r[i - 1], int64_t(333'333));
}

TEST(PacerRampsTowardANewCap) {
    FramePacer pacer(kTps);
    pacer.SetTarget(100, true);
    Run(pacer, std::vector<int64_t>(10, 20'000));
    pacer.SetTarget(50, true);   // 100000 -> 200000 ticks.
    std::vector<int64_t> work(200, 20'000);
    const auto r = Run(pacer, work, 50'000'000);
    // Each step is at most 1% longer than the one before.
    for (size_t i = 2; i < r.size(); ++i) {
        const double a = static_cast<double>(r[i - 1] - r[i - 2]);
        const double b = static_cast<double>(r[i] - r[i - 1]);
        CHECK(b <= a * 1.0101 + 2);
    }
    CHECK(std::abs(pacer.IntervalTicks() - 200'000.0) < 1.0);
}

TEST(PacerStartsFromTheGameRateWhenRamping) {
    FramePacer pacer(kTps);
    Run(pacer, std::vector<int64_t>(60, 50'000));   // 200 fps uncapped.
    pacer.SetTarget(100, true);
    CHECK(pacer.IntervalTicks() < 60'000.0);         // Starts near the game's own interval...
    Run(pacer, std::vector<int64_t>(200, 20'000), 90'000'000);
    CHECK(std::abs(pacer.IntervalTicks() - 100'000.0) < 1.0);   // ...and arrives at the cap.
}

TEST(AntiCheatIsFoundByExeModuleOrFolder) {
    CHECK_EQ(DetectAntiCheat(L"C:\\Games\\cs2.exe", {}, {}), std::wstring(L"Valve Anti-Cheat"));
    CHECK_EQ(DetectAntiCheat(L"game.exe", {L"C:\\x\\EasyAntiCheat_EOS.dll"}, {}), std::wstring(L"Easy Anti-Cheat"));
    CHECK_EQ(DetectAntiCheat(L"game.exe", {L"BEClient_x64.dll"}, {}), std::wstring(L"BattlEye"));
    CHECK_EQ(DetectAntiCheat(L"game.exe", {}, {L"D:\\Steam\\common\\Elden Ring\\Game\\EasyAntiCheat"}), std::wstring(L"Easy Anti-Cheat"));
    CHECK_EQ(DetectAntiCheat(L"game.exe", {}, {L"start_protected_game.exe"}), std::wstring(L"Easy Anti-Cheat"));
    CHECK_EQ(DetectAntiCheat(L"ff7remake_.exe", {L"kernel32.dll", L"d3d11.dll", L"nvapi64.dll"}, {L"Engine", L"End", L"Manifest_UFSFiles_Win64.txt"}), std::wstring());
}

TEST(GameRulesKeepTheEngine) {
    GameRules rules;
    GameRule live{LimiterMode::Manual, 120, LimiterEngine::Live};
    rules.Set(L"live.exe", live);
    rules.Set(L"driver.exe", {LimiterMode::Recommended, 0, LimiterEngine::Driver});
    rules.Set(L"old.exe", {LimiterMode::Recommended, 0});
    rules.Set(L"ac.exe", {LimiterMode::Manual, 90, LimiterEngine::Live, true});
    std::wstringstream text;
    rules.Write(text);
    GameRules loaded;
    loaded.Read(text);
    CHECK(loaded.Get(L"live.exe").engine == LimiterEngine::Live);
    CHECK_EQ(loaded.Get(L"live.exe").manualFps, 120);
    CHECK(loaded.Get(L"driver.exe").engine == LimiterEngine::Driver);
    CHECK(loaded.Get(L"old.exe").engine == LimiterEngine::Default);
    CHECK(loaded.Get(L"ac.exe").antiCheatOverride);
    CHECK(!loaded.Get(L"live.exe").antiCheatOverride);
    std::wstringstream v14(L"ff7.exe|2|0\n");   // A 1.4 file: no engine field.
    loaded.Read(v14);
    CHECK(loaded.Get(L"ff7.exe").engine == LimiterEngine::Default);
}

TEST(FeaturesThatLoadIntoAGameAskFirst) {
    // (found, "Flatline anyway", checked, told before)
    CHECK(LoadAskFor(false, false, false, false) == LoadAsk::FirstTime);   // Closed: it couldn't be checked.
    CHECK(LoadAskFor(false, false, true, false) == LoadAsk::None);   // 2.18, EeK: no warning where nothing was found.
    CHECK(LoadAskFor(false, false, false, true) == LoadAsk::None);
    for (const bool checked : {false, true}) {
        CHECK(LoadAskFor(true, false, checked, false) == LoadAsk::Refuse);
        CHECK(LoadAskFor(true, false, checked, true) == LoadAsk::Refuse);    // Told before anti-cheat was found.
        CHECK(LoadAskFor(true, true, checked, true) == LoadAsk::Risk);       // "Flatline anyway" is for the limiter only.
        CHECK(LoadAskFor(false, true, checked, true) == LoadAsk::Risk);      // Not found right now (the game is closed), but it was.
    }
}

TEST(AllowingTheLimiterDespiteAntiCheatTurnsTheOtherFeaturesOff) {
    GameRule rule{LimiterMode::Manual, 90, LimiterEngine::Live};
    rule.motionMode = 4;
    rule.hdrFix = rule.sdrHdr = true;
    rule.AllowLimiterDespiteAntiCheat();
    CHECK(rule.antiCheatOverride && !rule.LoadsFeatures());
    CHECK_EQ(rule.manualFps, 90);
}

// Saved before 2.01 (no load-told): a game with the anti-cheat override was never asked about the
// features, so they are off; elsewhere what was on stays on, without a notice.
TEST(RulesFromBeforeTheLoadQuestion) {
    std::wstringstream old(L"ac.exe|1|90|0|2|1|-1|4|0|0|1|1|1|0|100|1|0|1|0|0|0|0|0|90\n"
                           L"plain.exe|1|90|0|2|0|-1|4|0|0|1|1|1|0|100|0|0|1|0|0|0|0|0|90\n"
                           L"none.exe|1|90|0|2|0|-1|0|0|0|0|1|1|0|100|0|0|1|0|0|0|0|0|90\n");
    GameRules rules;
    rules.Read(old);
    CHECK(rules.Get(L"ac.exe").antiCheatOverride && !rules.Get(L"ac.exe").LoadsFeatures());
    CHECK_EQ(rules.Get(L"plain.exe").motionMode, 4);
    CHECK(rules.Get(L"plain.exe").hdrFix && rules.Get(L"plain.exe").loadTold);
    CHECK(!rules.Get(L"none.exe").loadTold);
    std::wstring exe;
    GameRule rule;
    CHECK(ReadAppProfile(L"exe=ac.exe\nanticheat-override=1\nmotion=steady-motion\nsdr-hdr=1\n", exe, rule));
    CHECK(rule.antiCheatOverride && !rule.LoadsFeatures());
    CHECK(ReadAppProfile(L"exe=plain.exe\nhdr-fix=1\n", exe, rule));
    CHECK(rule.hdrFix && rule.loadTold);
    CHECK(ReadAppProfile(L"exe=ac.exe\nanticheat-override=1\nmotion=steady-motion\nload-told=1\n", exe, rule));
    CHECK_EQ(rule.motionMode, 4);   // Asked since, and turned on.
}

TEST(UpscalerIsFoundFromModules) {
    const auto dlss = DetectUpscaler({L"C:\\Games\\X\\nvngx_dlss.dll", L"nvngx_dlssg.dll", L"d3d12.dll"});
    CHECK_EQ(dlss.name, std::wstring(L"DLSS"));
    CHECK(dlss.frameGeneration);
    CHECK_EQ(dlss.modulePath, std::wstring(L"C:\\Games\\X\\nvngx_dlss.dll"));
    CHECK_EQ(DetectUpscaler({L"libxess.dll"}).name, std::wstring(L"XeSS"));
    CHECK_EQ(DetectUpscaler({L"amd_fidelityfx_dx12.dll"}).name, std::wstring(L"FSR"));
    CHECK(DetectUpscaler({L"kernel32.dll"}).name.empty());
}

TEST(DlssModeFollowsTheSizeWhenAModTurnsFsrIntoDlss) {
    // Dead Island 2 with OptiScaler at 4K: DLSS is given Ultra Performance in all three modes.
    for (const bool translated : {true, false}) {
        CHECK_EQ(ShownDlssQuality(kPacerQualityUltraPerformance, translated, 2560, 3840), int32_t{kPacerQualityQuality});
        CHECK_EQ(ShownDlssQuality(kPacerQualityUltraPerformance, translated, 2259, 3840), int32_t{kPacerQualityBalanced});
        CHECK_EQ(ShownDlssQuality(kPacerQualityUltraPerformance, translated, 1920, 3840), int32_t{kPacerQualityPerformance});
        CHECK_EQ(ShownDlssQuality(kPacerQualityUltraPerformance, translated, 1280, 3840), int32_t{kPacerQualityUltraPerformance});
    }
    // The mode kept from before a change in the game's menu.
    CHECK_EQ(ShownDlssQuality(kPacerQualityPerformance, true, 2560, 3840), int32_t{kPacerQualityQuality});
    // DLSS's own sizes at 4K and 1440p, and native.
    CHECK_EQ(PacerQualityFromSize(2227, 3840), int32_t{kPacerQualityBalanced});
    CHECK_EQ(PacerQualityFromSize(1485, 2560), int32_t{kPacerQualityBalanced});
    CHECK_EQ(PacerQualityFromSize(853, 2560), int32_t{kPacerQualityUltraPerformance});
    CHECK_EQ(PacerQualityFromSize(2954, 3840), int32_t{kPacerQualityUltraQuality});
    CHECK_EQ(PacerQualityFromSize(3840, 3840), int32_t{kPacerQualityNative});
    // A DLSS game's own word stands while dynamic resolution moves the size, and without a size.
    CHECK_EQ(ShownDlssQuality(kPacerQualityQuality, false, 1920, 3840), int32_t{kPacerQualityQuality});
    CHECK_EQ(ShownDlssQuality(kPacerQualityUltraPerformance, true, 0, 3840), int32_t{kPacerQualityUltraPerformance});
    // The preset hint: a letter or "Latest", which showed as "Default" before.
    CHECK_EQ(DlssPresetHint(11), 11);
    CHECK_EQ(DlssPresetHint(0xFFFFFF), 0xFFFFFF);
    CHECK_EQ(DlssPresetHint(500), 0);
}

TEST(DlssPresetsPerPart) {
    DlssPresetSource sr, rr, fg;
    CHECK(DlssPresetSummary(sr, rr, fg).empty());                 // Nothing in use.
    sr.used = true;
    CHECK(DlssPresetSummary(sr, rr, fg).empty());                 // In use, nothing known.
    sr.game = 11;
    CHECK_EQ(DlssPresetSummary(sr, rr, fg), std::wstring(L"K"));  // SR alone: unlabeled, as before.
    sr.forced = 13;
    CHECK_EQ(DlssPresetSummary(sr, rr, fg), std::wstring(L"M"));  // Forced beats the game's hint.
    sr.applied = 12;
    CHECK_EQ(DlssPresetSummary(sr, rr, fg), std::wstring(L"L"));  // Applied beats forced.
    rr.used = true; rr.forced = 5;
    fg.used = true;
    CHECK_EQ(DlssPresetSummary(sr, rr, fg), std::wstring(L"SR\u00A0L \u00B7 RR\u00A0E \u00B7 FG\u00A0\u2014"));
    fg.forced = 0xFFFFFF;
    CHECK_EQ(DlssPresetSummary(sr, rr, fg), std::wstring(L"SR\u00A0L \u00B7 RR\u00A0E \u00B7 FG\u00A0Latest"));
    DlssPresetSource off; off.used = true; off.forced = 0xFFFFFE; off.game = 11;
    CHECK_EQ(DlssEffectivePreset(off), 11);                       // "Default" in the profile: the game's own.
    off.game = -1;
    CHECK_EQ(DlssPresetName(DlssEffectivePreset(off)), std::wstring(L"Default"));
    DlssPresetSource rrOnly; rrOnly.used = true; rrOnly.game = 4;
    CHECK_EQ(DlssPresetSummary({}, rrOnly, {}), std::wstring(L"RR\u00A0D"));
    CHECK(DetectUpscaler({L"nvngx_dlss.dll"}).superResolution);
    CHECK(!DetectUpscaler({L"nvngx_dlssd.dll"}).superResolution);
}

TEST(DriverSuppliedDlssIsRecognized) {
    const std::wstring sr = L"C:\\ProgramData\\NVIDIA\\NGX\\models\\dlss\\versions\\20317184\\files\\160_E658700.bin";
    const std::wstring rr = L"C:\\ProgramData\\NVIDIA\\NGX\\models\\dlssd\\versions\\20317184\\files\\161_E658700.bin";
    const std::wstring fg = L"C:\\ProgramData\\NVIDIA\\NGX\\models\\dlssg\\versions\\20317184\\files\\162_E658700.bin";
    CHECK(DriverDlssFeature(sr) == DriverDlss::SuperResolution);
    CHECK(DriverDlssFeature(rr) == DriverDlss::RayReconstruction);
    CHECK(DriverDlssFeature(fg) == DriverDlss::FrameGeneration);
    CHECK(DriverDlssFeature(L"C:\\Games\\X\\nvngx_dlss.dll") == DriverDlss::None);
    CHECK_EQ(DriverDlssFolderVersion(sr), std::wstring(L"310.4.0"));
    CHECK(DriverDlssFolderVersion(L"C:\\Games\\X\\nvngx_dlss.dll").empty());
    CHECK_EQ(DriverDlssFolderNumber(L"20317184"), 20317184u);
    CHECK_EQ(DriverDlssFolderNumber(L"abc"), 0u);
    const auto found = DetectUpscaler({L"C:\\Games\\X\\nvngx_dlss.dll", sr, rr, fg});
    CHECK_EQ(found.name, std::wstring(L"DLSS"));
    CHECK_EQ(found.driverModulePath, sr);
    CHECK(found.rayReconstruction && found.frameGeneration);
    CHECK_EQ(DetectUpscaler({rr}).name, std::wstring(L"DLSS"));
}

TEST(AppProfilesRoundTrip) {
    GameRule rule{LimiterMode::Manual, 117, LimiterEngine::Live, true, 1};
    std::wstring exe;
    GameRule loaded;
    CHECK(ReadAppProfile(WriteAppProfile(L"Game.exe", rule), exe, loaded));
    CHECK_EQ(exe, std::wstring(L"Game.exe"));
    CHECK(loaded.mode == LimiterMode::Manual);
    CHECK_EQ(loaded.manualFps, 117);
    CHECK(loaded.engine == LimiterEngine::Live);
    CHECK(loaded.antiCheatOverride);
    CHECK_EQ(loaded.pacing, 1);
    CHECK(!ReadAppProfile(L"mode=manual\n", exe, loaded));
    CHECK_EQ(AppProfileFileName(L"My:Game.exe"), std::wstring(L"my_game.exe.ini"));
    GameRule fresh;
    CHECK(ReadAppProfile(L"exe=x.exe\r\nmode=nvidia\r\n", exe, fresh));
    CHECK(fresh.mode == LimiterMode::Recommended);
    CHECK_EQ(fresh.pacing, -1);
}

TEST(WindowedGamesNeedA3dRuntimeAndArentDesktopApps) {
    CHECK(LooksLikeWindowedGame(L"Game.exe", {L"C:\\Windows\\System32\\d3d12.dll", L"kernel32.dll", L"steam_api64.dll"}));
    CHECK(LooksLikeWindowedGame(L"old.exe", {L"D3D9.DLL", L"XINPUT1_3.DLL", L"binkw32.dll"}));
    CHECK(!LooksLikeWindowedGame(L"Game.exe", {L"kernel32.dll", L"user32.dll"}));
    CHECK(!LooksLikeWindowedGame(L"chrome.exe", {L"d3d11.dll"}));
    CHECK(!LooksLikeWindowedGame(L"C:\\Windows\\System32\\Taskmgr.exe", {L"d3d11.dll"}));
}

// 1.71: which swap chain the limiter paces when more than one presents.
TEST(OverlayWindowStylesAreRecognized) {
    // A frame-warp add-on's extra-frames window and Flatline's own presenter:
    // topmost, no focus, layered, click-through, tool window, no redirection bitmap.
    CHECK(IsOverlayWindowStyle(0x00000008 | kExStyleNoActivate | kExStyleLayered | kExStyleTransparent | 0x00000080 | 0x00200000));
    CHECK(IsOverlayWindowStyle(kExStyleLayered | kExStyleTransparent));   // Click-through.
    CHECK(IsOverlayWindowStyle(kExStyleNoActivate));                      // Never takes focus.
    CHECK(!IsOverlayWindowStyle(0));                                       // A borderless game window.
    CHECK(!IsOverlayWindowStyle(0x00040000 | 0x00000100));                // WS_EX_APPWINDOW | WS_EX_WINDOWEDGE.
    CHECK(!IsOverlayWindowStyle(kExStyleLayered));                         // A fading window still takes clicks.
    CHECK(!IsOverlayWindowStyle(kExStyleTransparent));                     // Not layered: still a real window.
}

TEST(OnlyOneSwapChainIsPaced) {
    PacedChain none;
    CHECK(TakesPacing(none, false, false));   // The first one presenting is paced.
    CHECK(TakesPacing(none, false, true));    // An overlay too, when it is all there is.

    PacedChain game{true, false, false};
    CHECK(TakesPacing(game, true, false));    // The paced one stays paced.
    CHECK(!TakesPacing(game, false, false));  // A second real window doesn't split the cap.
    CHECK(!TakesPacing(game, false, true));   // An overlay's frames pass straight through.

    PacedChain gameGone{true, true, false};
    CHECK(TakesPacing(gameGone, false, false));   // The game made a new swap chain.
    CHECK(TakesPacing(gameGone, false, true));    // Only an overlay presents now (a loading pause).
}

TEST(RealWindowTakesPacingBackFromOverlay) {
    // An overlay was paced while the game didn't present (or after it made a new
    // swap chain). The game's chain takes over at once, though the overlay keeps
    // presenting, so the cap never stays on the overlay's frames.
    PacedChain overlay{true, false, true};
    CHECK(TakesPacing(overlay, false, false));
    CHECK(!TakesPacing(overlay, false, true));   // Another overlay doesn't.
    CHECK(TakesPacing(overlay, true, true));     // The overlay itself while nothing else presents.
}
