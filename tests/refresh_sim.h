// Display-timing simulation for motion clarity (1.58).
//
// A model of what happens between a game and the screen, in simulated time:
//
//   Display     refreshes at a fixed rate. At every refresh it shows the oldest
//               picture in the swap chain's queue that was finished in time, or,
//               when there is none, the same picture again (a missed refresh).
//   Presenter   Flatline's own thread: wakes when the queue has room (after some
//               scheduling delay, now and then a long one), asks the logic under
//               test what the next refresh shows (core::DisplayPacedMotion, the
//               class FlatlinePacer.dll runs) and queues that picture.
//   Game        draws frames that take a varying time, with hitches, optionally
//               behind its own frame limiter; hands each finished frame over and
//               goes on when the logic lets it.
//
// The result is what the screen showed on every refresh. From it the tests work
// out the light each scanline gave per refresh (with the shader's CPU twin,
// core::BeamLightRgb) and check it: no missed refresh, the same light on every
// scanline, no flicker below the strobe's own rate, no frame rate lost.
//
// `legacy` models the presenter up to 1.55 (the game's own thread presents the
// added refreshes inside its Present call), to show that the simulation sees
// the faults that were reported with it.
#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <deque>
#include <vector>

#include "core/motion.h"
#include "core/refresh_pacing.h"

namespace refsim {

namespace core = spikebuster::core;

constexpr double kSecond = 10'000'000.0;   // Ticks, as QueryPerformanceCounter usually counts.
constexpr double kMs = kSecond / 1000.0;

// Small deterministic generator (the same numbers on every platform).
struct Rng {
    uint64_t state;
    explicit Rng(uint64_t seed) : state(seed * 0x9E3779B97F4A7C15ull + 0x1234567ull) {}
    double Uniform() {   // 0..1
        state ^= state << 13; state ^= state >> 7; state ^= state << 17;
        return static_cast<double>(state >> 11) / static_cast<double>(1ull << 53);
    }
    bool Chance(double p) { return p > 0 && Uniform() < p; }
};

struct GameModel {
    double workMs = 4.0;          // Time to draw a frame,
    double workJitterMs = 0.3;    // give or take this much.
    double spikeChance = 0;       // Share of frames that take `spikeMs` longer.
    double spikeMs = 0;
    double hitchEverySec = 0;     // A long stall (loading, shader compile) this often,
    double hitchMs = 0;           // this long.
    double ownLimiterFps = 0;     // The game's own frame limiter (0: none).
    bool limiterFromStart = false;// It times frame starts (sleeps before drawing) rather than presents.
    double copyMs = 0.3;          // The GPU finishes copying the frame this long after the hand-over.
};

struct PresenterModel {
    double wakeJitterMs = 0.2;    // Delay from "queue has room" to the thread running: 0..this,
    double wakeSpikeChance = 0;   // and now and then
    double wakeSpikeMs = 0;       // this much more.
    double stallEverySec = 0;     // A long stall of the presenter (the GPU or CPU is taken) this often,
    double stallMs = 0;           // this long,
    double stallUntilSec = 0;     // until this time (0: for the whole run).
    double renderMs = 0.5;        // From waking to the picture being finished.
    double composeLeadMs = 1.0;   // A picture must be finished this long before a refresh to be shown on it.
};

struct Scenario {
    double refreshHz = 144.0;
    double ratio = 2.0;                  // Refreshes per game frame.
    int shaderScan = 0;                  // core::MotionShaderScan: 0 black frames.
    double gain = 0.5;
    GameModel game;
    PresenterModel presenter;
    double seconds = 20.0;
    uint64_t seed = 1;
    bool motion = true;                  // False: the game alone, to measure its own frame rate.
    bool legacy = false;                 // The presenter up to 1.55.
    bool paceGame = true;
};

struct Shown {
    bool fresh = false;        // A new picture (false: the display repeated the last one).
    bool show = false;         // The picture has content.
    bool hold = false;
    double windowStart = 0;
    int64_t frame[3]{-1, -1, -1};   // Game frames c, c-1, c-2 in the picture.
    bool newCycle = false;
    double time = 0;           // When the refresh started.
};

struct Result {
    std::vector<Shown> refreshes;        // One per display refresh.
    std::vector<double> arrivals;        // When the game handed over each frame.
    std::vector<double> waitsMs;         // How long the logic held the game after each frame.
    std::vector<double> lagMs;           // Hand-over to the start of the cycle showing it, per frame shown.
    uint64_t missed = 0;                 // Display refreshes without a new picture, once pictures flow.
    uint64_t repeatedCycles = 0, droppedFrames = 0, latchedFrames = 0, holds = 0, gatedFrames = 0;
    uint64_t slotClashes = 0;            // Must stay 0.
    bool selfPacedAtEnd = false;
    bool holdAtEnd = false;
    int depthAtEnd = 0;
    double measuredRefreshTicks = 0;
};

inline Result Run(const Scenario& sc) {
    Result out;
    Rng rng(sc.seed);
    const double refresh = kSecond / sc.refreshHz;
    const double end = sc.seconds * kSecond;

    core::DisplayPacedMotion logic;
    logic.Reset(sc.ratio, kSecond, sc.paceGame);
    core::RefreshClock clock;
    clock.Reset(refresh * 1.0002);   // The mode's nominal rate is never exactly the real one.
    core::SubframeSchedule legacySchedule;
    legacySchedule.Reset(sc.ratio);

    struct Picture { double readyAt; Shown shown; uint64_t id; };
    std::deque<Picture> queue;
    uint64_t presentId = 0;
    // What DXGI frame statistics would say.
    uint64_t statShownId = 0, statShownRefresh = 0, statRefresh = 0;
    double statTime = 0;
    uint64_t seenShownId = 0, seenShownRefresh = 0;
    bool seenAny = false;

    // The game's frames: which is in each image slot, and when the GPU finished each copy.
    int64_t slotFrame[core::FrameQueue::kSlots];
    std::fill(std::begin(slotFrame), std::end(slotFrame), -1);
    std::vector<double> copyDone;    // By frame number.
    size_t copyDoneNext = 0;
    auto completedFence = [&](double now) {
        while (copyDoneNext < copyDone.size() && copyDone[copyDoneNext] <= now) ++copyDoneNext;
        return static_cast<uint64_t>(copyDoneNext);   // Frames are fenced 1, 2, 3 ...
    };

    // Presenter thread.
    int depth = core::RefreshHealth::kStartDepth;
    double presenterWake = sc.motion && !sc.legacy ? 0.0 : -1.0;   // -1: waiting for room in the queue.
    double nextStall = sc.presenter.stallEverySec > 0 ? sc.presenter.stallEverySec * kSecond : -1;
    auto wakeDelay = [&](double now) {
        double d = rng.Uniform() * sc.presenter.wakeJitterMs * kMs;
        if (rng.Chance(sc.presenter.wakeSpikeChance)) d += sc.presenter.wakeSpikeMs * kMs;
        if (nextStall >= 0 && now >= nextStall) {
            d += sc.presenter.stallMs * kMs;
            nextStall += sc.presenter.stallEverySec * kSecond;
            if (sc.presenter.stallUntilSec > 0 && nextStall > sc.presenter.stallUntilSec * kSecond) nextStall = -1;
        }
        return d;
    };

    // Game thread.
    int64_t frameNumber = 0;
    double limiterNext = 0;
    double nextHitch = sc.game.hitchEverySec > 0 ? sc.game.hitchEverySec * kSecond : -1;
    double limiterStart = 0;
    auto nextArrival = [&](double start) {
        if (sc.game.ownLimiterFps > 0 && sc.game.limiterFromStart) {
            start = std::max(start, limiterStart);
            limiterStart = start + kSecond / sc.game.ownLimiterFps;
        }
        double work = (sc.game.workMs + (rng.Uniform() * 2 - 1) * sc.game.workJitterMs) * kMs;
        if (rng.Chance(sc.game.spikeChance)) work += sc.game.spikeMs * kMs;
        if (nextHitch >= 0 && start >= nextHitch) { work += sc.game.hitchMs * kMs; nextHitch += sc.game.hitchEverySec * kSecond; }
        double at = start + std::max(work, 0.05 * kMs);
        if (sc.game.ownLimiterFps > 0 && !sc.game.limiterFromStart) {
            // A timer-based limiter: no frame sooner than one period after the last, no catching up.
            at = std::max(at, limiterNext);
            limiterNext = at + kSecond / sc.game.ownLimiterFps;
        }
        return at;
    };
    double gameArrival = nextArrival(0);
    // Legacy: the pictures the game's thread still has to present for its frame.
    std::deque<Shown> legacyPending;
    double legacyLastRelease = 0;
    bool legacyBlocked = false;
    auto legacyPush = [&](double now) {
        while (!legacyPending.empty() && queue.size() < 3) {
            queue.push_back(Picture{now + 0.2 * kMs, legacyPending.front(), ++presentId});
            legacyPending.pop_front();
        }
        if (!legacyPending.empty()) { legacyBlocked = true; return; }
        legacyBlocked = false;
        // "Let the game go at an even pace just above the planned rate" (motion_loop.cpp up to 1.55).
        double release = legacyLastRelease > 0 ? legacyLastRelease + sc.ratio * refresh * 0.997 : now;
        if (release < now || release > now + 2 * sc.ratio * refresh) release = now;
        legacyLastRelease = release;
        gameArrival = nextArrival(release);
    };

    Shown onScreen;
    bool flowing = false;
    uint64_t refreshNumber = 0;
    double vblank = refresh;   // The first refresh.

    while (true) {
        // The next thing to happen.
        double now = vblank;
        int what = 0;
        if (presenterWake >= 0 && presenterWake < now) { now = presenterWake; what = 1; }
        if (!legacyBlocked && gameArrival < now) { now = gameArrival; what = 2; }
        if (now > end) break;

        if (what == 0) {
            // A display refresh.
            ++refreshNumber;
            statRefresh = refreshNumber;
            statTime = now;
            const double lead = sc.presenter.composeLeadMs * kMs;
            if (!queue.empty() && queue.front().readyAt <= now - lead) {
                onScreen = queue.front().shown;
                onScreen.fresh = true;
                statShownId = queue.front().id;
                statShownRefresh = refreshNumber;
                queue.pop_front();
                flowing = true;
            } else {
                onScreen.fresh = false;
                if (flowing) ++out.missed;
            }
            onScreen.time = now;
            out.refreshes.push_back(onScreen);
            if (sc.motion && !sc.legacy && presenterWake < 0 && static_cast<int>(queue.size()) < depth) presenterWake = now + wakeDelay(now);
            if (sc.legacy && legacyBlocked) legacyPush(now);
            vblank += refresh;
        } else if (what == 1) {
            // The presenter runs: one picture for the next free refresh.
            clock.Observe(statRefresh, statTime);
            int missed = 0;
            if (seenAny && statShownId > seenShownId) missed = static_cast<int>((statShownRefresh - seenShownRefresh) - (statShownId - seenShownId));
            if (statShownId > 0) { seenAny = true; seenShownId = statShownId; seenShownRefresh = statShownRefresh; }
            const core::RefreshPlan plan = logic.BeginRefresh(now, clock.period, std::max(0, missed), completedFence(now));
            Shown s;
            s.show = plan.show;
            s.hold = plan.hold;
            s.windowStart = plan.windowStart;
            s.newCycle = plan.newCycle;
            for (int i = 0; i < 3; ++i) s.frame[i] = plan.slots[i] >= 0 ? slotFrame[plan.slots[i]] : -1;
            if (plan.latched) out.lagMs.push_back((now - logic.Queue().ShownArrival()) / kMs);
            queue.push_back(Picture{now + sc.presenter.renderMs * kMs, s, ++presentId});
            depth = plan.queueDepth;
            presenterWake = static_cast<int>(queue.size()) < depth ? now + sc.presenter.renderMs * kMs + wakeDelay(now) : -1.0;
        } else {
            // The game hands a frame over.
            ++frameNumber;
            out.arrivals.push_back(now);
            if (!sc.motion) {
                gameArrival = nextArrival(now);
            } else if (sc.legacy) {
                double windowStart = 0;
                const int count = legacySchedule.NextFrame(windowStart);
                for (int i = 0; i < count; ++i) {
                    Shown s;
                    s.show = true;
                    s.windowStart = windowStart + i;
                    s.newCycle = i == 0;
                    s.frame[0] = frameNumber; s.frame[1] = frameNumber - 1; s.frame[2] = frameNumber - 2;
                    legacyPending.push_back(s);
                }
                legacyPush(now);
            } else {
                const int slot = logic.AcquireWriteSlot();
                // The game must never be handed an image the shader still reads.
                for (int i = 0; i < 3; ++i) if (slot < 0 || slot == logic.Queue().Shown()[i]) ++out.slotClashes;
                if (slot < 0) break;
                slotFrame[slot] = frameNumber;
                const double done = std::max(now + sc.game.copyMs * kMs, copyDone.empty() ? 0.0 : copyDone.back());
                copyDone.push_back(done);
                const double release = logic.Publish(slot, static_cast<uint64_t>(frameNumber), now);
                out.waitsMs.push_back(logic.lastWait / kMs);
                gameArrival = nextArrival(std::max(release, now));
            }
        }
    }
    out.repeatedCycles = logic.Queue().repeated;
    out.droppedFrames = logic.Queue().dropped;
    out.latchedFrames = logic.Queue().latched;
    out.holds = logic.Health().holds;
    out.holdAtEnd = logic.Health().hold;
    out.depthAtEnd = logic.Health().depth;
    out.gatedFrames = logic.gatedFrames;
    out.selfPacedAtEnd = logic.selfPaced;
    out.measuredRefreshTicks = clock.period;
    return out;
}

// The light one scanline gives on one refresh (linear, 1 = full white for the
// whole refresh), for a white picture: what the shader would draw.
inline double Light(const Scenario& sc, const Shown& s, double tube) {
    if (!s.show) return 0;
    if (s.hold) return sc.gain;   // The steady picture: the same average, every refresh.
    const double white[3]{1, 1, 1}, black[3]{0, 0, 0};
    double rgb[3]{};
    core::BeamLightRgb(s.frame[0] >= 0 ? white : black, s.frame[1] >= 0 ? white : black, s.frame[2] >= 0 ? white : black,
                       tube, sc.ratio, sc.gain, s.windowStart, sc.shaderScan, rgb);
    return rgb[0];
}

// Frames per second the game reached between two times.
inline double Fps(const Result& r, double fromSec, double toSec) {
    int n = 0;
    double first = 0, last = 0;
    for (double a : r.arrivals) {
        if (a < fromSec * kSecond || a > toSec * kSecond) continue;
        if (n == 0) first = a;
        last = a;
        ++n;
    }
    return n > 1 ? (n - 1) * kSecond / (last - first) : 0;
}

} // namespace refsim
