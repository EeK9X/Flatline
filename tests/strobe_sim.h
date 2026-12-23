// Simulation of motion clarity's safety check: a display that can go wrong in
// every way the check builds met on real PCs, the presenter as it runs there
// (waits for the vblank, hands one picture over just before the next), and
// core::StrobeGuard deciding between strobing and a steady picture.
//
// The guard sees only what DXGI frame statistics would say. The result is judged
// by what the screen really showed: the light over the last 50 ms (about what the
// eye adds up, in whole frames) against the steady picture's. More than 10% off
// is a blink, the change in brightness from which WCAG 2 counts a flash.
//
// Black frames, the hardest pattern: any slip shows.
#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>

#include "core/strobe_guard.h"
#include "refresh_sim.h"

namespace strobesim {

namespace core = spikebuster::core;
using refsim::Rng;
constexpr double kSecond = refsim::kSecond;
constexpr double kHandOver = 0.79;   // Where in the refresh a picture is handed over: 1.75 ms before the next at 120 Hz (EeK's 1.83 run).

struct Scenario {
    double hz = 120;
    int ratio = 2;                 // Refreshes per game frame: one lit, the others black.
    double seconds = 600;
    uint64_t seed = 1;
    double from = 0;               // Seconds: the faults below start here (the display is fine before).
    double until = 1e9;            // ... and end here.
    // What the screen does. Chances are per second.
    double slipsPerSecond = 0;     // The picture isn't taken for its refresh: the one before shows again, and
    bool slipLosesOne = true;      // it is lost to the next one (EeK's 1.84 run), or shows a refresh later.
    double stretchPerSecond = 0;   // A refresh takes up to 50% longer (G-SYNC on Flatline's window) ...
    double leftOutPerSecond = 0;   // ... or exactly twice as long, and the count doesn't say so (1.83 run).
    double realHz = 0;             // The display really runs at this rate (VRR at the game's own pace); 0: hz.
    double stallsPerSecond = 0;    // Flatline's thread doesn't run for `stallMs` (the PC is busy).
    double stallMs = 0;
    int picturesPerRefresh = 1;    // More: the display doesn't hold the presenter (1.63).
    // What the numbers do.
    double noisePerSecond = 0;     // A time stamp is late by up to 40% of a refresh.
    bool noNumbers = false;        // The display reports none (while the faults last).
    int lateNumbers = 0;           // They come this many refreshes late.
    // Design variants, for comparison.
    bool guard = true;             // False: strobes from the start and never stops.
    bool ease = true;              // Into the strobing and out of it by core::StrobeEase; false: at once.
    bool standby = false;          // A steady picture goes out right after each refresh and waits for the next, unless the real one replaces it.
};

struct Result {
    int proofs = 0, failures = 0;
    bool strobingAtEnd = false, gaveUp = false;
    double strobeSeconds = 0;      // Time spent strobing.
    double firstStrobe = -1;       // Seconds.
    int blinks = 0;                // Blinks on the screen (more than 10% off), at most one each 100 ms.
    double blinksPerSecondMax = 0; // Most in any one second.
    double worst = 0;              // Largest change in light (1: twice as bright, or black).
    int longestAfterFault = 0;     // Most refreshes from one that went wrong to the steady picture.
    core::StrobeFault last = core::StrobeFault::None;
};

inline Result Run(const Scenario& sc) {
    Result out;
    Rng rng(sc.seed);
    const double nominal = kSecond / sc.hz;
    core::StrobeGuard guard;
    guard.Reset(kSecond);
    core::RefreshClock clock;
    clock.Reset(nominal);

    // A picture: its light (1: fully lit), and whether it belongs to the strobing.
    struct Picture { double level = 0.5; bool strobe = false; };
    const Picture Steady{0.5, false};
    core::StrobeEase ease;
    int cycle = 0;                 // The next picture's place in its cycle.
    std::vector<core::DisplayLook> history;   // One per refresh, for lateNumbers.

    // The light on the screen, as (end time, light so far), for the 50 ms window.
    struct Mark { double time, sum; };
    std::vector<Mark> light{{0, 0}};
    size_t tail = 0;
    const double window = std::round(0.05 * sc.hz / sc.ratio) * sc.ratio * nominal;
    double lastBlink = -1e18;
    std::vector<double> blinkTimes;

    Picture onScreen = Steady, next = Steady, late = Steady;
    bool haveNext = false, haveLate = false, nextStandby = false;
    uint32_t id = 1, shownId = 0, nextId = 0, lateId = 0, refresh = 0, shownRefresh = 0;
    bool strobing = false;
    int afterFault = -1;
    double time = 0, busyUntil = -1;

    while (time < sc.seconds * kSecond) {
        const double s = time / kSecond;
        const bool bad = s >= sc.from && s < sc.until;
        const double real = bad && sc.realHz > 0 ? kSecond / sc.realHz : nominal;
        auto chance = [&](double perSecond) { return bad && rng.Chance(perSecond * real / kSecond); };

        // This refresh starts: which picture goes up.
        ++refresh;
        const bool slip = chance(sc.slipsPerSecond);
        bool wrong = slip || (bad && sc.picturesPerRefresh > 1);
        if (slip && haveNext) {
            if (!sc.slipLosesOne) { late = next; lateId = nextId; haveLate = true; }
            haveNext = false;
        } else if (haveLate) {
            // One refresh behind from here on until a picture is lost; the queue catches up at once.
            onScreen = late; shownId = lateId; shownRefresh = refresh; haveLate = false;
        } else if (haveNext) {
            onScreen = next; shownId = nextId; shownRefresh = refresh; haveNext = false;
        } else {
            wrong = true;
            if (nextStandby) onScreen = Steady;   // The one that waited behind: the thread didn't come in time.
        }
        double lasts = real;
        if (chance(sc.stretchPerSecond)) { lasts *= 1.1 + 0.4 * rng.Uniform(); wrong = true; }
        if (chance(sc.leftOutPerSecond)) { lasts *= 2; wrong = true; }   // The count goes up by one all the same: only the clock tells.
        if (!onScreen.strobe) afterFault = -1;
        else if (afterFault >= 0 || wrong) out.longestAfterFault = std::max(out.longestAfterFault, ++afterFault);

        // Its light.
        light.push_back({time + lasts, light.back().sum + onScreen.level * lasts});
        if (light.back().time > window) {
            const double at = light.back().time - window;
            while (tail + 1 < light.size() && light[tail + 1].time <= at) ++tail;
            const Mark &a = light[tail], &b = light[tail + 1];
            const double sum = light.back().sum - (a.sum + (b.sum - a.sum) * (at - a.time) / (b.time - a.time));
            const double off = std::fabs(sum / window / 0.5 - 1.0);
            if (off > 0.10 + 1e-9) {
                out.worst = std::max(out.worst, off);
                if (time - lastBlink > 0.1 * kSecond) { ++out.blinks; blinkTimes.push_back(time); lastBlink = time; }
            }
        }
        if (onScreen.strobe) { out.strobeSeconds += lasts / kSecond; if (out.firstStrobe < 0) out.firstStrobe = s; }

        // The numbers for this refresh.
        core::DisplayLook look;
        look.timed = !(bad && sc.noNumbers);
        look.shownPicture = shownId;
        look.shownRefresh = shownRefresh;
        look.syncRefresh = refresh;
        look.syncTime = time + (chance(sc.noisePerSecond) ? 0.4 * rng.Uniform() * real : 0.0);
        history.push_back(look);

        // The presenter's turn, just before the next refresh.
        // The steady picture in waiting goes out at the refresh's start, so a stall
        // in the last part (from the hand-over to the next refresh) comes before it.
        const double turn = time + lasts * kHandOver;
        const bool idle = time >= busyUntil;
        if (idle && chance(sc.stallsPerSecond)) busyUntil = time + rng.Uniform() * lasts + sc.stallMs * kSecond / 1000.0;
        time += lasts;
        nextStandby = sc.standby && idle;
        if (turn < busyUntil && turn > busyUntil - sc.stallMs * kSecond / 1000.0) continue;
        nextStandby = false;
        if (static_cast<int>(history.size()) > sc.lateNumbers) {
            core::DisplayLook seen = history[history.size() - 1 - static_cast<size_t>(sc.lateNumbers)];
            seen.now = turn;
            if (seen.timed) clock.Observe(seen.syncRefresh, seen.syncTime);
            guard.Look(seen, clock.period);
        }
        const bool may = !sc.guard || guard.MayStrobe();
        if (may && !strobing) cycle = 0;
        strobing = may;
        ease.Next(strobing, cycle == 0, sc.ratio, 1.0 / sc.hz, true);
        const double depth = !strobing ? 0 : sc.ease ? ease.depth : 1.0;
        const Picture lit{0.5 * (1 + depth * (sc.ratio - 1)), true}, dark{0.5 * (1 - depth), true};
        next = !strobing ? Picture{sc.ease ? 0.5 * ease.level : 0.5, false} : cycle == 0 ? lit : dark;
        cycle = strobing ? (cycle + 1) % sc.ratio : 0;
        id += static_cast<uint32_t>(bad ? std::max(1, sc.picturesPerRefresh) : 1);
        nextId = id;
        haveNext = true;
        // Not held: many pictures went out, and which of them the refresh catches is chance.
        if (strobing && bad && sc.picturesPerRefresh > 1) next = rng.Chance(0.5) ? lit : dark;
    }
    for (size_t i = 0; i < blinkTimes.size(); ++i) {
        size_t n = i;
        while (n < blinkTimes.size() && blinkTimes[n] < blinkTimes[i] + kSecond) ++n;
        out.blinksPerSecondMax = std::max(out.blinksPerSecondMax, static_cast<double>(n - i));
    }
    out.proofs = static_cast<int>(guard.proofs);
    out.failures = guard.failures;
    out.gaveUp = guard.GaveUp();
    out.strobingAtEnd = strobing;
    out.last = guard.last;
    return out;
}

} // namespace strobesim
