// Motion clarity paced by the display (1.60): the logic's own tests and the
// display-timing simulation (refresh_sim.h). These gate every build: motion
// clarity may only be offered while they pass.
#include "check.h"

#include "core/motion.h"
#include "core/motion_capture_check.h"
#include "core/refresh_pacing.h"
#include "refresh_sim.h"

#include <algorithm>
#include <cmath>
#include <complex>
#include <string>
#include <vector>

using namespace spikebuster::core;
using namespace refsim;

namespace {

constexpr double kPi = 3.14159265358979323846;

bool Near(double a, double b, double eps) { return std::fabs(a - b) <= eps; }

// Largest share of its mean that a light series swings by at any frequency
// below `maxHz` (the amplitude of that frequency's sine over the mean).
double LowFrequencySwing(const std::vector<double>& light, double sampleHz, double maxHz) {
    const size_t n = light.size();
    double mean = 0;
    for (double v : light) mean += v;
    mean /= static_cast<double>(n);
    double worst = 0;
    for (size_t k = 1; k < n / 2; ++k) {
        if (static_cast<double>(k) * sampleHz / static_cast<double>(n) >= maxHz) break;
        std::complex<double> sum = 0;
        for (size_t i = 0; i < n; ++i) sum += light[i] * std::polar(1.0, -2.0 * kPi * static_cast<double>(k * i % n) / static_cast<double>(n));
        worst = std::max(worst, 2.0 * std::abs(sum) / static_cast<double>(n) / mean);
    }
    return worst;
}

struct Mode { const char* name; int shaderScan; };
const Mode kModes[]{
    {"black frames", 0},
    {"CRT beam, whole screen at once", kShaderScanKeepColors},
    {"CRT beam, top to bottom", kShaderScanKeepColors + kShaderScanRolling},
    {"CRT beam, top to bottom, sharper", kShaderScanKeepColors + kShaderScanRolling + kShaderScanSharp},
};

// A 60 fps game on every display the task names. Where 60 fps is no whole
// number of refreshes (144 and 165 Hz) Flatline runs the display at 120 Hz for
// it, so that row is the 120 Hz one; 144 and 165 Hz run their own whole rates.
struct Display { double hz; double ratio; };
const Display kDisplays[]{{120.0, 2.0}, {144.0, 2.0}, {165.0, 3.0}, {240.0, 4.0}};

struct Game { const char* name; GameModel model; };
std::vector<Game> Games(double contentFps) {
    std::vector<Game> games;
    GameModel g;
    g.ownLimiterFps = contentFps;
    games.push_back({"its own limiter at the scan's rate", g});
    g.limiterFromStart = true;
    games.push_back({"its own limiter, timed from frame starts", g});
    g = GameModel{};
    games.push_back({"no limiter, 250 fps", g});
    g.workMs = 0.7 * 1000.0 / contentFps;
    g.spikeChance = 0.05;
    g.spikeMs = 0.6 * 1000.0 / contentFps;
    games.push_back({"5% of frames late", g});
    g = GameModel{};
    g.ownLimiterFps = contentFps;
    g.hitchEverySec = 1.0;
    g.hitchMs = 120.0;
    games.push_back({"a 120 ms hitch every second", g});
    g = GameModel{};
    g.workMs = 1.8 * 1000.0 / contentFps;
    g.workJitterMs = 3.0;
    games.push_back({"too slow for the scan", g});
    g = GameModel{};
    g.ownLimiterFps = contentFps * 0.998;
    games.push_back({"its own limiter a little slower than the scan", g});
    g.ownLimiterFps = contentFps * 1.002;
    games.push_back({"its own limiter a little faster than the scan", g});
    return games;
}

std::string Label(const Display& d, const char* mode, const char* game) {
    return std::to_string(static_cast<int>(d.hz)) + " Hz, " + mode + ", " + game;
}

void Expect(bool ok, const std::string& what, const char* file, int line) {
    if (!ok) ::sbtest::Fail(file, line, what);
}
#define EXPECT(expr, label) Expect((expr), std::string(#expr) + " [" + (label) + "]", __FILE__, __LINE__)

double DefaultGain(int shaderScan, double ratio) { return shaderScan == 0 ? 1.0 / ratio : ratio < 3.0 ? 0.5 : 0.7; }

} // namespace

// ---------------------------------------------------------------------------
// The pieces
// ---------------------------------------------------------------------------

TEST(ScanCadenceMatchesTheOldSchedule) {
    for (double ratio : {2.0, 3.0, 4.0, 2.4, 2.75, 2.3976}) {
        SubframeSchedule old;
        old.Reset(ratio);
        ScanCadence cadence;
        cadence.Reset(ratio);
        for (int frame = 0; frame < 500; ++frame) {
            double start = 0;
            const int count = old.NextFrame(start);
            for (int i = 0; i < count; ++i) {
                const auto step = cadence.Next();
                CHECK_EQ(step.newCycle, i == 0);
                CHECK(Near(step.windowStart, start + i, 1e-6));
            }
            CHECK_EQ(cadence.cycle, static_cast<int64_t>(frame));
        }
    }
}

TEST(FrameQueueShowsFramesInOrderAndRepeatsWhenNoneCame) {
    FrameQueue q;
    q.Reset();
    CHECK(!q.Latch(100));              // Nothing yet: nothing to show.
    CHECK(!q.HasFrame());
    CHECK_EQ(q.repeated, uint64_t{0});
    const int a = q.AcquireWriteSlot();
    q.Publish(a, 1, 10.0);
    CHECK(!q.Latch(0));                // The GPU hasn't finished the copy: not shown yet.
    CHECK(q.Latch(1));
    CHECK_EQ(q.Shown()[0], a);
    CHECK_EQ(q.Shown()[2], a);         // The first frame stands in for the two before it.
    const int b = q.AcquireWriteSlot();
    CHECK(b != a);
    q.Publish(b, 2, 20.0);
    const int c = q.AcquireWriteSlot();
    q.Publish(c, 3, 30.0);
    CHECK(q.Latch(3));                 // Oldest first, although a newer one waits.
    CHECK_EQ(q.Shown()[0], b);
    CHECK_EQ(q.Shown()[1], a);
    CHECK(q.Latch(3));
    CHECK_EQ(q.Shown()[0], c);
    CHECK(!q.Latch(3));                // None came: the same picture again.
    CHECK_EQ(q.Shown()[0], c);
    CHECK_EQ(q.Shown()[1], c);
    CHECK_EQ(q.Shown()[2], b);
    CHECK_EQ(q.repeated, uint64_t{1});
    CHECK_EQ(q.dropped, uint64_t{0});
}

TEST(FrameQueueNeverHandsOutAnImageTheShaderReads) {
    FrameQueue q;
    q.Reset();
    Rng rng(7);
    uint64_t fence = 0;
    for (int i = 0; i < 20000; ++i) {
        if (rng.Chance(0.6)) {
            const int slot = q.AcquireWriteSlot();
            CHECK(slot >= 0 && slot < FrameQueue::kSlots);
            for (int s = 0; s < 3; ++s) CHECK(slot != q.Shown()[s]);
            if (rng.Chance(0.95)) q.Publish(slot, ++fence, i);   // Now and then a copy fails and nothing is published.
        } else {
            q.Latch(rng.Chance(0.9) ? fence : fence > 0 ? fence - 1 : 0);
        }
        CHECK(q.Waiting() <= FrameQueue::kMaxWaiting);
    }
    CHECK(q.dropped > 0);   // The game ran ahead at times: frames were dropped, not images corrupted.
}

TEST(RefreshHealthHoldsAfterThreeMissesAndResumesWhenClean) {
    RefreshHealth h;
    h.Reset(1000.0);   // Milliseconds.
    double now = 0;
    auto run = [&](double ms, int missedAtEnd = 0) {
        for (double end = now + ms; now < end; now += 7.0) h.Update(now, 0);
        if (missedAtEnd) h.Update(now, missedAtEnd);
    };
    CHECK_EQ(h.depth, RefreshHealth::kStartDepth);
    run(1000, 1);
    CHECK(!h.hold);
    CHECK_EQ(h.depth, 3);              // A missed refresh: one more picture queued ahead.
    run(3000, 4);                      // Two misses, but 3 s apart: no hold. A long stall counts once.
    CHECK(!h.hold);
    run(500, 1);
    run(500, 1);                       // Three within 2 s.
    CHECK(h.hold);
    CHECK_EQ(h.holds, uint64_t{1});
    run(4000);
    CHECK(h.hold);                     // 5 s without a miss are needed.
    run(1200);
    CHECK(!h.hold);
    run(300, 1); run(300, 1); run(300, 1);
    CHECK(h.hold);                     // Again within 30 s of resuming: 15 s this time.
    run(6000);
    CHECK(h.hold);
    run(10000);
    CHECK(!h.hold);
    CHECK_EQ(h.depth, RefreshHealth::kMaxDepth);
}

TEST(RefreshClockMeasuresThePeriod) {
    const double real = kSecond / 143.856;
    RefreshClock clock;
    clock.Reset(kSecond / 144.0);
    CHECK(Near(clock.period, kSecond / 144.0, 1e-9));   // The mode's own rate until measured.
    Rng rng(3);
    double worstSoon = 0, worstLater = 0;
    for (uint64_t n = 1000; n < 1000 + 40000; n += 1 + (rng.Chance(0.1) ? 3 : 0)) {
        clock.Observe(n, static_cast<double>(n) * real + rng.Uniform() * 0.05 * kMs);
        const double off = std::fabs(clock.period - real) / real;
        if (n > 1200) worstSoon = std::max(worstSoon, off);
        if (n > 3000) worstLater = std::max(worstLater, off);
    }
    // Timestamps off by up to 0.05 ms: within 50 parts per million after 200
    // refreshes (the mode's own rate was 1000 off), within 10 after 2000.
    CHECK(worstSoon < 50e-6);
    CHECK(worstLater < 10e-6);
    clock.Observe(5, 123.0);    // The counter jumped (a mode change): start over from the mode's rate.
    CHECK(Near(clock.period, kSecond / 144.0, 1e-9));
}

// ---------------------------------------------------------------------------
// The simulation: what the screen shows
// ---------------------------------------------------------------------------

// Every refresh shows a new picture, whatever the game does, and the light of
// every scanline repeats exactly from one game-frame cycle to the next: nothing
// below the strobe's own rate, the same light on every scanline.
TEST(SimEveryRefreshIsNewAndTheLightIsSteadyWhateverTheGameDoes) {
    const int rows = 12;
    for (const Display& d : kDisplays) {
        const double contentFps = d.hz / d.ratio;
        const auto period = static_cast<size_t>(d.ratio);
        for (const Mode& mode : kModes) {
            uint64_t seed = 1;
            for (const Game& game : Games(contentFps)) {
                Scenario sc;
                sc.refreshHz = d.hz;
                sc.ratio = d.ratio;
                sc.shaderScan = mode.shaderScan;
                sc.gain = DefaultGain(mode.shaderScan, d.ratio);
                sc.game = game.model;
                sc.presenter.wakeSpikeChance = 0.01;   // The thread is late by 3 ms now and then.
                sc.presenter.wakeSpikeMs = 3.0;
                sc.seconds = 14.0;
                sc.seed = ++seed;
                const Result r = Run(sc);
                const std::string label = Label(d, mode.name, game.name);
                EXPECT(r.missed == 0, label);
                EXPECT(r.holds == 0, label);
                EXPECT(r.slotClashes == 0, label);
                // From 2 s on (frames flow): each scanline's light repeats every cycle, exactly.
                const auto from = static_cast<size_t>(2.0 * d.hz);
                const size_t count = (r.refreshes.size() - from - period) / (period * 60) * (period * 60);   // Whole cycles.
                double worstRepeat = 0, lowRow = 1e9, highRow = 0;
                std::vector<double> screen(count, 0.0);
                for (int row = 0; row < rows; ++row) {
                    const double tube = (row + 0.5) / rows;
                    double sum = 0;
                    for (size_t i = from; i < from + count; ++i) {
                        const double light = Light(sc, r.refreshes[i], tube);
                        worstRepeat = std::max(worstRepeat, std::fabs(light - Light(sc, r.refreshes[i + period], tube)));
                        sum += light;
                        screen[i - from] += light / rows;
                    }
                    const double mean = sum / static_cast<double>(screen.size());
                    lowRow = std::min(lowRow, mean);
                    highRow = std::max(highRow, mean);
                }
                EXPECT(worstRepeat < 1e-9, label);
                // Every scanline gives the Brightness setting's light, top to bottom.
                EXPECT(Near(lowRow, sc.gain, 1e-9) && Near(highRow, sc.gain, 1e-9), label);
                // And the whole screen's light has nothing below the strobe's own rate.
                EXPECT(LowFrequencySwing(screen, d.hz, 0.95 * contentFps) < 1e-9, label);
            }
        }
    }
}

// The same holds when the display takes a whole refresh to show a picture
// (composed by Windows rather than flipped directly) and at each queue depth.
TEST(SimSteadyThroughWindowsComposition) {
    for (const Display& d : kDisplays) {
        Scenario sc;
        sc.refreshHz = d.hz;
        sc.ratio = d.ratio;
        sc.shaderScan = kShaderScanKeepColors + kShaderScanRolling;
        sc.game.ownLimiterFps = d.hz / d.ratio;
        sc.presenter.composeLeadMs = 1000.0 / d.hz;
        sc.presenter.wakeSpikeChance = 0.01;
        sc.presenter.wakeSpikeMs = 3.0;
        sc.seconds = 30.0;
        const Result r = Run(sc);
        const std::string label = Label(d, "composed", "own limiter");
        EXPECT(r.missed == 0, label);
        EXPECT(r.holds == 0, label);
        EXPECT(Fps(r, 3, 30) > d.hz / d.ratio * 0.998, label);
    }
}

// ---------------------------------------------------------------------------
// The simulation: what the game gets
// ---------------------------------------------------------------------------

// A game that holds the scan's rate keeps its frame rate and its even frame
// times: no frame repeated, none dropped. (Up to 1.55 a 60 fps game dropped to
// 48 because Present held it for the added refreshes.)
TEST(SimNoFrameRateLostForAGameThatKeepsUp) {
    for (const Display& d : kDisplays) {
        const double contentFps = d.hz / d.ratio;
        for (int type = 0; type < 3; ++type) {
            Scenario sc;
            sc.refreshHz = d.hz;
            sc.ratio = d.ratio;
            sc.shaderScan = kShaderScanKeepColors + kShaderScanRolling;
            if (type < 2) { sc.game.ownLimiterFps = contentFps; sc.game.limiterFromStart = type == 1; }
            sc.seconds = 60.0;
            sc.seed = 11 + type;
            const Result with = Run(sc);
            Scenario alone = sc;
            alone.motion = false;
            const Result without = Run(alone);
            const std::string label = Label(d, type == 0 ? "limiter" : type == 1 ? "limiter from starts" : "no limiter", "keeps up");
            const double fps = Fps(with, 3, 60), own = std::min(Fps(without, 3, 60), contentFps);
            EXPECT(fps > own * 0.999, label);
            EXPECT(with.repeatedCycles <= 2, label);
            EXPECT(with.droppedFrames <= 1, label);
            // Frame times stay even: none longer than a frame and a half after the start.
            double longest = 0;
            for (size_t i = 1; i < with.arrivals.size(); ++i)
                if (with.arrivals[i] > 3 * kSecond) longest = std::max(longest, with.arrivals[i] - with.arrivals[i - 1]);
            EXPECT(longest < 1.5 * kSecond / contentFps, label);
        }
    }
}

// A game slower than the scan is never held: it keeps the frame rate it has
// alone, and the picture it couldn't replace in time is simply shown again.
TEST(SimASlowGameIsNeverHeld) {
    for (const Display& d : kDisplays) {
        const double contentFps = d.hz / d.ratio;
        Scenario sc;
        sc.refreshHz = d.hz;
        sc.ratio = d.ratio;
        sc.game.workMs = 1.8 * 1000.0 / contentFps;
        sc.game.workJitterMs = 3.0;
        sc.seconds = 30.0;
        const Result with = Run(sc);
        Scenario alone = sc;
        alone.motion = false;
        const std::string label = Label(d, "black frames", "too slow for the scan");
        EXPECT(Fps(with, 3, 30) > Fps(Run(alone), 3, 30) * 0.995, label);
        EXPECT(with.selfPacedAtEnd, label);
        EXPECT(with.missed == 0, label);
        EXPECT(with.droppedFrames == 0, label);
    }
}

// A game whose own limiter is a touch slower than the scan (59.88 against 60)
// can't be made to keep up. It loses nothing to Flatline: one repeated picture
// each time it has fallen a whole frame behind, as it would on any display.
TEST(SimAGameWithItsOwnSlowerLimiterOnlyRepeatsOncePerBeat) {
    for (const Display& d : kDisplays) {
        const double contentFps = d.hz / d.ratio;
        for (int type = 0; type < 2; ++type) {
            Scenario sc;
            sc.refreshHz = d.hz;
            sc.ratio = d.ratio;
            sc.game.ownLimiterFps = contentFps * 0.998;
            sc.game.limiterFromStart = type == 1;
            sc.seconds = 60.0;
            const Result with = Run(sc);
            const std::string label = Label(d, "black frames", type ? "slower limiter from starts" : "slower limiter");
            const double beats = 57.0 * contentFps * 0.002;   // Whole frames it falls behind in 57 s.
            EXPECT(Fps(with, 3, 60) > contentFps * 0.998 * 0.9995, label);
            EXPECT(static_cast<double>(with.repeatedCycles) <= beats + 3.0, label);
            EXPECT(with.droppedFrames == 0, label);
            EXPECT(with.missed == 0, label);
        }
    }
}

// A game that could run faster is paced to the scan: one frame per cycle, each
// finished just before the cycle that shows it (little added lag), none dropped.
TEST(SimAFasterGameIsPacedToTheScanWithLittleLag) {
    for (const Display& d : kDisplays) {
        const double contentFps = d.hz / d.ratio;
        for (int type = 0; type < 3; ++type) {
            Scenario sc;
            sc.refreshHz = d.hz;
            sc.ratio = d.ratio;
            if (type > 0) sc.game.ownLimiterFps = contentFps * 1.002;
            sc.game.limiterFromStart = type == 2;
            sc.seconds = 40.0;
            const Result r = Run(sc);
            const std::string label = Label(d, "black frames", type == 0 ? "no limiter" : type == 1 ? "faster limiter" : "faster limiter from starts");
            EXPECT(std::fabs(Fps(r, 5, 40) - contentFps) < contentFps * 0.0005, label);
            EXPECT(r.droppedFrames <= 1, label);
            EXPECT(r.repeatedCycles <= 2, label);
            if (type == 0) EXPECT(!r.selfPacedAtEnd, label);
            // Lag from the frame being handed over to its cycle being planned, after the start:
            // 2.5 ms on average, and 19 in 20 frames within 5 ms.
            std::vector<double> lag(r.lagMs.begin() + static_cast<std::ptrdiff_t>(r.lagMs.size() / 4), r.lagMs.end());
            std::sort(lag.begin(), lag.end());
            double sum = 0;
            for (double v : lag) sum += v;
            EXPECT(sum / static_cast<double>(lag.size()) < 2.5, label);
            EXPECT(lag[lag.size() * 95 / 100] < 5.0, label);
        }
    }
}

// Late frames cost what they cost on any fixed-rate display and no more: one
// repeated picture per late frame, never a missed refresh.
TEST(SimALateFrameCostsOneRepeatedPictureAtMost) {
    for (const Display& d : kDisplays) {
        const double contentFps = d.hz / d.ratio;
        Scenario sc;
        sc.refreshHz = d.hz;
        sc.ratio = d.ratio;
        sc.game.workMs = 0.7 * 1000.0 / contentFps;
        sc.game.spikeChance = 0.05;
        sc.game.spikeMs = 0.6 * 1000.0 / contentFps;
        sc.seconds = 60.0;
        const Result r = Run(sc);
        const std::string label = Label(d, "black frames", "5% of frames late");
        // Late frames, counted from the game's own frame times.
        int late = 0;
        for (size_t i = 1; i < r.arrivals.size(); ++i)
            if (r.arrivals[i] - r.arrivals[i - 1] - r.waitsMs[i - 1] * kMs > kSecond / contentFps) ++late;
        EXPECT(late > 100, label);
        EXPECT(static_cast<int>(r.repeatedCycles) <= late + 3, label);
        EXPECT(r.missed == 0, label);
        EXPECT(r.droppedFrames <= 5, label);
    }
}

// ---------------------------------------------------------------------------
// The simulation: when the presenter itself can't keep time
// ---------------------------------------------------------------------------

// One long stall of the presenter (the PC was busy for 30 ms): a single
// glitch, a deeper queue from then on, and no hold.
TEST(SimOneStallIsOneGlitch) {
    for (const Display& d : kDisplays) {
        Scenario sc;
        sc.refreshHz = d.hz;
        sc.ratio = d.ratio;
        sc.game.ownLimiterFps = d.hz / d.ratio;
        sc.presenter.stallEverySec = 5.0;
        sc.presenter.stallMs = 30.0;
        sc.presenter.stallUntilSec = 6.0;
        sc.seconds = 20.0;
        const Result r = Run(sc);
        const std::string label = Label(d, "black frames", "one 30 ms stall");
        EXPECT(r.missed >= 1 && r.missed <= static_cast<uint64_t>(30.0 * d.hz / 1000.0) + 1, label);
        EXPECT(r.holds == 0, label);
        EXPECT(r.depthAtEnd == 3, label);
        // No refresh is missed in the 14 s after it.
        uint64_t after = 0;
        for (const Shown& s : r.refreshes) if (s.time > 6 * kSecond && !s.fresh) ++after;
        EXPECT(after == 0, label);
    }
}

// Stalls that keep coming (the PC can't keep time): after the third within 2 s
// the strobing stops and every refresh shows the picture steadily at the same
// average brightness, so further stalls can't flash. It comes back by itself
// once refreshes have been on time for 5 s.
TEST(SimRepeatedStallsStopTheStrobeUntilItIsSafe) {
    for (const Display& d : kDisplays) {
        for (const Mode& mode : kModes) {
            Scenario sc;
            sc.refreshHz = d.hz;
            sc.ratio = d.ratio;
            sc.shaderScan = mode.shaderScan;
            sc.gain = DefaultGain(mode.shaderScan, d.ratio);
            sc.game.ownLimiterFps = d.hz / d.ratio;
            sc.presenter.stallEverySec = 0.5;
            sc.presenter.stallMs = 25.0;
            sc.presenter.stallUntilSec = 10.0;
            sc.seconds = 20.0;
            const Result r = Run(sc);
            const std::string label = Label(d, mode.name, "a 25 ms stall twice a second for 10 s");
            EXPECT(r.holds == 1, label);
            EXPECT(!r.holdAtEnd, label);
            // Strobing refreshes that were missed: only the three that led to the hold.
            int flashes = 0;
            double holdFrom = 0, holdTo = 0;
            for (size_t i = 1; i < r.refreshes.size(); ++i) {
                const Shown& s = r.refreshes[i];
                if (s.hold && holdFrom == 0) holdFrom = s.time;
                if (s.hold) holdTo = s.time;
                if (!s.fresh && s.show && !s.hold && r.refreshes[i - 1].fresh) ++flashes;
                // While held, every scanline gives the same steady light.
                if (s.hold) EXPECT(Near(Light(sc, s, 0.1), sc.gain, 1e-12) && Near(Light(sc, s, 0.9), sc.gain, 1e-12), label);
            }
            EXPECT(flashes <= 3, label);
            EXPECT(holdFrom > 0 && holdFrom < 2.5 * kSecond, label);
            EXPECT(holdTo > 14.5 * kSecond && holdTo < 16.0 * kSecond, label);   // 5 s after the last stall.
        }
    }
}

// ---------------------------------------------------------------------------
// The presenter up to 1.55, in the same simulation
// ---------------------------------------------------------------------------

// The simulation sees the faults that were reported: with the refreshes
// presented from the game's thread, a 60 fps game at a 72 fps scan leaves the
// display repeating refreshes many times a second (flicker), and a late frame
// leaves a partly lit step of the beam's scan on screen (beams on half the
// screen). The rebuilt presenter does neither in the very same scenarios.
TEST(SimTheOldPresenterShowsTheReportedFaultsAndTheNewOneDoesNot) {
    auto heldPartScans = [](const Scenario& sc, const Result& r) {
        int held = 0;
        for (const Shown& s : r.refreshes) {
            if (s.fresh || !s.show || s.time < 2 * kSecond) continue;
            // A repeated refresh that lights one part of the screen and not another: a step of the scan stood still.
            if (std::fabs(Light(sc, s, 0.05) - Light(sc, s, 0.5)) > 0.5) ++held;
        }
        return held;
    };
    Scenario sc;
    sc.refreshHz = 144.0;
    sc.ratio = 2.0;
    sc.shaderScan = kShaderScanKeepColors + kShaderScanRolling;
    sc.game.ownLimiterFps = 60.0;
    sc.seconds = 12.0;
    Scenario old = sc;
    old.legacy = true;
    const Result before = Run(old), after = Run(sc);
    CHECK(before.missed > 100);              // More than ten times a second.
    CHECK(heldPartScans(old, before) > 50);
    CHECK_EQ(after.missed, uint64_t{0});
    CHECK_EQ(heldPartScans(sc, after), 0);
    CHECK(Fps(after, 2, 12) > 59.9);

    // A game that mostly keeps up, with a late frame now and then.
    sc.game = GameModel{};
    sc.game.workMs = 9.0;
    sc.game.spikeChance = 0.03;
    sc.game.spikeMs = 12.0;
    old = sc;
    old.legacy = true;
    const Result before2 = Run(old), after2 = Run(sc);
    CHECK(before2.missed > 5);
    CHECK(heldPartScans(old, before2) > 2);
    CHECK_EQ(after2.missed, uint64_t{0});
    CHECK_EQ(heldPartScans(sc, after2), 0);
}

// Why the first return offers whole numbers of refreshes per frame only: at
// 2.4 refreshes per frame (60 fps at 144 Hz) the light itself swings below the
// strobe's rate, with perfect timing: about 8% at 36 Hz on each scanline of the
// rolling scan, 9% for the whole screen with global refresh, a third at 24 Hz
// with the sharper scan. At 2 refreshes per frame there is none. So 60 fps games
// on a 144 Hz display run at 2 refreshes with the display at 120 Hz.
TEST(SimFractionalRatiosSwingBelowTheStrobeRate) {
    auto swing = [](double ratio, int shaderScan, bool wholeScreen) {
        Scenario sc;
        sc.refreshHz = 144.0;
        sc.ratio = ratio;
        sc.shaderScan = shaderScan;
        sc.game.ownLimiterFps = 144.0 / ratio;
        sc.seconds = 12.0;
        const Result r = Run(sc);
        const size_t from = 288, n = 1200;   // 100 times the 12 refreshes the 2.4 pattern takes.
        double worst = 0;
        std::vector<double> screen(n, 0.0);
        for (int row = 0; row < 24; ++row) {
            std::vector<double> light(n);
            for (size_t i = 0; i < n; ++i) { light[i] = Light(sc, r.refreshes[from + i], (row + 0.5) / 24); screen[i] += light[i] / 24; }
            worst = std::max(worst, LowFrequencySwing(light, 144.0, 0.9 * 144.0 / ratio));
        }
        return wholeScreen ? LowFrequencySwing(screen, 144.0, 0.9 * 144.0 / ratio) : worst;
    };
    const int rolling = kShaderScanKeepColors + kShaderScanRolling;
    CHECK(swing(2.4, rolling, false) > 0.05);
    CHECK(swing(2.4, kShaderScanKeepColors, true) > 0.05);
    CHECK(swing(2.4, rolling + kShaderScanSharp, false) > 0.25);
    CHECK(swing(2.0, rolling, false) < 1e-9);
    CHECK(swing(2.0, kShaderScanKeepColors, true) < 1e-9);
    CHECK(swing(2.0, rolling + kShaderScanSharp, false) < 1e-9);
    // And so no rate with a fraction is offered.
    for (double hz : {120.0, 144.0, 165.0, 240.0, 360.0})
        for (MotionMode mode : {MotionMode::BlackFrames, MotionMode::CrtBeam})
            for (const MotionRate& rate : MotionRates(mode, hz, true)) {
                CHECK(!rate.fractional);
                CHECK(Near(rate.ratio, std::round(rate.ratio), 1e-9));
            }
}

// --- What the Windows self-test reads back from the real presenter ---

namespace {
std::vector<CaptureLine> Cycles(int count, int ratio, int first = 1) {
    std::vector<CaptureLine> lines;
    for (int c = 0; c < count; ++c)
        for (int k = 0; k < ratio; ++k) lines.push_back({first + c * ratio + k, static_cast<double>(k), k == 0, k == 0, false, 0, -1});
    return lines;
}
} // namespace

TEST(CaptureLogParsesWhatThePresenterWrites) {
    const auto lines = ParseCaptureLog("1 0.000 1 1 0 0 -1\n2 1.000 0 0 0 2 0 16.625\nnot a line\n3 0.000 1 0 1 0 1\n");
    CHECK_EQ(lines.size(), size_t{3});
    CHECK(lines[0].newCycle && lines[0].latched && !lines[0].hold && lines[0].saved == -1);
    CHECK_EQ(lines[1].missed, 2);
    CHECK_EQ(lines[1].saved, 0);
    CHECK(lines[1].wakeMs == 16.625 && lines[0].wakeMs == 0);
    CHECK(lines[2].hold && !lines[2].latched);
}

TEST(CadenceCheckPassesWholeCyclesAndCountsLateOnes) {
    for (int ratio : {2, 3, 4}) {
        auto lines = Cycles(50, ratio);
        lines[static_cast<size_t>(10 * ratio)].latched = false;   // The game was late once: the frame before, shown whole again.
        const auto check = CheckCadence(lines, ratio);
        CHECK(check.Ok());
        CHECK_EQ(check.cycles, 50);
        CHECK_EQ(check.lateCycles, 1);
        CHECK_EQ(check.pictures, 50 * ratio);
    }
}

// The 1.56 fault: a late game frame made the display show the lit half twice,
// or start over before the dark half came.
TEST(CadenceCheckCatchesACycleCutShortOrOutOfOrder) {
    auto cut = Cycles(20, 2);
    cut.erase(cut.begin() + 11);                 // A cycle's dark picture never came.
    auto check = CheckCadence(cut, 2);
    CHECK_EQ(check.broken, 1);
    CHECK_EQ(check.firstBroken, cut[11].picture);

    auto twice = Cycles(20, 3);
    twice[7].windowStart = twice[6].windowStart; // The same step of the scan shown twice.
    check = CheckCadence(twice, 3);
    CHECK_EQ(check.broken, 1);
    CHECK_EQ(check.firstBroken, twice[7].picture);

    auto stray = Cycles(20, 2);
    stray.insert(stray.begin() + 8, CaptureLine{99, 1.0, false, false, false, 0, -1});   // A lit picture outside any cycle.
    CHECK_EQ(CheckCadence(stray, 2).broken, 1);
}

TEST(CadenceCheckAllowsHeldPicturesAndAnUnfinishedLastCycle) {
    auto lines = Cycles(10, 2);
    // After repeated misses the strobing is held steady: mid-cycle, then for a while, then cycles again.
    lines[9].hold = true;
    for (int i = 0; i < 6; ++i) lines.insert(lines.begin() + 10, CaptureLine{50 + i, static_cast<double>(i % 2), i % 2 == 0, false, true, 0, -1});
    lines[9].missed = 3;
    lines.pop_back();                            // The log ends mid-cycle.
    const auto check = CheckCadence(lines, 2);
    CHECK(check.Ok());
    CHECK_EQ(check.held, 7);
    CHECK_EQ(check.missed, 3);
    CHECK_EQ(check.cycles, 8);
}

TEST(RowLightSpreadTellsEvenLightFromHalfAScreen) {
    // Black frames: lit, then dark. Every row gets the same.
    CHECK(RowLightSpread({std::vector<double>(180, 0.4), std::vector<double>(180, 0.0)}) < 1e-9);
    // A rolling scan: each row's light is split between the two pictures.
    std::vector<double> first(180), second(180);
    for (size_t r = 0; r < 180; ++r) { first[r] = 0.4 * static_cast<double>(r) / 179.0; second[r] = 0.4 - first[r]; }
    CHECK(RowLightSpread({first, second}) < 1e-9);
    // The fault: the same half-lit picture twice. The top gets nothing, the bottom double.
    CHECK(RowLightSpread({first, first}) > 1.5);
    // Nothing lit, or pictures of different sizes.
    CHECK(RowLightSpread({std::vector<double>(180, 0.0)}) < 0);
    CHECK(RowLightSpread({std::vector<double>(180, 0.1), std::vector<double>(90, 0.1)}) < 0);
}

// ---------------------------------------------------------------------------
// 1.64: the lock (the display holds the presenter to one picture per refresh)
// ---------------------------------------------------------------------------

TEST(OnlyTheExperimentalBuildMayStrobeAndOnlyAfterTheWarning) {
    // EeK's go of 2026-12-23 is for the Experimental build. Stable needs another one.
    for (MotionMode mode : {MotionMode::Off, MotionMode::BlackFrames, MotionMode::CrtBeam, MotionMode::Steady})
        for (bool experimental : {false, true})
            for (bool accepted : {false, true})
                CHECK_EQ(MotionStrobeAllowed(experimental, accepted, mode), experimental && accepted && (mode == MotionMode::BlackFrames || mode == MotionMode::CrtBeam));
    // An app that says nothing (Stable, or a Flatline.exe from before 1.98) leaves the block at 0: measure only.
    CHECK_EQ(PacerBlock{}.motionMayStrobe, 0);
    for (bool locked : {false, true}) CHECK(!MotionMayStrobe(false, false, false, locked));
    // Allowed, it still takes the proof.
    CHECK(!MotionMayStrobe(true, false, false, false));
    CHECK(MotionMayStrobe(true, false, false, true));
    // The build's own test game: with the proof, or in the runs that test the strobing itself.
    CHECK(!MotionMayStrobe(false, true, false, false));
    CHECK(MotionMayStrobe(false, true, false, true));
    CHECK(MotionMayStrobe(false, true, true, false));
    // That freedom is the test game's alone.
    for (bool locked : {false, true}) CHECK(!MotionMayStrobe(false, false, true, locked));
}

TEST(CheckModeShowsEveryGameFrameAndNeverHoldsTheGame) {
    // 1.64 check only: one refresh per cycle, the game not paced. A game at the
    // display's rate has every frame shown; one at half of it has each shown twice.
    const double second = 1000.0, refresh = second / 120.0;
    for (int every : {1, 2}) {
        DisplayPacedMotion logic;
        logic.Reset(1.0, second, false);
        uint64_t fence = 0;
        int shownNew = 0, pictures = 0;
        for (int i = 0; i < 240; ++i) {
            const double now = i * refresh;
            if (i % every == 0) {
                const int slot = logic.AcquireWriteSlot();
                CHECK(slot >= 0);
                const double arrival = now - 1.0;
                CHECK(logic.Publish(slot, ++fence, arrival) <= arrival);   // Never held.
            }
            const RefreshPlan plan = logic.BeginRefresh(now, refresh, 0, fence);
            CHECK(plan.show && plan.newCycle);
            ++pictures;
            if (plan.latched) ++shownNew;
        }
        CHECK_EQ(shownNew, 240 / every);
        CHECK_EQ(logic.Queue().dropped, 0ull);
        CHECK_EQ(logic.gatedFrames, 0ull);
    }
}

TEST(LockIsProvenOnlyAfterTwoSecondsOfHeldPictures) {
    const double hz = 120.0, refresh = 1000.0 / hz;   // Milliseconds.
    RefreshLock lock;
    lock.Reset(1000.0);
    CHECK(!lock.locked);   // Unproven from the start.
    double now = 0;
    int pictures = 0;
    while (!lock.locked && pictures < 2000) {
        now += refresh;
        CHECK(!lock.Update(now, refresh, refresh, 0));
        ++pictures;
    }
    CHECK(lock.locked);
    CHECK(pictures >= static_cast<int>(RefreshLock::kProofSeconds * hz));
    CHECK(pictures <= static_cast<int>(RefreshLock::kProofSeconds * hz) + 2);
    CHECK_EQ(lock.fast, 0ull);
}

// A display and its queue of one picture, as the presenter sees them: a present
// comes back at once while the queue has room, else when the display takes the
// queued picture at its next refresh. `holds` false: it always comes back at once.
struct LockSim {
    double refresh = 1000.0 / 120.0;
    bool holds = true;
    bool vblankSignal = true;   // The presenter's own wait ends at a refresh; else a refresh after its turn began.
    double draw = 0.3;          // A picture's own work, ms.
    RefreshLock lock;
    double now = 0.37;
    double queuedUntil = -1;    // When the display takes the queued picture; before now: the queue is empty.
    int pictures = 0, waits = 0;
    std::vector<double> shownAt;

    double NextRefresh(double t) const { return (std::floor(t / refresh + 1e-6) + 1.0) * refresh; }
    void Run(double until) {
        lock.Reset(1000.0);
        while (now < until) {
            const double turnStart = now;
            now += draw;
            if (holds && queuedUntil > now) now = queuedUntil;   // Held until the display took the picture before.
            queuedUntil = NextRefresh(now);
            ++pictures;
            shownAt.push_back(now);
            if (lock.Update(now, now - turnStart, refresh, 0)) {
                ++waits;
                now = vblankSignal ? NextRefresh(now) : std::max(now, turnStart + refresh);
                lock.Waited();
            }
        }
    }
};

TEST(LockIsNeverProvenWhenTheDisplayDoesNotHoldThePresenter) {
    // The first real PC: every present came back at once, 6,300 a second at 120 Hz.
    // After a few pictures the presenter waits for every refresh itself: one
    // picture per refresh from then on, and the proof never stands.
    for (bool signal : {true, false}) {
        LockSim sim;
        sim.holds = false;
        sim.vblankSignal = signal;
        sim.Run(30000.0);
        CHECK(sim.lock.selfPaced);
        CHECK(!sim.lock.locked);
        CHECK_EQ(sim.lock.losses, 0ull);
        // Never faster than the display, but for the first few pictures.
        CHECK(sim.pictures <= static_cast<int>(30000.0 / sim.refresh) + 8);
        CHECK(sim.pictures >= static_cast<int>(0.9 * 30000.0 / sim.refresh));
        CHECK(sim.lock.fast + 8 >= static_cast<uint64_t>(sim.pictures));
        for (size_t i = 10; i < sim.shownAt.size(); ++i) CHECK(sim.shownAt[i] - sim.shownAt[i - 1] > 0.9 * sim.refresh);
    }
}

TEST(LockIsProvenOnADisplayThatHoldsAndThePresenterNeverWaitsItself) {
    // Also at the start (the queue is empty: the first present comes back at once),
    // and whatever part of a refresh the presenter's own work takes.
    for (double hz : {60.0, 120.0, 144.0, 240.0}) {
        for (double draw : {0.2, 2.0}) {
            LockSim sim;
            sim.refresh = 1000.0 / hz;
            sim.draw = draw;
            sim.Run(10000.0);
            CHECK(sim.lock.locked);
            CHECK(!sim.lock.selfPaced);
            CHECK_EQ(sim.waits, 0);
            CHECK_EQ(sim.lock.fast, 0ull);
        }
    }
}

TEST(LockRecoversAfterTheQueueRanEmptyOnADisplayThatHolds) {
    // The presenter waited itself once (a stray quick picture): the display's
    // queue is empty after that, so the next present comes back at once again.
    // That must not count against a display that holds, or it would never get
    // out of waiting (seen on the build machine, which has no vblank signal).
    for (bool signal : {true, false}) {
        RefreshLock lock;
        lock.Reset(1000.0);
        const double refresh = 1000.0 / 120.0;
        double now = 0;
        for (int i = 0; i < 600; ++i) { now += refresh; lock.Update(now, refresh, refresh, 0); }
        CHECK(lock.locked);
        now += 0.2;
        CHECK(lock.Update(now, 0.2, refresh, 0));   // One picture that wasn't held.
        CHECK(!lock.locked);
        now += signal ? refresh : 0.63 * refresh;
        lock.Waited();
        // The queue is empty: one quick picture, then one that waits for the rest of its refresh, then whole refreshes.
        now += 0.2;
        CHECK(!lock.Update(now, 0.2, refresh, 0));
        now += 0.4 * refresh;
        CHECK(!lock.Update(now, 0.4 * refresh, refresh, 0));
        for (int i = 0; i < 600; ++i) { now += refresh; CHECK(!lock.Update(now, refresh, refresh, 0)); }
        CHECK(lock.locked);
        CHECK(!lock.selfPaced);
        CHECK_EQ(lock.fast, 1ull);
        CHECK_EQ(lock.losses, 1ull);
    }
}

TEST(LockIsLostAtTheFirstPictureThatIsNotHeldAndTakesLongerToProveAgain) {
    const double refresh = 1000.0 / 120.0;
    RefreshLock lock;
    lock.Reset(1000.0);
    double now = 0;
    auto held = [&](int n) { for (int i = 0; i < n; ++i) { now += refresh; lock.Update(now, refresh, refresh, 0); } };
    held(300);
    CHECK(lock.locked);
    now += 0.3;
    CHECK(lock.Update(now, 0.3, refresh, 0));
    CHECK(!lock.locked);
    CHECK_EQ(lock.losses, 1ull);
    CHECK_EQ(lock.ProofNeeded(), 2.0 * RefreshLock::kProofSeconds);
    held(static_cast<int>(RefreshLock::kProofSeconds * 120.0) + 5);
    CHECK(!lock.locked);   // Two seconds are no longer enough.
    held(static_cast<int>(RefreshLock::kProofSeconds * 120.0));
    CHECK(lock.locked);
}

TEST(LockCountsThePresentsTheDisplayItselfReports) {
    // Each turn takes a refresh (the presenter waits itself), but the display's
    // own count shows two presents on one refresh: not one picture per refresh.
    const double refresh = 1000.0 / 120.0;
    RefreshLock lock;
    lock.Reset(1000.0);
    double now = 0;
    for (int i = 0; i < 600; ++i) { now += refresh; lock.Update(now, refresh, refresh, i % 50 == 49 ? 1 : 0); CHECK(!lock.locked); }
    CHECK_EQ(lock.surplus, 12ull);
    CHECK_EQ(lock.fast, 0ull);
}

TEST(LockCatchesADisplayThatTakesPicturesFasterThanItsRefreshes) {
    // Not held, but each turn takes more than half a refresh (a slow draw, a 240 Hz
    // display): the pictures still run ahead of the display. Never proven, and
    // the presenter ends up waiting for every refresh itself.
    for (double turn : {0.55, 0.7, 0.9}) {
        LockSim sim;
        sim.refresh = 1000.0 / 240.0;
        sim.holds = false;
        sim.draw = turn * sim.refresh;
        sim.Run(10000.0);
        CHECK(!sim.lock.locked);
        CHECK(sim.lock.selfPaced);
        CHECK(sim.pictures <= static_cast<int>(10000.0 / sim.refresh) + 40);
    }
    // The same pace without any turn being told apart (a proof on turn times alone would pass it): the count gives it away.
    const double refresh = 1000.0 / 240.0;
    RefreshLock lock;
    lock.Reset(1000.0);
    double now = 0;
    for (int i = 0; i < 4000; ++i) { now += 0.93 * refresh; lock.Update(now, refresh, refresh, 0); CHECK(!lock.locked); }
}

TEST(LockStandsWithJitterAndAPeriodKnownALittleOff) {
    // A display that holds: late and early wakes around each refresh, and a
    // refresh period measured 0.1% long or short. No picture is ever "not held".
    const double refresh = 1000.0 / 120.0;
    for (double scale : {0.999, 1.0, 1.001}) {
        RefreshLock lock;
        lock.Reset(1000.0);
        double now = 0;
        for (int i = 0; i < 120 * 60; ++i) {
            const double turn = refresh * (i % 2 ? 1.3 : 0.7);
            now += turn;
            CHECK(!lock.Update(now, turn, refresh * scale, 0));
        }
        CHECK(lock.locked);
        CHECK_EQ(lock.fast, 0ull);
        CHECK_EQ(lock.losses, 0ull);
    }
}

TEST(LockIsNotProvenWithoutARefreshPeriod) {
    RefreshLock lock;
    lock.Reset(1000.0);
    for (int i = 0; i < 1000; ++i) { CHECK(lock.Update(i * 8.0, 8.0, 0, 0)); CHECK(!lock.locked); }
}

TEST(LockKeepsThroughAMissedRefreshAndItsCatchUp) {
    const double refresh = 1000.0 / 120.0;
    RefreshLock lock;
    lock.Reset(1000.0);
    double now = 0;
    auto held = [&](int n) { for (int i = 0; i < n; ++i) { now += refresh; lock.Update(now, refresh, refresh, 0); } };
    held(300);
    CHECK(lock.locked);
    // The thread was late by two refreshes: the queue ran dry, so the next two pictures come back at once.
    now += 3 * refresh;
    CHECK(!lock.Update(now, 3 * refresh, refresh, 0));
    for (int i = 0; i < 2; ++i) { now += 0.2; CHECK(!lock.Update(now, 0.2, refresh, 0)); }
    CHECK(lock.locked);
    CHECK_EQ(lock.fast, 0ull);
    // A third one at once is not catch-up.
    now += 0.2;
    CHECK(lock.Update(now, 0.2, refresh, 0));
    CHECK(!lock.locked);
}

TEST(QueueShowsAFastGameWhoseCopiesFinishLate) {
    // 1.64 check only: the game runs at the display's rate and its frame copies
    // finish three frames late (a busy GPU; the build machine's software one
    // behind the game's own V-SYNC). Dropping the oldest waiting frame every
    // time left no frame that could ever be shown: a frozen picture.
    for (int lag : {0, 1, 3, 5}) {
        FrameQueue q;
        q.Reset();
        uint64_t fence = 0;
        int latched = 0;
        for (int i = 0; i < 300; ++i) {
            const uint64_t completed = fence > static_cast<uint64_t>(lag) ? fence - lag : 0;
            const int slot = q.AcquireWriteSlot(completed);
            CHECK(slot >= 0);
            q.Publish(slot, ++fence, i);
            if (q.Latch(completed)) ++latched;
        }
        CHECK(latched >= 300 / (lag + 2));
    }
}

TEST(LandingCheckCountsEachPictureByTheDisplaysOwnCount) {
    LandingCheck land;
    for (int i = 0; i < 100; ++i) land.Observe(1, 1);
    land.Observe(2, 1);   // Two pictures on one refresh: one was never shown in full.
    for (int i = 0; i < 50; ++i) land.Observe(1, 1);
    land.Observe(1, 3);   // Two refreshes showed the picture before again.
    land.Observe(2, 2);   // Two pictures, two refreshes: the look was late, nothing slipped.
    land.Observe(0, 1);   // Nothing new: not a look.
    land.Observe(1, -1);  // A count that went back (a reset): ignored.
    CHECK_EQ(land.pictures, 100ull + 2 + 50 + 1 + 2);
    CHECK_EQ(land.shared, 1ull);
    CHECK_EQ(land.repeats, 2ull);
    CHECK_EQ(land.slips, 2ull);
    CHECK_EQ(land.onTime, 100ull + 1 + 50 + 1 + 2);
    CHECK_EQ(land.longest, 100ull);
    CHECK(land.onTime + land.shared <= land.pictures);
}

TEST(LandingCheckTellsASteadyRefreshFromAVaryingOne) {
    const double nominal = 1000.0 / 120.0;
    LandingCheck fixed, vrr;
    for (int i = 0; i < 1000; ++i) {
        fixed.ObservePeriod(nominal * (1.0 + ((i % 7) - 3) * 0.001), nominal);   // Timestamp jitter only.
        vrr.ObservePeriod(i % 3 ? nominal : 1000.0 / 60.0, nominal);           // Refreshes that wait for a picture.
    }
    CHECK_EQ(fixed.periodSamples, 1000ull);
    CHECK_EQ(fixed.periodOff, 0ull);
    CHECK(fixed.periodMin < nominal && fixed.periodMax > nominal);
    CHECK(vrr.periodOff > 300);
    CHECK(Near(vrr.periodMax, 1000.0 / 60.0, 1e-9));
    fixed.ObservePeriod(0, nominal);   // No period: not a sample.
    CHECK_EQ(fixed.periodSamples, 1000ull);
}

TEST(LandingCheckTimesThePresentCallToTheScreen) {
    LandingCheck land;
    CHECK_EQ(land.ScreenAverage(), 0.0);
    land.ObserveScreen(7.9);
    land.ObserveScreen(0.4);
    land.ObserveScreen(8.1);
    CHECK_EQ(land.screenSamples, 3ull);
    CHECK(Near(land.screenMin, 0.4, 1e-12));
    CHECK(Near(land.screenMax, 8.1, 1e-12));
    CHECK(Near(land.ScreenAverage(), (7.9 + 0.4 + 8.1) / 3.0, 1e-12));
}

TEST(LandingCheckTellsNoiseInTheTimeStampsFromRealLongRefreshes) {
    // 1.72: the 1.68 check on the first real PC: 9% of refreshes more than 2% off
    // (7.6 to 19.9 ms at 120 Hz) with G-SYNC set to full screen only.
    const double nominal = 1000.0 / 120.0;
    LandingCheck land;
    for (int i = 0; i < 1000; ++i) {
        if (i % 10 == 3) { land.ObservePeriod(nominal + 0.7, nominal); land.ObservePeriod(nominal - 0.7, nominal); }   // One late time stamp.
        else land.ObservePeriod(nominal, nominal);
    }
    CHECK_EQ(land.periodOff, 200ull);
    CHECK_EQ(land.periodNoise, 100ull);
    CHECK_EQ(land.periodLong + land.periodShort, 0ull);
    // A refresh that really waited (G-SYNC holding for a late picture): the next one doesn't make up for it.
    land.ObservePeriod(19.9, nominal);
    land.ObservePeriod(nominal, nominal);
    CHECK_EQ(land.periodLong, 1ull);
    // An off sample right before a gap is judged alone.
    land.ObservePeriod(nominal * 0.9, nominal);
    land.PeriodGap();
    CHECK_EQ(land.periodShort, 1ull);
    land.ObservePeriod(nominal * 1.1, nominal);   // Waits for its partner ...
    land.ObservePeriod(nominal * 0.9, nominal);   // ... which makes two periods: noise.
    CHECK_EQ(land.periodNoise, 101ull);
    CHECK_EQ(land.periodLong, 1ull);
    CHECK_EQ(land.periodShort, 1ull);
}

TEST(LandingCheckTellsLeftOutRefreshesFromOtherLengths) {
    // 1.75: the 1.72 check found long refreshes up to 25.06 ms at 120 Hz: about
    // three refreshes, as a refresh left out at a fixed rate gives; G-SYNC gives
    // any length in between.
    const double nominal = 1000.0 / 120.0;
    LandingCheck land;
    land.ObservePeriod(2.0 * nominal, nominal); land.PeriodGap();
    land.ObservePeriod(25.06, nominal); land.PeriodGap();
    land.ObservePeriod(1.4 * nominal, nominal); land.PeriodGap();   // In between: another refresh length.
    land.ObservePeriod(2.3 * nominal, nominal); land.PeriodGap();   // Not near a whole number either.
    land.ObservePeriod(0.9 * nominal, nominal); land.PeriodGap();
    CHECK_EQ(land.periodLong, 4ull);
    CHECK_EQ(land.periodWhole, 2ull);
    CHECK_EQ(land.periodShort, 1ull);
}

// ---------------------------------------------------------------------------
// 1.77: pictures go out late in the refresh (core::PresentLead)
// ---------------------------------------------------------------------------

TEST(PresentLeadStartsSafeAndShortensWhilePicturesLandOnTime) {
    PresentLead lead;
    lead.Reset(1.0);   // Milliseconds.
    const double period = 1000.0 / 120.0;
    CHECK(std::fabs(lead.lead - PresentLead::kStartMs) < 1e-9);
    CHECK(std::fabs(lead.Offset(period) - (period - PresentLead::kStartMs)) < 1e-9);
    // One step per kCleanToStep pictures on time, down to the minimum and no further.
    for (int i = 0; i < PresentLead::kCleanToStep - 1; ++i) lead.Landed(false);
    CHECK(std::fabs(lead.lead - PresentLead::kStartMs) < 1e-9);
    lead.Landed(false);
    CHECK(std::fabs(lead.lead - (PresentLead::kStartMs - PresentLead::kStepMs)) < 1e-9);
    for (int i = 0; i < 200 * PresentLead::kCleanToStep; ++i) lead.Landed(false);
    CHECK(std::fabs(lead.lead - PresentLead::kMinMs) < 1e-9);
    CHECK(lead.lates == 0);
}

TEST(PresentLeadBacksOffAfterALatePictureAndKeepsAFloor) {
    // A compositor that takes pictures 1.2 ms before the vblank: anything later is late.
    PresentLead lead;
    lead.Reset(1.0);
    const double needed = 1.2;
    uint64_t late = 0;
    const auto run = [&](int pictures) {
        for (int i = 0; i < pictures; ++i) {
            const bool isLate = lead.lead < needed;
            if (isLate) ++late;
            lead.Landed(isLate);
        }
    };
    // 3.0 ms down to 1.1 ms takes 19 steps; then it holds for kFloorHold pictures.
    run(19 * PresentLead::kCleanToStep + PresentLead::kFloorHold - 1);
    // It found the point with one late picture and stays just above it.
    CHECK(late == 1);
    CHECK(lead.lates == 1);
    CHECK(lead.lead >= needed);
    CHECK(lead.lead <= needed + PresentLead::kMarginMs + PresentLead::kStepMs + 1e-9);
    CHECK(lead.Floor() >= needed);
    // Later it tries again, about once per kFloorHold pictures on time (5 min at 120 Hz).
    run(10 * PresentLead::kFloorHold);
    CHECK(late >= 2 && late <= 11);
}

TEST(PresentLeadNeverGoesPastTheRefresh) {
    PresentLead lead;
    lead.Reset(1.0);
    for (int i = 0; i < 100; ++i) lead.Landed(true);
    CHECK(lead.lead <= PresentLead::kMaxMs + 1e-9);
    CHECK(lead.Floor() <= PresentLead::kMaxMs + 1e-9);
    CHECK(lead.Offset(1000.0 / 120.0) == 0.0);   // Right after the vblank, as before 1.77.
    CHECK(lead.Offset(0.0) == 0.0);
    // A new run starts safe again.
    lead.Reset(1.0);
    CHECK(lead.lates == 0 && std::fabs(lead.lead - PresentLead::kStartMs) < 1e-9);
}

TEST(PresentLeadStaysWithinAQuarterOfTheRefresh) {
    // 1.83: EeK's 1.81 run: 9 slips that weren't late pictures pushed the lead to 9.4 ms of an
    // 8.3 ms refresh, which only added lag. Now it stops at a quarter of the refresh.
    PresentLead lead;
    lead.Reset(1.0);
    const double period = 1000.0 / 120.0;
    for (int i = 0; i < 30 * PresentLead::kCleanToStep; ++i) lead.Landed(false, period);   // Down to the minimum first.
    CHECK(std::fabs(lead.lead - PresentLead::kMinMs) < 1e-9);
    for (int i = 0; i < 9; ++i) lead.Landed(true, period);
    CHECK(lead.lead > PresentLead::kMinMs);
    CHECK(lead.lead <= period * PresentLead::kMaxShare + 1e-9);
    CHECK(lead.Floor() <= period * PresentLead::kMaxShare + 1e-9);
    CHECK(lead.Offset(period) >= period * (1 - PresentLead::kMaxShare) - 1e-9);
    CHECK(lead.lates == 9);
    // A late picture never shortens it, even where the start lead is above the cap (a fast display).
    lead.Reset(1.0);
    for (int i = 0; i < 9; ++i) lead.Landed(true, 4.0);
    CHECK(std::fabs(lead.lead - PresentLead::kStartMs) < 1e-9);
}

TEST(LandingCheckTimesGameFramesToTheScreen) {
    LandingCheck land;
    CHECK(land.AgeAverage() == 0.0);
    land.ObserveAge(9.0);
    land.ObserveAge(11.0);
    land.ObserveAge(10.0);
    CHECK(land.ageSamples == 3);
    CHECK(land.ageMin == 9.0 && land.ageMax == 11.0);
    CHECK(std::fabs(land.AgeAverage() - 10.0) < 1e-9);
}

TEST(PresentLeadFloorComesDownAfterALongStretchOnTime) {
    // Stray late pictures (a hitch elsewhere) pushed the lead past a whole refresh:
    // after kFloorHold pictures on time it comes back to the minimum.
    PresentLead lead;
    lead.Reset(1.0);
    for (int i = 0; i < 20; ++i) lead.Landed(true);
    CHECK(lead.Offset(1000.0 / 120.0) == 0.0);
    int on = 0;
    while (lead.lead > PresentLead::kMinMs + 1e-9 && on < 100 * PresentLead::kFloorHold) { lead.Landed(false); ++on; }
    CHECK(std::fabs(lead.lead - PresentLead::kMinMs) < 1e-9);
    CHECK(lead.Offset(1000.0 / 120.0) > 7.0);
    CHECK(on > PresentLead::kFloorHold);   // Not before the hold.
}
