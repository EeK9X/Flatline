// Hide tearing (core/tear_hide.h): the display's phase, the share of its refreshes, and the hand-over,
// against a simulated game, GPU and display.
#include "check.h"

#include <algorithm>
#include <cmath>
#include <random>
#include <sstream>
#include <vector>

#include "core/limiter_store.h"
#include "core/tear_hide.h"

using namespace spikebuster::core;

namespace {
constexpr int64_t kTps = 10'000'000;
constexpr int kShown = 1080, kAll = 1125;

struct Scene { double cpu = 0.35, gpu = 0.5, noise = 0.05, spikes = 0.002; };   // Shares of a refresh.
struct Result {
    int refreshes = 0, repeats = 0, drops = 0;
    double lag = 0, lagMost = 0;    // From the game's start of a frame to its refresh, in refreshes.
    int visibleTears = 0, frames = 0;
    double fps = 0;
};

// The game starts a frame when the one before is let go, needs the CPU, then the GPU (which starts on it part way
// through), and the display swaps at a refresh (whole frames, in order) or at once (the tear line).
struct Play {
    TearHider hider{kTps};
    std::mt19937 random{7};
    double hz, period, start = 0, gpuFree = 0, lastUp = 0, upBefore[2] = {};
    int share;
    TearHideWay way;
    std::vector<std::pair<double, double>> pending;   // When each frame goes up, and the refresh it was for.
    Play(double refreshHz, double cap, TearHideWay w) : hz(refreshHz), period(kTps / refreshHz), share(RefreshShare(refreshHz, cap)), way(w) { start = period * 3.3; }

    Result Run(double seconds, const Scene& scene) {
        Result r;
        std::normal_distribution<double> normal;
        std::uniform_real_distribution<double> any;
        const RefreshGrid grid{0, period};
        const double from = start, upFrom = lastUp;
        double lag = 0;
        while (start - from < seconds * kTps) {
            const double cpu = scene.cpu * std::max(0.5, 1 + scene.noise * normal(random)) * period;
            double gpu = scene.gpu * std::max(0.5, 1 + scene.noise * normal(random)) * period;
            if (any(random) < scene.spikes) gpu *= 1.5;
            const double ready = start + cpu;
            const double done = std::max(ready, std::max(gpuFree, start + 0.4 * cpu) + gpu);
            gpuFree = done;
            while (!pending.empty() && pending.front().first <= ready) {
                hider.Shown(static_cast<int>(std::lround((pending.front().first - pending.front().second) / period)), static_cast<int64_t>(ready));
                pending.erase(pending.begin());
            }
            const auto slot = hider.Slot(static_cast<int64_t>(ready), grid, share, way, 0, 1 - double(kShown) / kAll);
            const double at = std::max<double>(static_cast<double>(slot), ready) + 200 * any(random);   // Up to 0.02 ms late.
            hider.Handed(static_cast<int64_t>(at), done <= at);
            double up;
            if (way == TearHideWay::WholeFrames) {
                up = std::max(grid.AtOrAfter(std::max(at, done) + 0.0004 * kTps), lastUp + period);   // This display wants 0.4 ms.
                pending.push_back({up, hider.Target()});
            } else {
                up = std::max(at, done);
                const double phase = up - grid.AtOrBefore(up);
                if (phase > (1 - double(kShown) / kAll) * period) ++r.visibleTears;
            }
            lag += (up - start) / period;
            r.lagMost = std::max(r.lagMost, (up - start) / period);
            if (lastUp > 0) r.repeats += std::max(0, static_cast<int>(std::lround((up - lastUp) / period)) - share);
            start = std::max(at, upBefore[1]);   // Direct3D lets a game get three frames ahead and no more.
            upBefore[1] = upBefore[0];
            upBefore[0] = lastUp = up;
            ++r.frames;
        }
        r.refreshes = static_cast<int>(std::lround((lastUp - upFrom) / period));
        r.lag = lag / r.frames;
        r.fps = r.frames / seconds;
        return r;
    }
};
}

TEST(RefreshPhaseFindsTheBlankAndHoldsItThroughNoise) {
    RefreshPhase phase;
    const double period = kTps / 59.94, blank = 123456.0;
    phase.Reset(period, kShown, kAll);
    std::mt19937 random(3);
    std::uniform_real_distribution<double> any;
    for (int i = 0; i < 400; ++i) {
        const double now = i * 400'000.0 + any(random) * 100'000;
        double into = std::fmod(now - blank + 1e6 * period, period);                 // Since a blank began.
        const int line = static_cast<int>(into / period * kAll) - (kAll - kShown);     // Negative: in the blank, Windows gives no line.
        if (line >= 0) phase.Add(now + (i % 50 == 49 ? 0.2 * period : 0), line);         // Now and then the thread was held up.
    }
    CHECK(phase.Now() == RefreshPhase::Verdict::Steady);
    const double last = blank + std::round(400 * 400'000.0 / period) * period;
    const double off = phase.Grid().At(last) - last;
    CHECK(std::fabs(off) < 0.002 * period);
}

TEST(RefreshPhaseFollowsADisplayWhoseClockIsABitOff) {
    for (double off : {0.9995, 1.0005}) {
        RefreshPhase phase;
        const double period = kTps / 360.0;
        phase.Reset(period, kShown, kAll);
        double now = 0;
        for (int i = 0; i < 300; ++i) {
            now += (i < 30 ? 31 : 97) * 10'000.0 + 777 * (i % 7);
            const int line = static_cast<int>(std::fmod(now, period * off) / (period * off) * kAll) - (kAll - kShown);
            if (line >= 0) phase.Add(now, line);
        }
        CHECK(phase.Now() == RefreshPhase::Verdict::Steady);
        const double blank = std::round(now / (period * off)) * period * off;
        CHECK(std::fabs(phase.Grid().At(blank) - blank) < 0.01 * period);
    }
}

TEST(RefreshPhaseSeesADisplayThatFollowsTheGame) {
    // G-SYNC at 131 fps on a 144 Hz display: each refresh draws at full speed, then waits for the next frame.
    RefreshPhase phase;
    const double period = kTps / 144.0, frame = kTps / 131.0;
    phase.Reset(period, kShown, kAll);
    for (int i = 0; i < 60; ++i) {
        const double now = i * 400'003.0;
        const int line = static_cast<int>(std::fmod(now, frame) / period * kAll);
        if (line < kShown) phase.Add(now, line);
    }
    CHECK(phase.Now() == RefreshPhase::Verdict::Varies);
}

TEST(RefreshShareNeverGoesAboveTheCap) {
    CHECK_EQ(RefreshShare(144, 0), 1);
    CHECK_EQ(RefreshShare(60, 59), 1);
    CHECK_EQ(RefreshShare(59.94, 60), 1);
    CHECK_EQ(RefreshShare(120, 60), 2);
    CHECK_EQ(RefreshShare(144, 60), 3);    // 48: 72 is above the cap.
    CHECK_EQ(RefreshShare(144, 100), 2);
    CHECK_EQ(RefreshShare(60, 20), 3);
    CHECK_EQ(RefreshShare(60, 5), 3);      // Not below 20.
    CHECK_EQ(RefreshShare(0, 60), 1);
    // The cap Manual starts with leaves room for G-SYNC. It still means the full rate.
    for (int hz : {60, 120, 144, 165, 240, 360}) CHECK_EQ(RefreshShare(hz, TearHideCap(RecommendedCapFps(hz), RecommendedCapFps(hz))), 1);
    CHECK_EQ(RefreshShare(144, TearHideCap(100, 138)), 2);
    for (double hz : {60.0, 75.0, 119.88, 144.0, 165.0, 240.0, 360.0})
        for (double cap = 20; cap < 400; cap += 7) CHECK(hz / RefreshShare(hz, cap) <= std::max(cap * 1.031, hz / 2 < 20 ? hz : 0.0) || hz / (RefreshShare(hz, cap) + 1) < 20);
}

TEST(WholeFramesAreEvenWithLittleLagWhileTheGpuKeepsUp) {
    for (double hz : {60.0, 144.0}) {
        Play play(hz, 0, TearHideWay::WholeFrames);
        play.Run(5, {});
        const auto r = play.Run(60, {});
        CHECK(std::fabs(r.fps - hz) < 0.1);
        CHECK(r.repeats <= 20);          // Single slow frames, and their way back.
        CHECK(r.lag < 1.35);             // One refresh of work and the lead; V-Sync's full line is 3 or more.
    }
}

TEST(WholeFramesStayEvenWithABusyGpu) {
    for (double gpu : {0.8, 0.9, 0.95}) {
        Play play(60, 0, TearHideWay::WholeFrames);
        play.Run(20, {0.35, gpu, 0.04, 0});
        const auto r = play.Run(120, {0.35, gpu, 0.04, 0});
        CHECK(r.repeats * 1000.0 / r.refreshes < 15);   // RTSS's way tears in 500 of 1,000 from 90% on.
        CHECK(r.lag < 2.4);                             // One frame waits at the most.
    }
}

TEST(WholeFramesEmptyTheLineOnceThereIsRoomAgain) {
    Play play(60, 0, TearHideWay::WholeFrames);
    play.Run(20, {0.35, 0.92, 0.03, 0});
    play.Run(320, {0.35, 0.3, 0.03, 0});
    const auto r = play.Run(20, {0.35, 0.3, 0.03, 0});
    CHECK(r.lag < 1.3);
    CHECK_EQ(r.repeats, 0);
}

TEST(WholeFramesCostNoFramesInAGameThatIsTooSlow) {
    Play play(60, 0, TearHideWay::WholeFrames);
    const auto r = play.Run(60, {0.35, 1.3, 0.04, 0});
    CHECK(r.fps > 45.5);       // All the GPU can do (46.2).
    CHECK(r.lagMost < 5.5);    // Direct3D's three frames, as with V-Sync.
}

TEST(WholeFramesGiveEveryRefreshItsShare) {
    Play play(120, 60, TearHideWay::WholeFrames);
    play.Run(5, {});
    const auto r = play.Run(60, {0.5, 1.0, 0.05, 0});
    CHECK(std::fabs(r.fps - 60) < 0.1);
    CHECK(r.repeats <= 2);
}

TEST(WholeFramesTakeUpTheBeatAfterAStall) {
    Play play(60, 0, TearHideWay::WholeFrames);
    play.Run(5, {0.35, 0.3, 0, 0});
    play.start += 1.37 * kTps;   // A loading screen.
    const auto r = play.Run(5, {0.35, 0.3, 0, 0});
    CHECK(r.lag < 1.3);
    CHECK(std::fabs(r.fps - 60) < 1);
}

TEST(TheTearLineStaysInTheBlankWhileTheGpuKeepsUp) {
    Play play(60, 0, TearHideWay::TearLine);
    const auto r = play.Run(60, {0.35, 0.4, 0.05, 0});
    CHECK_EQ(r.visibleTears, 0);
    CHECK(std::fabs(r.fps - 60) < 0.1);
    CHECK(r.lag < 1.1);
    // Busy, it tears and keeps its pace: the trade this way makes.
    const auto busy = play.Run(60, {0.35, 0.9, 0.05, 0});
    CHECK(busy.visibleTears > busy.frames / 4);
}

TEST(TheTearLineMovesWithItsSlider) {
    const RefreshGrid grid{0, 166'667};
    TearHider up(kTps), middle(kTps), down(kTps);
    const int64_t now = 1'100'000;   // 0.6 of a refresh after one.
    const auto at = middle.Slot(now, grid, 1, TearHideWay::TearLine, 0, 0.04);
    CHECK(std::llabs(down.Slot(now, grid, 1, TearHideWay::TearLine, 0.05, 0.04) - at - 8333) <= 1);
    CHECK(std::llabs(up.Slot(now, grid, 1, TearHideWay::TearLine, -0.05, 0.04) - at + 8333) <= 1);
    // The present call takes time of its own, and the slot makes up for it.
    TearHider slow(kTps);
    slow.CallTook(3000);
    CHECK(std::llabs(slow.Slot(now, grid, 1, TearHideWay::TearLine, 0, 0.04) - at + 3000) <= 1);
}

TEST(TheLeadGrowsForADisplayThatWantsFramesEarlier) {
    TearHider hider(kTps);
    const RefreshGrid grid{0, 166'667};
    int64_t now = 1'000'000;
    now = hider.Slot(now, grid, 1, TearHideWay::WholeFrames);
    const double before = hider.BeforeTicks();
    hider.Handed(now, true);
    hider.Shown(1, now + 1);      // Ready in time, and still late.
    now = hider.Slot(now + 50'000, grid, 1, TearHideWay::WholeFrames);
    CHECK(hider.BeforeTicks() > before);
    // Late because of the GPU: handing it over earlier wouldn't help.
    TearHider busy(kTps);
    now = busy.Slot(1'000'000, grid, 1, TearHideWay::WholeFrames);
    busy.Handed(now, false);
    busy.Shown(1, now + 1);
    busy.Slot(now + 50'000, grid, 1, TearHideWay::WholeFrames);
    CHECK(std::fabs(busy.BeforeTicks() - before) < 1);
}

TEST(TheCompositorsRefreshIsNotTakenForAWaitingFrame) {
    TearHider hider(kTps);
    const RefreshGrid grid{0, 166'667};
    int64_t now = 1'000'000;
    for (int i = 0; i < 60 * 300; ++i) {
        now = hider.Slot(now, grid, 1, TearHideWay::WholeFrames);
        hider.Handed(now, true);
        now += 60'000;
        hider.Shown(1, now);   // Every frame, always.
    }
    CHECK(hider.Drains() <= 2);
    CHECK_EQ(hider.Behind(), 0);
}

TEST(TwoSlowFramesAShortWhileApartDontLeaveAFrameWaiting) {
    for (double apart : {5.0, 9.0, 30.0}) {
        Play play(60, 0, TearHideWay::WholeFrames);
        const Scene calm{0.35, 0.5, 0.03, 0};
        play.Run(10, calm);
        for (int i = 0; i < 2; ++i) {
            play.Run(0.016, {0.35, 1.6, 0, 0});
            play.Run(apart, calm);
        }
        play.Run(20, calm);
        CHECK(play.Run(20, calm).lag < 1.3);
    }
}

TEST(WholeFramesAreNeverRefusedOrTorn) {
    const auto plain = WholeFrameArguments(0, kDxgiAllowTearing | kDxgiDoNotWait | 0x4u);
    CHECK(plain.syncInterval == 1);
    CHECK(plain.flags == 0x4u);   // The game's other flags stay.
    CHECK(WholeFrameArguments(2, 0).syncInterval == 2);
}

TEST(HideTearingSaysWhyItDoesNothing) {
    const auto text = [](TearHideBlock block, TearHideState state) { return std::wstring(TearHideText(block, state, true, false)); };
    CHECK(text(TearHideBlock::None, TearHideState::Varies).find(L"G-SYNC") != std::wstring::npos);
    CHECK(text(TearHideBlock::None, TearHideState::TearLineOnce).find(L"restart the game") != std::wstring::npos);
    CHECK(text(TearHideBlock::NvidiaPacing, TearHideState::Off).find(L"NVIDIA pacing") != std::wstring::npos);
    CHECK(std::wstring(TearHideText(TearHideBlock::None, TearHideState::Off, true, true)).find(L"Restart") == 0);
}

TEST(HideTearingIsSavedPerGameAndOffInOlderFiles) {
    GameRule rule;
    CHECK(!rule.hideTearing);
    rule.hideTearing = true;
    GameRules rules, loaded;
    rules.Set(L"Game.exe", rule);
    std::wstringstream text;
    rules.Write(text);
    loaded.Read(text);
    CHECK(loaded.Get(L"game.exe").hideTearing);
    std::wstring exe;
    GameRule fromProfile;
    CHECK(ReadAppProfile(WriteAppProfile(L"Game.exe", rule), exe, fromProfile));
    CHECK(fromProfile.hideTearing);
    std::wstringstream old(L"a.exe|1|90|0|2|0|-1|0|0|0|0|1|1|0|100|0|0|1|0|0|0|1|0|90|0|100\n");   // 2.19 to 2.23.
    loaded.Read(old);
    CHECK(!loaded.Get(L"a.exe").hideTearing);
}
