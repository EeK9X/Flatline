// Motion clarity's safety check (core::StrobeGuard): the class on its own, and
// inside a simulation of displays that go wrong the ways real PCs did
// (strobe_sim.h). What the screen shows is judged, not what the guard believes.
#include "check.h"

#include "core/strobe_guard.h"
#include "strobe_sim.h"

using namespace spikebuster::core;
using strobesim::Result;
using strobesim::Run;
using strobesim::Scenario;

namespace {

constexpr int kSeeds = 5;

Scenario Hour() {
    Scenario s;
    s.seconds = 3600;
    return s;
}

// Checks every seed of a scenario.
template <class F>
void Each(Scenario s, F&& check) {
    for (int i = 1; i <= kSeeds; ++i) {
        s.seed = static_cast<uint64_t>(i);
        check(Run(s));
    }
}

// The display a perfect one would be, refresh by refresh, for the class on its own.
struct Display {
    StrobeGuard guard;
    DisplayLook look;
    double period = 1.0 / 120;
    Display() {
        guard.Reset(1.0);
        look.timed = true;
    }
    void Next(int pictures = 1, int refreshes = 1, double lasts = 1.0) {
        look.syncRefresh += static_cast<uint32_t>(refreshes);
        look.syncTime += lasts * period;
        look.now = look.syncTime + 0.5 * period;
        if (pictures) {
            look.shownPicture += static_cast<uint32_t>(pictures);
            look.shownRefresh = look.syncRefresh;
        }
        guard.Look(look, period);
    }
    void Clean(double seconds) {
        for (int i = 0; i < static_cast<int>(seconds * 120); ++i) Next();
    }
};

} // namespace

TEST(StrobeProofTakesTwoCleanMinutesFirst) {
    Display d;
    d.Clean(StrobeGuard::kProofSeconds[0] - 1);
    CHECK(!d.guard.MayStrobe());
    CHECK(d.guard.State() == StrobeProof::Checking);
    d.Clean(2);
    CHECK(d.guard.MayStrobe());
    CHECK(d.guard.proofs == 1);
    CHECK(d.guard.faults == 0);
}

TEST(StrobeProofEndsAtTheFirstMissWhateverItIs) {
    struct Miss { int pictures, refreshes; double lasts; StrobeFault what; };
    for (const Miss& m : {Miss{0, 1, 1, StrobeFault::Repeat}, Miss{1, 2, 2, StrobeFault::Repeat}, Miss{2, 1, 1, StrobeFault::Lost},
                          Miss{1, 1, 2, StrobeFault::Period}, Miss{0, 5, 5, StrobeFault::Stalled}}) {
        Display d;
        d.Clean(121);
        CHECK(d.guard.MayStrobe());
        d.Next(m.pictures, m.refreshes, m.lasts);
        CHECK(!d.guard.MayStrobe());
        CHECK(d.guard.failures == 1);
        CHECK(d.guard.last == m.what);
    }
}

TEST(StrobeProofSeesARepeatThatALostPictureHides) {
    // The display's count adds up again (two pictures, two refreshes), as in the 1.84 run on a real PC.
    Display d;
    d.Clean(121);
    d.Next(0);
    d.Next(2);
    CHECK(!d.guard.MayStrobe());
    CHECK(d.guard.last == StrobeFault::Repeat || d.guard.last == StrobeFault::Lost);
}

TEST(StrobeProofTellsALateTimeStampFromALongRefresh) {
    Display d;
    d.Clean(121);
    d.Next(1, 1, 1.3);
    d.Next(1, 1, 0.7);   // Made up for: only the time stamp was late.
    CHECK(d.guard.MayStrobe());
    d.Next(1, 1, 1.3);
    d.Next();            // Not made up for: the refresh really took longer.
    CHECK(!d.guard.MayStrobe());
    CHECK(d.guard.last == StrobeFault::Period);
}

TEST(StrobeProofTakesLongerAfterEachMissAndEndsWithTheThird) {
    Display d;
    for (int i = 0; i < StrobeGuard::kMaxFailures; ++i) {
        d.Clean(StrobeGuard::kProofSeconds[i] - 1);
        CHECK(!d.guard.MayStrobe());
        d.Clean(2);
        CHECK(d.guard.MayStrobe());
        d.Next(0);
        CHECK(!d.guard.MayStrobe());
    }
    CHECK(d.guard.GaveUp());
    d.Clean(3600);
    CHECK(!d.guard.MayStrobe());
    CHECK(d.guard.State() == StrobeProof::GaveUp);
}

TEST(StrobeProofStartsOverWhenTheWindowWasHidden) {
    Display d;
    d.Clean(121);
    d.guard.Restart();
    CHECK(!d.guard.MayStrobe());
    CHECK(d.guard.failures == 0);   // Nothing strobed across it.
    d.look.shownPicture = 0;        // A new swap chain counts from zero.
    d.look.shownRefresh = d.look.syncRefresh = 0;
    d.Clean(121);
    CHECK(d.guard.MayStrobe());
    CHECK(d.guard.faults == 0);
}

TEST(NoTimingMeansNoStrobing) {
    Display d;
    for (int i = 0; i < 120 * 600; ++i) {
        d.look.timed = false;
        d.look.now += d.period;
        d.guard.Look(d.look, d.period);
    }
    CHECK(!d.guard.MayStrobe());
    CHECK(d.guard.proofs == 0);
    CHECK(d.guard.last == StrobeFault::NoTiming);
}

TEST(SimGoodDisplayStrobesForAnHourWithoutABlink) {
    for (double hz : {120.0, 144.0, 165.0, 240.0}) {
        Scenario s = Hour();
        s.hz = hz;
        s.noisePerSecond = 0.02;   // A late time stamp now and then is no reason to stop.
        const Result r = Run(s);
        CHECK(r.proofs >= 1);
        CHECK(r.failures == 0);
        CHECK(r.strobingAtEnd);
        CHECK(r.blinks == 0);      // Not at the start either: it goes in by half a step.
        CHECK(r.firstStrobe >= StrobeGuard::kProofSeconds[0]);
    }
}

TEST(SimDisplaysSeenOnRealPcsNeverStrobe) {
    Scenario notHeld = Hour();     // 1.63: about 50 pictures per refresh, violent flicker.
    notHeld.picturesPerRefresh = 50;
    Scenario gsync = Hour();       // 1.76: the count was perfect, the refreshes were 7 to 21 ms long.
    gsync.stretchPerSecond = 100;
    Scenario leftOut = Hour();     // 1.83: long refreshes and refreshes left out, 3 slips in 498 s.
    leftOut.stretchPerSecond = 3276.0 / 498;
    leftOut.leftOutPerSecond = 1581.0 / 498;
    leftOut.slipsPerSecond = 3.0 / 498;
    Scenario overlay = Hour();     // 1.84 with the overlay on: about 4 slips a second.
    overlay.slipsPerSecond = 2034.0 / 481;
    Scenario slow = Hour();        // VRR following a 60 fps game: steady, but half the rate, so 30 flashes a second.
    slow.realHz = 60;
    Scenario blind = Hour();
    blind.noNumbers = true;
    for (const Scenario& s : {notHeld, gsync, leftOut, overlay, slow, blind}) {
        Each(s, [](const Result& r) {
            CHECK(r.proofs == 0);
            CHECK(r.strobeSeconds == 0);
            CHECK(r.blinks == 0);
        });
        // The same display would have blinked without the check (the blind one is fine by itself).
        if (s.noNumbers) continue;
        Scenario free = s;
        free.guard = false;
        free.seconds = 60;
        CHECK(Run(free).blinks > 20);
    }
}

TEST(SimDisplayThatGoesWrongLaterIsStoppedAfterOneBlink) {
    Scenario base;
    base.seconds = 400;
    base.from = 200;               // Strobing since 120 s.
    std::vector<Scenario> all(5, base);
    all[0].stretchPerSecond = 20;                                  // G-SYNC comes on.
    all[1].slipsPerSecond = 5;                                     // An overlay opens.
    all[2].picturesPerRefresh = 50;                                // The display stops holding pictures.
    all[3].noNumbers = true; all[3].slipsPerSecond = 5;            // The numbers stop, and it slips.
    all[4].leftOutPerSecond = 2;                                   // Refreshes left out that the count doesn't show.
    for (const Scenario& s : all) {
        Each(s, [](const Result& r) {
            CHECK(r.proofs == 1);
            CHECK(r.failures == 1);
            CHECK(!r.strobingAtEnd);
            CHECK(r.blinks <= 1);
            CHECK(r.longestAfterFault <= 3);
        });
    }
}

TEST(SimDisplayThatKeepsSlippingBlinksThreeTimesAGameAtMost) {
    for (double perHour : {1.0, 4.0, 18.0, 60.0, 500.0}) {
        Scenario s = Hour();
        s.slipsPerSecond = perHour / 3600;
        for (bool loses : {true, false}) {
            s.slipLosesOne = loses;
            Each(s, [](const Result& r) {
                CHECK(r.failures <= StrobeGuard::kMaxFailures);
                CHECK(r.blinks <= StrobeGuard::kMaxFailures);
                CHECK(r.blinksPerSecondMax <= 1);   // WCAG 2 allows three flashes in one second.
                CHECK(r.gaveUp == (r.failures == StrobeGuard::kMaxFailures));
            });
        }
    }
}

TEST(SimLateNumbersDelayTheStopByAsMuch) {
    for (int late : {1, 2, 4}) {
        Scenario s;
        s.seconds = 400;
        s.from = 200;
        s.slipsPerSecond = 5;
        s.lateNumbers = late;
        Each(s, [&](const Result& r) {
            CHECK(r.failures == 1);
            CHECK(r.blinks <= 1);
            CHECK(r.longestAfterFault <= late + 2);
        });
    }
}

TEST(SimSteadyPictureInWaitingCoversMostFreezes) {
    // Half a second without Flatline's thread while strobing. Without the steady picture in
    // waiting, a black or a fully lit one stays up; with it, only when the freeze starts
    // in the short time from a picture's hand-over to its refresh.
    Scenario s;
    s.seconds = 140;
    s.from = 130;
    s.stallsPerSecond = 2;
    s.stallMs = 500;
    int bare = 0, covered = 0, froze = 0;
    for (int i = 1; i <= 200; ++i) {
        s.seed = static_cast<uint64_t>(i);
        s.standby = false;
        const Result without = Run(s);
        s.standby = true;
        const Result with = Run(s);
        froze += with.failures;
        bare += without.worst > 0.25;
        covered += with.worst > 0.25;
        CHECK(with.failures <= 1);
        CHECK(!with.strobingAtEnd || with.failures == 0);
    }
    CHECK(froze >= 195);
    CHECK(bare >= 195);
    CHECK(covered <= 60);   // About a fifth (1 - kHandOver).
    CHECK(covered >= 20);   // Not none: the docs say so too.
}
