// The steady picture that waits behind each strobed one (Presenter::PresentStandby), on a display queue that
// works as Microsoft documents IDXGISwapChain::Present for flip-model swap chains: a present with sync interval 1
// stays up for at least one refresh, one with interval 0 is thrown away when a newer one is queued. A present
// call waits while as many pictures as the frame latency allows are still queued.
//
// Up to 2.16 the waiting picture went out with interval 1. On the first real TV that ran it (EeK's 2.16 report,
// 120 Hz, a 60 fps game) both pictures of a pair were shown: 60 pictures a second instead of 120, the check never
// got anywhere, and the game was held to 46 fps by a scan that ran at half its speed.
#include "check.h"

#include "core/refresh_pacing.h"
#include "core/strobe_guard.h"
#include "refresh_sim.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <deque>

using namespace spikebuster::core;

namespace {

constexpr double kMs = refsim::kMs, kSecond = refsim::kSecond;

struct Setup {
    double hz = 120;
    int standbyInterval = 0;     // 1: up to 2.16.
    int latency = 3;             // SetMaximumFrameLatency.
    double seconds = 60;
    double lateChance = 0;       // Share of pictures handed over 1 to 4 ms late.
    bool strobes = true;         // The scan holds the game (as while it strobes); false: as while the display is checked.
    bool vrr = false;            // G-SYNC or VRR on Flatline's window: with nothing queued the display waits for a picture.
    double gameMs = 3;           // The game's own time for a frame,
    double gameFps = 60;         // and its own limiter.
};
struct Outcome {
    double pictures = 0, gameFps = 0, toScreenMs = 0, turnMs = 0, holdMs = 0, provenAt = -1, gaveUpAt = -1;
    int standbyShown = 0;
};

struct Queue {
    struct Item { int interval; bool standby; double at; uint32_t picture; };
    double period, vblank;
    bool vrr = false;
    std::deque<Item> items;
    uint32_t refresh = 0, shownPicture = 0, shownRefresh = 0;
    uint64_t shown = 0, standbys = 0;
    double toScreen = 0;
    void Vblank() {
        ++refresh;
        while (items.size() > 1 && items.front().interval == 0) items.pop_front();
        if (!items.empty()) {
            const Item it = items.front();
            items.pop_front();
            if (it.standby) ++standbys;
            else { ++shown; toScreen += vblank - it.at; shownPicture = it.picture; shownRefresh = refresh; }
        }
        vblank += period;
    }
    bool Waiting(double now) const { return vrr && items.empty() && now < vblank + kSecond / 48 - period; }
    void Run(double now) { while (vblank <= now && !Waiting(now)) Vblank(); }
    // The call comes back once the queue has room.
    double Present(double now, Item it, int latency) {
        Run(now);
        while (static_cast<int>(items.size()) >= latency) { now = vblank; Vblank(); }
        it.at = now;
        if (vrr && items.empty()) vblank = std::max(vblank, now);   // It waited: up at once.
        items.push_back(it);
        return now + 0.05 * kMs;
    }
};

Outcome Play(const Setup& s) {
    refsim::Rng rng(11);
    Queue queue{kSecond / s.hz, kSecond / s.hz, s.vrr, {}, 0, 0, 0, 0, 0, 0};
    DisplayPacedMotion logic;
    logic.Reset(std::round(s.hz / 60), kSecond);
    StrobeGuard guard;
    guard.Reset(kSecond);
    PresentLead lead;
    lead.Reset(kMs);
    Outcome out;
    double now = 0, turn = 0, limiter = 0, game = 1 * kMs, hold = 0;
    uint32_t picture = 0;
    uint64_t frames = 0, fence = 0, turns = 0;
    uint32_t seenPicture = 0, seenRefresh = 0;
    auto runGame = [&](double until) {
        while (game <= until) {
            const int slot = logic.AcquireWriteSlot();
            const double release = logic.Publish(slot, ++fence, game);
            hold = std::max(hold, logic.lastWait);
            ++frames;
            const double next = std::max(std::max(release, game) + s.gameMs * kMs, limiter);
            limiter = next + kSecond / s.gameFps;
            game = next;
        }
    };
    while (now < s.seconds * kSecond) {
        const double start = now;
        queue.Run(now);
        guard.Look({queue.shownPicture > 0, now, queue.shownPicture, queue.shownRefresh, queue.refresh, queue.vblank - queue.period}, queue.period);
        if (guard.MayStrobe() && out.provenAt < 0) out.provenAt = now / kSecond;
        const int missed = queue.shownPicture > seenPicture && seenPicture ? static_cast<int>((queue.shownRefresh - seenRefresh) - (queue.shownPicture - seenPicture)) : 0;
        if (queue.shownPicture != seenPicture) { lead.Landed(missed > 0, queue.period); seenPicture = queue.shownPicture; seenRefresh = queue.shownRefresh; }
        logic.TimeGame(s.strobes);
        logic.BeginRefresh(now, queue.period, std::max(0, missed), fence);
        now = queue.Present(now + 0.3 * kMs, {1, false, 0, ++picture}, s.latency);
        turn += now - start;
        ++turns;
        queue.Run(now);
        const double signal = queue.vblank;              // WaitForVBlank.
        queue.Run(signal);
        now = queue.Present(signal + 0.1 * kMs, {s.standbyInterval, true, 0, picture}, s.latency);
        now = std::max(now, signal + lead.Offset(queue.period));
        if (rng.Chance(s.lateChance)) now += (1 + 3 * rng.Uniform()) * kMs;
        runGame(now);
    }
    out.pictures = static_cast<double>(queue.shown) / s.seconds;
    out.gameFps = static_cast<double>(frames) / s.seconds;
    out.toScreenMs = queue.toScreen / static_cast<double>(queue.shown) / kMs;
    out.turnMs = turn / static_cast<double>(turns) / kMs;
    out.holdMs = hold / kMs;
    out.standbyShown = static_cast<int>(queue.standbys);
    return out;
}

void Print(const char* name, const Outcome& o) {
    printf("  %s: %.1f pictures a second, %.1f ms to the screen, a turn %.1f ms, the game %.1f fps, held up to %.1f ms, %d waiting pictures shown, proven at %.1f s\n", name, o.pictures,
           o.toScreenMs, o.turnMs, o.gameFps, o.holdMs, o.standbyShown, o.provenAt);
}

} // namespace

TEST(TheSteadyPictureInWaitingNeverTakesARefreshOfItsOwn) {
    // The bug, with the numbers of the report: 60.0 pictures a second, 27.3 ms to the screen, held up to 20.8 ms, 46 fps.
    Setup before;
    before.standbyInterval = 1;
    before.strobes = true;
    before.gameMs = 0.8;
    const Outcome old = Play(before);
    Print("2.16", old);
    CHECK(old.pictures > 59 && old.pictures < 61);
    CHECK(old.toScreenMs > 22 && old.toScreenMs < 30);
    CHECK(old.holdMs > 20.7 && old.holdMs < 20.9);
    CHECK(old.gameFps > 44 && old.gameFps < 48);
    CHECK(old.provenAt < 0);
    for (double hz : {120.0, 180.0, 240.0})
        for (bool vrr : {false, true})
            for (double late : {0.0, 0.0002}) {
                Setup s;
                s.hz = hz;
                s.vrr = vrr;
                s.lateChance = late;
                s.strobes = false;
                const Outcome now = Play(s);
                Print("now", now);
                CHECK(now.pictures > 0.995 * hz);
                CHECK(now.gameFps > 59);
                CHECK(late > 0 || now.standbyShown <= 1);
                CHECK(now.provenAt > 0 && now.provenAt < 60);
            }
}

TEST(CheckingTheDisplayNeverSlowsTheGame) {
    // Even where the pictures come at half their rate, as they did in 2.16.
    for (int interval : {0, 1})
        for (double fps : {30.0, 59.94, 60.0, 1000.0}) {   // 1000: no limiter of its own.
            Setup s;
            s.standbyInterval = interval;
            s.strobes = false;
            s.gameFps = fps;
            const Outcome o = Play(s);
            CHECK(o.gameFps > 0.99 * std::min(fps, 60.0));
            CHECK(o.gameFps < 61);   // Nor does it run away: the graphics card gets the load it will have.
        }
}
