// The load-based cap (1.90): its steps, when it moves, and a simulation of whole play
// sessions through the real FramePacer, against a fixed cap and one that chases the load.
#include "check.h"

#include "core/frame_pacer.h"
#include "core/limiter_store.h"
#include "core/load_cap.h"

#include <algorithm>
#include <cmath>
#include <functional>
#include <random>
#include <sstream>
#include <vector>

using namespace spikebuster::core;

namespace {

constexpr double kTps = 10'000'000;

struct Result {
    double fps = 0;
    double unevenPct = 0;          // Frames shown more than 0.5 ms closer or farther apart than the two before.
    double movesPerMinute = 0;
    double lowest = 1e9;           // Lowest cap used.
    std::vector<double> caps;      // The cap once a second.
};

enum class Kind { Fixed, Chase, Steps };

// A game on a 144 Hz VRR display with Smooth pacing. gpuMs(seconds) is the GPU's time for
// a frame; the CPU needs 4 ms and hands over the GPU's work from 30% of that on. The GPU
// keeps at most one frame waiting. With time to spare it lowers its clock, so a frame takes
// up to `slowest` times as long, as far as that keeps the GPU 80% busy.
Result Play(Kind kind, double cap, double low, double seconds, unsigned seed, const std::function<double(double)>& gpuMs, double noise = 1, double slowest = 1) {
    std::mt19937 rng(seed);
    auto normal = [&] {   // Box-Muller: the same numbers with every standard library.
        const double u = (rng() + 1.0) / 4294967297.0, v = rng() / 4294967296.0;
        return noise * std::sqrt(-2 * std::log(u)) * std::cos(6.283185307179586 * v);
    };
    FramePacer pacer(static_cast<int64_t>(kTps));
    LoadCap load(static_cast<int64_t>(kTps));
    load.Configure(cap, low);
    double chase = cap, chaseSince = 1, chaseBusy = 0;
    int chaseMoves = 0;
    double start = 1, done = 0, shown = 0, drift = 0, second = 1;
    std::vector<double> gaps;
    Result out;
    for (long frame = 0; start < 1 + seconds; ++frame) {
        const double now = kind == Kind::Steps ? load.TargetFps() : kind == Kind::Chase ? chase : cap;
        pacer.SetTarget(now, true);
        out.lowest = std::min(out.lowest, now);
        if (start >= second) { out.caps.push_back(now); ++second; }
        drift = 0.97 * drift + 0.243 * normal() * 0.03;
        const double fullSpeed = gpuMs(start - 1) * (1 + drift + 0.015 * normal()) / 1000;
        const double gpu = fullSpeed * std::clamp(0.8 / (now * fullSpeed), 1.0, slowest);
        const double cpu = (4.0 + 0.3 * normal()) / 1000;
        const double arrived = start + cpu;
        const double interval = pacer.IntervalTicks();
        const double released = std::max(arrived, static_cast<double>(pacer.Deadline(static_cast<int64_t>(arrived * kTps))) / kTps);
        pacer.Release(static_cast<int64_t>(released * kTps));
        const double before = done;
        done = std::max(done, start + 0.3 * cpu) + gpu;
        const double show = std::max({done, released, shown + 1 / 144.0});
        if (shown > 0) gaps.push_back((show - shown) * 1000);
        shown = show;
        const double next = std::max(released, before);
        if (kind == Kind::Steps) {
            LoadCapFrame f;
            f.now = static_cast<int64_t>(next * kTps);
            f.intervalTicks = interval;
            f.cpuTicks = cpu * kTps;
            f.gpuPending = done > next;
            if (frame % LoadCap::kSampleEvery == 0) f.workTicks = std::min(done, next) * kTps - start * kTps;
            load.OnFrame(f);
        } else if (kind == Kind::Chase) {
            // As the tools that follow GPU use: 2 fps at a time, once a second, for 89 to 94% busy.
            chaseBusy += gpu;
            if (next - chaseSince >= 1) {
                const double busy = chaseBusy / (next - chaseSince);
                const double was = chase;
                if (busy > 0.94) chase = std::max(low, chase - 2);
                else if (busy < 0.89) chase = std::min(cap, chase + 2);
                if (chase != was) ++chaseMoves;
                chaseSince = next;
                chaseBusy = 0;
            }
        }
        start = next;
    }
    double sum = 0;
    int uneven = 0;
    for (size_t i = 0; i < gaps.size(); ++i) {
        sum += gaps[i];
        if (i && std::fabs(gaps[i] - gaps[i - 1]) > 0.5) ++uneven;
    }
    out.fps = 1000.0 * static_cast<double>(gaps.size()) / sum;
    out.unevenPct = 100.0 * uneven / static_cast<double>(gaps.size());
    out.movesPerMinute = (kind == Kind::Steps ? load.Drops() + load.Raises() : static_cast<unsigned>(chaseMoves)) / (seconds / 60);
    return out;
}

// Areas of 1 to 4 minutes, each light or heavy (5.2 to 9.6 ms of GPU time).
std::function<double(double)> Areas(unsigned seed) {
    std::mt19937 rng(seed);
    std::vector<std::pair<double, double>> areas;
    for (double t = 0; t < 1900;) {
        t += 60 + 180 * (rng() / 4294967296.0);
        areas.push_back({t, 5.2 + 4.4 * (rng() / 4294967296.0)});
    }
    return [areas](double t) {
        for (const auto& a : areas) if (t < a.first) return a.second;
        return areas.back().second;
    };
}

} // namespace

TEST(LoadCapStepsLieBetweenTheLowestCapAndTheCap) {
    LoadCap load(static_cast<int64_t>(kTps));
    load.Configure(138, 90);
    CHECK_EQ(load.Steps(), 4);
    CHECK_EQ(load.StepFps(0), 90.0);
    CHECK_EQ(load.StepFps(3), 138.0);
    CHECK(load.StepFps(1) > 102 && load.StepFps(1) < 105);
    CHECK(load.StepFps(2) > 118 && load.StepFps(2) < 121);
    CHECK_EQ(load.TargetFps(), 138.0);   // Starts at the user's cap.
    load.Configure(100, 90);
    CHECK_EQ(load.Steps(), 2);
    load.Configure(240, 30);             // Far apart: still no more than four steps.
    CHECK_EQ(load.Steps(), 4);
}

TEST(LoadCapIsOffWithoutALowerCap) {
    LoadCap load(static_cast<int64_t>(kTps));
    for (const double low : {0.0, 60.0, 58.0, 90.0}) {
        load.Configure(60, low);
        CHECK(!load.Active());
        CHECK_EQ(load.TargetFps(), 60.0);
    }
}

TEST(LoadCapStaysPutWhileTheGameKeepsUp) {
    const auto r = Play(Kind::Steps, 138, 90, 300, 1, [](double) { return 4.5; });
    CHECK_EQ(r.lowest, 138.0);
    CHECK_EQ(r.movesPerMinute, 0.0);
}

TEST(LoadCapDropsWithinASecondOrTwoAndComesBackSlowly) {
    // Light for 30 s, heavy for 30 s, light again.
    const auto r = Play(Kind::Steps, 138, 90, 120, 2, [](double t) { return t < 30 || t >= 60 ? 4.0 : 9.0; });
    CHECK_EQ(r.caps[29], 138.0);
    CHECK(r.caps[33] <= 104);            // Heavy: the cap came down.
    CHECK_EQ(r.caps[70], r.caps[59]);    // Light again: not at once (15 s of room first).
    CHECK_EQ(r.caps[100], 138.0);        // Back at the user's cap.
    for (size_t i = 61; i < r.caps.size(); ++i) CHECK(r.caps[i] - r.caps[i - 1] < 7);   // Gliding, never a jump up.
}

TEST(LoadCapNeverGoesBelowTheLowestCap) {
    const auto r = Play(Kind::Steps, 138, 90, 120, 3, [](double) { return 11.5; });   // 87 fps at best.
    CHECK_EQ(r.lowest, 90.0);
    CHECK(r.movesPerMinute <= 1.5);      // Once it is there, it stays there.
}

TEST(LoadCapWaitsLongerAfterARaiseThatFails) {
    // Measured frames say there is room, and every raise fails (the scene gets heavy as soon as the cap is up).
    LoadCap load(static_cast<int64_t>(kTps));
    load.Configure(104, 90);
    int64_t now = 1'000'000;
    std::vector<double> dropTimes;
    uint32_t drops = 0;
    for (int i = 0; now < 500 * kTps; ++i) {
        const double interval = kTps / load.TargetFps();
        const bool heavy = load.TargetFps() > 95;
        now += static_cast<int64_t>(heavy ? interval * 1.1 : interval);
        LoadCapFrame f;
        f.now = now;
        f.intervalTicks = interval;
        f.cpuTicks = interval * 0.4;
        f.gpuPending = heavy;
        if (i % LoadCap::kSampleEvery == 0) f.workTicks = heavy ? interval : interval * 0.5;
        load.OnFrame(f);
        if (load.Drops() != drops) { drops = load.Drops(); dropTimes.push_back(static_cast<double>(now) / kTps); }
    }
    CHECK(dropTimes.size() >= 5);
    CHECK(dropTimes[2] - dropTimes[1] > 1.6 * (dropTimes[1] - dropTimes[0]));
    CHECK_EQ(load.HoldSeconds(), LoadCap::kMaxHoldSeconds);
    CHECK_EQ(load.TrySeconds(), LoadCap::kTrySeconds);     // These weren't tries: they waited their full time.
}

TEST(LoadCapIgnoresLoneSlowFrames) {
    LoadCap load(static_cast<int64_t>(kTps));
    load.Configure(138, 90);
    int64_t now = 1'000'000;
    for (int i = 0; i < 20000; ++i) {
        const double interval = kTps / load.TargetFps();
        now += static_cast<int64_t>(interval);
        LoadCapFrame f;
        f.now = now;
        f.intervalTicks = interval;
        f.cpuTicks = i % 10 == 0 ? interval * 1.5 : interval * 0.4;
        f.workTicks = i % LoadCap::kSampleEvery == 0 ? interval * 0.8 : -1;
        load.OnFrame(f);
    }
    CHECK_EQ(load.Drops(), 0u);
    CHECK_EQ(load.TargetFps(), 138.0);
}

// Seconds from the end of a 3 s loading screen to the first step down (-1: none), when every
// frame is late for `lateSeconds` after it.
double DropAfterLoading(double lateSeconds) {
    LoadCap load(static_cast<int64_t>(kTps));
    load.Configure(138, 90);
    int64_t now = 1'000'000;
    for (int i = 0; i < 1000; ++i) {
        now += static_cast<int64_t>(kTps / 138);
        load.OnFrame({now, kTps / 138, kTps / 400, false, kTps / 200});
    }
    const int64_t loaded = now += static_cast<int64_t>(3 * kTps);
    while (now < loaded + 30 * kTps) {
        const bool late = now < loaded + lateSeconds * kTps;
        load.OnFrame({now, kTps / load.TargetFps(), kTps / 400, late, kTps / 200});
        if (load.Drops()) return static_cast<double>(now - loaded) / kTps;
        now += static_cast<int64_t>(kTps / (late ? 100 : 138));
    }
    return -1;
}

TEST(LoadCapWaitsAfterALoadingScreen) {
    CHECK_EQ(DropAfterLoading(5), -1.0);     // Stutter right after a load: any scene has it.
    const double heavy = DropAfterLoading(30);
    CHECK(heavy >= LoadCap::kSettleSeconds && heavy < LoadCap::kSettleSeconds + 0.5);   // Still late then: a heavy scene.
}

TEST(LoadCapStillDropsWithShortHitches) {
    // A heavy scene that also hangs for 0.3 s every 7 seconds.
    LoadCap load(static_cast<int64_t>(kTps));
    load.Configure(138, 90);
    int64_t now = 1'000'000;
    for (int i = 0; i < 3000; ++i) {
        now += static_cast<int64_t>(i % 700 == 0 ? 0.3 * kTps : kTps / 100);
        load.OnFrame({now, kTps / load.TargetFps(), kTps / 400, load.TargetFps() > 95, -1});
    }
    CHECK_EQ(load.TargetFps(), 90.0);
}

TEST(LoadCapClimbsBackWhenTheGpuLoweredItsClock) {
    // Heavy from 30 to 90 s, then 5.6 ms (6.4 at the lower clock): 120 fps fits once the GPU speeds up again.
    const auto r = Play(Kind::Steps, 138, 90, 300, 1, [](double t) { return t >= 30 && t < 90 ? 9.6 : 5.6; }, 1, 1.15);
    CHECK_EQ(r.caps[80], 90.0);
    CHECK(r.caps[250] > 118);
}

TEST(LoadCapSeldomTriesAStepThatDoesNotFit) {
    // Half an hour just too heavy for the next step: the tries get rarer.
    const auto r = Play(Kind::Steps, 138, 90, 1800, 1, [](double) { return 8.2; });
    CHECK(r.movesPerMinute < 0.5);
    CHECK(r.unevenPct < 0.1);
    CHECK(r.fps < 92);

    LoadCap load(static_cast<int64_t>(kTps));
    load.Configure(104, 90);
    int64_t now = 1'000'000;
    for (int i = 0; now < 3600 * kTps; ++i) {
        const double interval = kTps / load.TargetFps();
        const bool heavy = load.TargetFps() > 95;
        now += static_cast<int64_t>(heavy ? interval * 1.1 : interval);
        load.OnFrame({now, interval, interval * 0.4, heavy, i % LoadCap::kSampleEvery == 0 ? interval * (heavy ? 1.0 : 0.88) : -1});
    }
    CHECK_EQ(load.TrySeconds(), LoadCap::kMaxTrySeconds);
    CHECK(load.Raises() >= 5 && load.Raises() <= 12);
    CHECK_EQ(load.HoldSeconds(), LoadCap::kHoldSeconds);   // A failed try doesn't slow normal raises.
}

TEST(LoadCapDropsNoFurtherThanNeededAtLowFrameRates) {
    // 18 ms of GPU time: 47.6 fps, the first step below 60, fits.
    const auto r = Play(Kind::Steps, 60, 30, 60, 7, [](double t) { return t < 10 ? 5.0 : 18.0; }, 0.3);
    CHECK(r.lowest > 47 && r.lowest < 48);
}

TEST(LoadCapStaysPutInACutsceneLockedToThirty) {
    LoadCap load(static_cast<int64_t>(kTps));
    load.Configure(138, 90);
    int64_t now = 1'000'000;
    for (int i = 0; i < 600; ++i) {
        now += static_cast<int64_t>(kTps / 30);
        load.OnFrame({now, kTps / load.TargetFps(), kTps / 30, false, kTps / 30});
    }
    CHECK_EQ(load.TargetFps(), 138.0);
}

TEST(LoadCapStartsOverWhenTheUserMovesTheCap) {
    LoadCap load(static_cast<int64_t>(kTps));
    load.Configure(138, 90);
    int64_t now = 1'000'000;
    for (int i = 0; i < 200; ++i) {
        now += static_cast<int64_t>(kTps / 85);
        load.OnFrame({now, kTps / load.TargetFps(), kTps / 85, true, -1});
    }
    CHECK_EQ(load.TargetFps(), 90.0);
    load.Configure(120, 90);
    CHECK_EQ(load.TargetFps(), 120.0);
}

TEST(LoadCapIsNearlyAsFlatAsAFixedLowCapAndFaster) {
    // The case for the feature: ten half-hour sessions with light and heavy areas.
    Result low, chase, steps;
    for (unsigned seed = 1; seed <= 10; ++seed) {
        const auto scenes = Areas(seed);
        auto add = [&](Result& sum, const Result& r) { sum.fps += r.fps / 10; sum.unevenPct += r.unevenPct / 10; sum.movesPerMinute += r.movesPerMinute / 10; };
        add(low, Play(Kind::Fixed, 90, 0, 1800, seed, scenes));
        add(chase, Play(Kind::Chase, 138, 90, 1800, seed, scenes));
        add(steps, Play(Kind::Steps, 138, 90, 1800, seed, scenes));
    }
    std::printf("load cap: fixed 90 %.1f fps %.2f%% uneven | chasing %.1f fps %.2f%% uneven %.2f moves/min | steps %.1f fps %.2f%% uneven %.2f moves/min\n",
                low.fps, low.unevenPct, chase.fps, chase.unevenPct, chase.movesPerMinute, steps.fps, steps.unevenPct, steps.movesPerMinute);
    CHECK(steps.fps > low.fps + 5);
    CHECK(steps.unevenPct < 1.0);
    CHECK(steps.unevenPct < chase.unevenPct / 5);
    CHECK(steps.movesPerMinute < 1.0);
}

TEST(LoadCapSettlesLowWhenScenesFlipQuickly) {
    const auto r = Play(Kind::Steps, 138, 90, 600, 5, [](double t) { return static_cast<int>(t / 6) % 2 ? 4.0 : 9.0; });
    CHECK(r.movesPerMinute < 1.0);       // It doesn't follow every flip.
    CHECK(r.unevenPct < 2.0);
}

TEST(LoadCapSaysWhyAGameKeepsItsCap) {
    LoadCapSituation s;
    s.capFps = 138;
    s.lowFps = 90;
    CHECK(LoadCapBlocked(s) == LoadCapBlock::None);
    CHECK(std::wstring(LoadCapBlockText(LoadCapBlock::None)).empty());
    auto with = [&](auto change) { auto copy = s; change(copy); return LoadCapBlocked(copy); };
    CHECK(with([](auto& x) { x.antiCheat = true; }) == LoadCapBlock::AntiCheat);
    CHECK(with([](auto& x) { x.gameReflex = true; }) == LoadCapBlock::GameReflex);
    CHECK(with([](auto& x) { x.frameGeneration = true; }) == LoadCapBlock::FrameGeneration);
    CHECK(with([](auto& x) { x.motionClarity = true; }) == LoadCapBlock::MotionClarity);
    CHECK(with([](auto& x) { x.driverPacing = true; }) == LoadCapBlock::DriverPacing);
    CHECK(with([](auto& x) { x.capFps = 90; }) == LoadCapBlock::NoRoom);
    CHECK(!std::wstring(LoadCapBlockText(LoadCapBlock::NoRoom)).empty());
    // 1.95: an older DLL in a running game knows Direct3D 11 and 12 only; a restart brings the new one.
    CHECK(std::wstring(LoadCapNoSignalText(kLoadCapDll)).find(L"Restart the game") == 0);
    CHECK(std::wstring(LoadCapNoSignalText(kLoadCapAllApisDll)).find(L"The cap isn't lowered here") == 0);
    CHECK(LoadCapText(104, 138) == L"104 of 138 fps");
    CHECK(LoadCapText(138, 138) == L"138 fps");
}

TEST(LoadCapSettingRoundTripsAndIsOffInOlderFiles) {
    GameRule rule;
    CHECK(!rule.loadCap);
    CHECK_EQ(rule.loadCapLow, kLoadCapDefaultLowFps);
    rule.loadCap = true;
    rule.loadCapLow = 75;
    GameRules rules, loaded;
    rules.Set(L"Game.exe", rule);
    std::wstringstream text;
    rules.Write(text);
    loaded.Read(text);
    CHECK(loaded.Get(L"game.exe").loadCap);
    CHECK_EQ(loaded.Get(L"game.exe").loadCapLow, 75);
    std::wstring exe;
    GameRule fromProfile;
    CHECK(ReadAppProfile(WriteAppProfile(L"Game.exe", rule), exe, fromProfile));
    CHECK(fromProfile.loadCap);
    CHECK_EQ(fromProfile.loadCapLow, 75);
    std::wstringstream old(L"a.exe|1|90|0|2|0|-1|0|0|0|0|1|1|0|100|0|0|1|0|0|0|1\n");   // 1.81 to 1.89.
    loaded.Read(old);
    CHECK(!loaded.Get(L"a.exe").loadCap);
    CHECK_EQ(loaded.Get(L"a.exe").loadCapLow, kLoadCapDefaultLowFps);
}
