// Steady motion's pace (core::SteadyPace) on simulated displays: one with a fixed rate, and one that
// waits for pictures (G-SYNC or VRR), as EeK's TV did in the 1.99 report.
#include "check.h"

#include "core/refresh_pacing.h"
#include "refresh_sim.h"

#include <algorithm>
#include <cmath>
#include <cstdio>

using namespace spikebuster::core;

namespace {

struct Screen {
    double hz = 144;
    bool waits = false;          // G-SYNC or VRR: with no picture ready it waits for one, down to 48 Hz.
    double lateChance = 0;       // Share of pictures handed over 1 to 4 ms late (the thread was busy).
    double hitchEverySec = 0;    // The thread stops for 30 ms this often.
    double drawingMs = 0.57;
    double thinksMs = 0;         // What Flatline takes for it (0: the same). After a hiccup of the graphics card it is far off for a while.
    double leadMs = 1.79;        // As in the report. Fixed here, so that both versions run with the same one.
    bool pace = true;            // False: 1.99, which always waits for the signal.
};

struct Seen {
    double perSecond = 0;        // Pictures.
    double offOften = 0;         // Share of pictures shown more than 1 ms from the moment they were drawn for.
};

// The display. A picture goes up when the one before has had its refresh; the signal comes at that moment too.
struct Display {
    double period = 0, longest = 0;
    bool waits = false;
    double done = 0;             // When the picture on the screen has had its refresh.
    double ready = 0, meant = 0;
    bool have = false;           // One picture waits; a newer one takes its place.
    double signal = 0;           // The last one sent.
    int shown = 0, off = 0;

    void Up(double at) {
        ++shown;
        if (std::fabs(at - meant) > refsim::kMs) ++off;
        have = false;
        done = at + period;
    }
    // Everything up to `now`, or up to the first signal after `now` where `untilSignal`.
    void Run(double now, bool untilSignal) {
        for (;;) {
            if (signal < done) {   // The picture's refresh ends.
                if (untilSignal ? signal > now : done > now) return;
                signal = done;
                if (untilSignal && signal > now) return;
            }
            // What comes next. Waiting, nothing in hand: the same picture again after the longest wait.
            const double again = waits ? done - period + longest : done;
            if (have && std::max(ready, done) <= again) {
                const double at = std::max(ready, done);
                if (!untilSignal && at > now) return;
                Up(at);
            } else {
                if (!untilSignal && again > now) return;
                done = again + period;
            }
        }
    }
    void Hand(double at, double when) { have = true; ready = at; meant = when; }
};

Seen Play(const Screen& screen, double seconds = 60) {
    const double ms = refsim::kMs, period = refsim::kSecond / screen.hz, drawing = screen.drawingMs * ms;
    refsim::Rng rng(7);
    Display display{period, refsim::kSecond / 48, screen.waits, period};
    SteadyPace pace;
    const double offset = period - screen.leadMs * ms, thinks = std::min(screen.thinksMs > 0 ? screen.thinksMs * ms : drawing, 0.5 * offset);
    double now = 0, nextHitch = screen.hitchEverySec * refsim::kSecond;
    while (now < seconds * refsim::kSecond) {
        // As motion_presenter.cpp does: drawn for the next refresh by the display's own signals, then handed over.
        display.Run(now, false);
        const double meant = screen.pace && pace.AtOnce() ? now + thinks : display.signal + period * (std::floor((now - display.signal) / period) + 1);
        display.Hand(now + drawing, meant);
        pace.Handed(now);
        if (!screen.pace || pace.BySignal()) {
            display.Run(now, true);
            now = std::max(now, display.signal) + 0.02 * ms;
        }
        const double due = screen.pace ? pace.Next(now, period, offset, thinks) : now + offset - thinks;
        now = std::max(now + 0.01 * ms, due);
        if (rng.Chance(screen.lateChance)) now += (1 + 3 * rng.Uniform()) * ms;
        if (nextHitch > 0 && now > nextHitch) { now += 30 * ms; nextHitch += screen.hitchEverySec * refsim::kSecond; }
    }
    return {display.shown / seconds, static_cast<double>(display.off) / display.shown};
}

} // namespace

TEST(SteadyPaceKeepsTheFullRateWhereTheDisplayWaitsForPictures) {
    for (double hz : {120.0, 144.0, 240.0})
        for (double drawingMs : {0.57, 1.5})
            for (double late : {0.0, 0.002, 0.02}) {
                Screen screen{hz, true, late, 5, drawingMs};
                const Seen now = Play(screen);
                screen.pace = false;
                const Seen before = Play(screen);
                printf("  G-SYNC %3.0f Hz, drawing %.2f ms, %.1f%% late: %.1f pictures a second, %.1f%% off (1.99: %.1f, %.0f%%)\n", hz, drawingMs, 100 * late, now.perSecond, 100 * now.offOften,
                       before.perSecond, 100 * before.offOften);
                CHECK(now.perSecond > 0.98 * hz);
                CHECK(now.offOften < 0.005 + 1.5 * late);
                // The bug, so that this test sees it.
                CHECK(before.perSecond < 0.81 * hz);
                CHECK(before.offOften > 0.3);
            }
    // A hiccup of the graphics card: the first Windows run of 2.00 fell to 40 of 64 pictures a second for a while after one.
    for (double hz : {64.0, 144.0}) CHECK(Play({hz, true, 0.002, 5, 0.57, 60}).perSecond > 0.98 * hz);
    // The lead it starts with takes most of a refresh at 240 Hz.
    for (double hz : {144.0, 240.0}) CHECK(Play({hz, true, 0.002, 5, 0.57, 0, 3}).perSecond > 0.98 * hz);
    // As in the first report from a real TV: 4K, 144 Hz, 79 pictures a second.
    Screen tv{144, true, 0.002};
    CHECK(Play(tv).perSecond > 143);
    tv.pace = false;
    const Seen before = Play(tv);
    printf("  The TV of the report, 1.99: %.1f pictures a second, %.0f%% off\n", before.perSecond, 100 * before.offOften);
    CHECK(before.perSecond > 75 && before.perSecond < 90);
    CHECK(before.offOften > 0.9);
}

TEST(SteadyPaceChangesNothingAtAFixedRate) {
    for (double hz : {60.0, 120.0, 144.0, 240.0})
        for (double drawingMs : {0.57, 1.5})
            for (double late : {0.0, 0.002, 0.02}) {
                Screen screen{hz, false, late, 5, drawingMs};
                const Seen now = Play(screen);
                screen.pace = false;
                const Seen before = Play(screen);
                printf("  fixed %3.0f Hz, drawing %.2f ms, %.1f%% late: %.1f pictures a second, %.2f%% off (1.99: %.1f, %.2f%%)\n", hz, drawingMs, 100 * late, now.perSecond, 100 * now.offOften,
                       before.perSecond, 100 * before.offOften);
                CHECK(now.perSecond > before.perSecond - 0.3);
                CHECK(now.offOften < before.offOften + 0.001);
            }
}
