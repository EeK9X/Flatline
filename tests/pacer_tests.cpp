#include "check.h"

#include "core/anticheat.h"
#include "core/frame_pacer.h"
#include "core/precise_wait.h"
#include "core/game_filter.h"
#include "core/limiter_store.h"
#include "core/upscaler.h"

#include <cmath>
#include <cstdio>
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

TEST(UpscalerIsFoundFromModules) {
    const auto dlss = DetectUpscaler({L"C:\\Games\\X\\nvngx_dlss.dll", L"nvngx_dlssg.dll", L"d3d12.dll"});
    CHECK_EQ(dlss.name, std::wstring(L"DLSS"));
    CHECK(dlss.frameGeneration);
    CHECK_EQ(dlss.modulePath, std::wstring(L"C:\\Games\\X\\nvngx_dlss.dll"));
    CHECK_EQ(DetectUpscaler({L"libxess.dll"}).name, std::wstring(L"XeSS"));
    CHECK_EQ(DetectUpscaler({L"amd_fidelityfx_dx12.dll"}).name, std::wstring(L"FSR"));
    CHECK(DetectUpscaler({L"kernel32.dll"}).name.empty());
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

namespace {

struct WaitResult { double avgSpinMs = 0; int misses = 0; };

// Simulates `waits` limiter waits of 8 ms. A timer sleep wakes 0.05 ms late; a sleep
// longer than 1.5 ms lets the CPU reach deep idle, and 1 in 50 of those wakes another
// 0.6 ms late (gamescope 055902c measured 0.33-0.72 ms on 2% of wakeups).
WaitResult SimulateWaits(bool preWake, int waits) {
    PreciseWait plan(static_cast<double>(kTps));
    uint32_t seed = 7;
    double spinTotal = 0;
    WaitResult r;
    for (int i = 0; i < waits; ++i) {
        double now = 0;
        const double deadline = 80'000;
        for (;;) {
            const auto step = plan.Next(deadline - now, preWake);
            if (step.kind == PreciseWait::Step::Done) break;
            if (step.kind == PreciseWait::Step::Spin) { spinTotal += deadline - now; now = deadline; break; }
            double actual = step.ticks + 500;
            seed = seed * 1664525u + 1013904223u;
            if (step.ticks > 15'000 && (seed >> 8) % 50 == 0) actual += 6'000;
            now += actual;
            plan.Slept(step, actual, preWake);
        }
        if (now - deadline > 1'000) ++r.misses;   // Over 0.1 ms after the slot.
    }
    r.avgSpinMs = spinTotal / waits / (kTps / 1000.0);
    return r;
}

} // namespace

TEST(PreciseWaitWithoutPreWakeSleepsOnceThenSpins) {
    PreciseWait plan(static_cast<double>(kTps));
    const auto step = plan.Next(80'000, false);
    CHECK(step.kind == PreciseWait::Step::Sleep);
    CHECK(std::abs(step.ticks - (80'000 - plan.SpinTicks())) < 1e-9);
    CHECK(!step.shortSleep);
    CHECK(plan.Next(plan.SpinTicks() - 1, false).kind == PreciseWait::Step::Spin);
    CHECK(plan.Next(0, false).kind == PreciseWait::Step::Done);
}

TEST(PreWakeEndsTheLongSleepEarlyThenSleepsShort) {
    PreciseWait plan(static_cast<double>(kTps));
    const double lead = kTps * PreciseWait::kPreWakeMs / 1000.0;
    const auto first = plan.Next(80'000, true);
    CHECK(first.kind == PreciseWait::Step::Sleep && !first.shortSleep);
    CHECK(std::abs(first.ticks - (80'000 - plan.SpinTicks() - lead)) < 1e-9);
    const auto second = plan.Next(plan.SpinTicks() + lead, true);
    CHECK(second.kind == PreciseWait::Step::Sleep && second.shortSleep);
    // A long sleep that wakes 0.6 ms late doesn't teach a longer spin: the lead covers it.
    const double spin = plan.SpinTicks();
    plan.Slept(first, first.ticks + 6'000, true);
    CHECK(plan.SpinTicks() == spin);
}

TEST(PreWakeAvoidsLateDeepIdleWakeupsWithoutMoreSpin) {
    const auto off = SimulateWaits(false, 5000);
    const auto on = SimulateWaits(true, 5000);
    CHECK(off.misses > 0);          // One long sleep: a deep-idle wakeup can outrun the spin.
    CHECK_EQ(on.misses, 0);
    CHECK(on.avgSpinMs <= off.avgSpinMs);
}
