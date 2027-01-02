// Motion clarity's safety check (core::StrobeGuard): the class on its own, and
// inside a simulation of displays that go wrong the ways real PCs did
// (strobe_sim.h). What the screen shows is judged, not what the guard believes.
#include "check.h"

#include "core/strobe_guard.h"
#include "strobe_sim.h"

#include <cmath>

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

TEST(StrobeProofTakesFifteenCleanSecondsFirst) {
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
        d.Clean(StrobeGuard::kProofSeconds[0] + 1);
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
    d.Clean(StrobeGuard::kProofSeconds[0] + 1);
    d.Next(0);
    d.Next(2);
    CHECK(!d.guard.MayStrobe());
    CHECK(d.guard.last == StrobeFault::Repeat || d.guard.last == StrobeFault::Lost);
}

TEST(StrobeProofTellsALateTimeStampFromALongRefresh) {
    Display d;
    d.Clean(StrobeGuard::kProofSeconds[0] + 1);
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
    d.Clean(StrobeGuard::kProofSeconds[0] + 1);
    d.guard.Restart();
    CHECK(!d.guard.MayStrobe());
    CHECK(d.guard.failures == 0);   // Nothing strobed across it.
    d.look.shownPicture = 0;        // A new swap chain counts from zero.
    d.look.shownRefresh = d.look.syncRefresh = 0;
    d.Clean(StrobeGuard::kProofSeconds[0] + 1);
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
        CHECK(r.blinks == 0);      // Not at the start either (core::StrobeEase).
        CHECK(r.firstStrobe >= StrobeGuard::kProofSeconds[0]);
    }
}

TEST(StrobingGrowsFromTheSteadyPictureOverASecond) {
    for (int ratio : {2, 3, 4}) {
        StrobeEase e;
        double before = 0;
        const int cycles = 60;   // 60 game frames a second.
        for (int c = 0; c < cycles + 5; ++c) {
            double light = 0;
            for (int i = 0; i < ratio; ++i) {
                e.Next(true, i == 0, ratio, 1.0 / (60 * ratio), true);
                light += i == 0 ? 1 + e.depth * (ratio - 1) : 1 - e.depth;
            }
            CHECK(std::fabs(light - ratio) < 1e-9);   // Every cycle as bright as the steady picture.
            CHECK(e.depth >= before && e.depth - before < 0.02);
            before = e.depth;
        }
        CHECK(e.depth == 1.0);
    }
}

TEST(StrobingStopsWithTheNextPictureAndMakesUpForItsLight) {
    // After the lit picture the next one is darker, after the black one brighter; then plain steady.
    for (bool afterLit : {true, false}) {
        StrobeEase e;
        for (int i = 0; i < 480; ++i) e.Next(true, i % 2 == 0, 2, 1.0 / 120, true);
        if (afterLit) e.Next(true, true, 2, 1.0 / 120, true);
        e.Next(false, false, 2, 1.0 / 120, true);
        CHECK(e.depth == 0);
        CHECK(std::fabs(e.level - (afterLit ? 0.5 : 1.5)) < 1e-9);
        e.Next(false, false, 2, 1.0 / 120, true);
        CHECK(std::fabs(e.level - 1) < 1e-9);
    }
    StrobeEase scan;   // A rolling scan lights every part of the screen in turn: nothing to make up for.
    for (int i = 0; i < 481; ++i) scan.Next(true, i % 2 == 0, 2, 1.0 / 120, false);
    scan.Next(false, false, 2, 1.0 / 120, false);
    CHECK(scan.level == 1);
}

TEST(SimStartNeverBlinksAndTheStopIsHalfAsHard) {
    // 60 fps at 120 to 240 Hz: the proof is reached, then the numbers stop (nothing else goes wrong).
    for (int ratio : {2, 3, 4}) {
        Scenario s;
        s.hz = 60.0 * ratio;
        s.ratio = ratio;
        s.seconds = 200;
        s.from = 160;
        s.noNumbers = true;
        const Result gentle = Run(s);
        CHECK(gentle.proofs == 1);
        CHECK(!gentle.strobingAtEnd);
        CHECK(gentle.worst < 0.13);
        if (ratio == 2) CHECK(gentle.blinks == 0);   // The start never blinks; the stop alone reaches 11 to 13% at 180 and 240 Hz.
        s.ease = false;
        const Result hard = Run(s);
        CHECK(hard.blinks >= 2);   // One going in, one coming out.
        CHECK(hard.worst > 0.15);
        CHECK(gentle.worst < 0.6 * hard.worst);
    }
}

TEST(ThePictureStaysAsBrightAsTheGameUntilTheProofStands) {
    // 1.98: as the presenter runs them: the guard's word, then core::StrobeSwitch. Black frames at 144 Hz: half the light.
    constexpr double hz = 144, gain = 0.5;
    StrobeGuard guard;
    guard.Reset(1);
    StrobeSwitch strobe;
    double at = 0, before = 1, provenAt = -1, strobesAt = -1, worstStep = 0;
    for (uint32_t picture = 1; at < 130; ++picture) {
        at = picture / hz;
        guard.Look({true, at, picture, picture, picture, at}, 1 / hz);
        const bool on = strobe.Next(guard.MayStrobe(), picture % 2 == 0, 1 / hz);
        if (guard.MayStrobe() && provenAt < 0) provenAt = at;
        const double light = strobe.SteadyGain(gain);   // Of a steady picture.
        if (provenAt < 0) { CHECK(!on); CHECK_EQ(light, 1.0); }
        if (on && strobesAt < 0) { strobesAt = at; CHECK(picture % 2 == 0); CHECK_EQ(light, gain); }   // At a cycle's start, no jump in brightness.
        worstStep = std::max(worstStep, before - light);
        before = light;
    }
    CHECK(provenAt >= StrobeGuard::kProofSeconds[0]);
    CHECK(strobesAt - provenAt > StrobeSwitch::kGlideSeconds - 0.05);
    CHECK(worstStep * hz * 0.05 < 0.03);   // Under 3% in 50 ms: a flash starts at 10%.
    // A miss: off with that picture, and the light comes back over the same two seconds.
    CHECK(strobe.On());
    CHECK(!strobe.Next(false, true, 1 / hz));
    CHECK(strobe.SteadyGain(gain) < 0.51);
    for (int i = 0; i < static_cast<int>(2 * hz) + 1; ++i) CHECK(!strobe.Next(false, true, 1 / hz));
    CHECK_EQ(strobe.SteadyGain(gain), 1.0);
    // The proof lost while the picture dims: it never strobes.
    StrobeSwitch early;
    for (int i = 0; i < static_cast<int>(hz); ++i) CHECK(!early.Next(true, true, 1 / hz));
    for (int i = 0; i < static_cast<int>(2 * hz); ++i) CHECK(!early.Next(false, true, 1 / hz));
    CHECK_EQ(early.SteadyGain(gain), 1.0);
}

TEST(StrobingStopsWhenFlatlineIsGone) {
    AppWatch app;
    uint32_t beat = 0;
    double now = 1000;
    for (int second = 0; second < 60; ++second, now += 1) CHECK(app.There(++beat, now));
    CHECK(app.There(beat, now + 8));    // Busy for a moment.
    CHECK(!app.There(beat, now + 9));   // Closed by force, or it crashed: ten seconds after its last sign.
    CHECK(app.There(beat + 1, now + 20));   // Started again.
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
                CHECK(r.gaveUp || r.failures < StrobeGuard::kMaxFailures);
            });
        }
    }
}

TEST(SimGsyncThatStillStretchesRefreshesBlinksThreeTimesAGameAtMost) {
    // 2.17: with a check of 15 seconds a display that stretches a refresh only now and then does get to strobe.
    for (double perMinute : {0.2, 1.0, 3.0, 10.0}) {
        for (bool leftOut : {false, true}) {
            Scenario s = Hour();
            (leftOut ? s.leftOutPerSecond : s.stretchPerSecond) = perMinute / 60;
            Each(s, [](const Result& r) {
                CHECK(r.blinks <= StrobeGuard::kMaxFailures);
                CHECK(r.blinksPerSecondMax <= 1);
                CHECK(r.longestAfterFault <= 3);   // 25 ms at 120 Hz.
                CHECK(r.gaveUp || r.failures < StrobeGuard::kMaxFailures);
            });
        }
    }
}

TEST(AfterAMissStrobingComesBackOnlyAfterALongerCheckAndTwiceAtMost) {
    Display d;
    int back = 0;
    d.Clean(StrobeGuard::kProofSeconds[0] + 1);
    for (int miss = 1; miss <= 10; ++miss) {
        d.Next(0);
        CHECK(!d.guard.MayStrobe());   // Stopped by the miss itself.
        d.Clean(miss == 1 ? 59 : 119);
        CHECK(!d.guard.MayStrobe());
        d.Clean(2);
        back += d.guard.MayStrobe();
    }
    CHECK(back == StrobeGuard::kMaxFailures - 1);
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

TEST(SteadyPicturesInWaitingStopWhereTheDisplayShowsThem) {
    StandbyCheck stuck;   // Every other refresh shows one: over within a third of a second at 120 Hz.
    int refreshes = 0;
    while (stuck.Works() && refreshes < 1000) {
        stuck.Sent();
        if (++refreshes % 2) stuck.Shown();
    }
    CHECK(refreshes <= 40);
    StandbyCheck busy;    // A PC that freezes for a moment every 5 seconds keeps them.
    for (int i = 0; i < 120 * 3600; ++i) {
        busy.Sent();
        if (i % 600 == 0) busy.Shown();
    }
    CHECK(busy.Works());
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

TEST(ACheckThatCantPassEndsInHalfAMinute) {
    // EeK's 2.16 report: 33 missed refreshes a second, "checking" for 508 seconds.
    Display d;
    int refreshes = 0;
    while (!d.guard.GaveUp() && refreshes < 120 * 60) d.Next(++refreshes % 3 ? 1 : 0);
    CHECK(d.guard.Hopeless());
    CHECK(d.guard.failures == 0);   // Nothing strobed.
    CHECK(refreshes <= 120 * (StrobeGuard::kSettleSeconds + StrobeGuard::kBadSeconds + 1));
    CHECK(d.guard.State() == StrobeProof::GaveUp);
    d.Clean(600);
    CHECK(!d.guard.MayStrobe());    // Off is off, until the user turns it on again.
    d.guard.TryAgain();
    CHECK(d.guard.State() == StrobeProof::Checking);
    d.Clean(StrobeGuard::kProofSeconds[0] + 1);
    CHECK(d.guard.MayStrobe());

    // One miss every 4 seconds: it could still settle, but the wait has an end. Looking away doesn't start it over.
    Display slow;
    double seconds = 0;
    while (!slow.guard.GaveUp() && seconds < 600) {
        slow.Clean(4);
        slow.Next(0);
        seconds += 4;
        if (static_cast<int>(seconds) % 20 == 0) slow.guard.Restart();
    }
    CHECK(seconds >= 145 && seconds <= 160);

    // No numbers from the display.
    Display blind;
    blind.look.timed = false;
    refreshes = 0;
    while (!blind.guard.GaveUp() && refreshes < 120 * 60) { ++refreshes; blind.look.now += blind.period; blind.guard.Look(blind.look, blind.period); }
    CHECK(blind.guard.last == StrobeFault::NoTiming);
    CHECK(refreshes <= 120 * (StrobeGuard::kSettleSeconds + StrobeGuard::kBlindSeconds + 1));
}

TEST(ADisplayThatSettlesAfterALoadingScreenStillGetsItsTurn) {
    Display d;
    for (int i = 0; i < 4 * 120; ++i) d.Next(i % 10 ? 1 : 0);   // Four rough seconds.
    d.Clean(3);
    for (int i = 0; i < 4 * 120; ++i) d.Next(i % 10 ? 1 : 0);
    d.Clean(StrobeGuard::kProofSeconds[0] + 1);
    CHECK(d.guard.MayStrobe());
}

TEST(MissesInTheFirstTwoMinutesDontEndTheCheck) {
    // EeK's 2.14 report: 111 missed refreshes, all in the game's first 2 minutes, then 715 seconds without one.
    for (uint32_t seed : {1u, 2u, 3u, 4u, 5u}) {
        Display d;
        for (int i = 0; i < 120 * 120; ++i) { seed = seed * 1664525u + 1013904223u; d.Next(seed / 4294967296.0 < 111.0 / (120 * 120) ? 0 : 1); }
        CHECK(!d.guard.GaveUp());
        d.Clean(StrobeGuard::kProofSeconds[0] + 1);
        CHECK(d.guard.MayStrobe());
    }
}

TEST(PickingAModeInARunningGameDoesntEndTheCheck) {
    // EeK, 2.17 to 2.23: the change itself makes the game and the display stumble, and the check gave up after 5 seconds of that.
    for (int rough : {6, 12, 20}) {
        Display d;
        for (int i = 0; i < rough * 120; ++i) d.Next(i % 4 ? 1 : 0);   // 30 misses a second.
        CHECK(!d.guard.GaveUp());
        CHECK(!d.guard.MayStrobe());
        d.Clean(StrobeGuard::kProofSeconds[0] - 1);
        CHECK(!d.guard.MayStrobe());    // The whole proof, from the last miss on.
        d.Clean(2);
        CHECK(d.guard.MayStrobe());
        // Another mode picked: it may all happen again.
        d.guard.TryAgain();
        for (int i = 0; i < rough * 120; ++i) d.Next(i % 4 ? 1 : 0);
        CHECK(!d.guard.GaveUp());
    }
}

TEST(ADisplayWithoutNumbersWhileItChangesItsRateGetsItsTurn) {
    Display d;
    d.look.timed = false;
    for (int i = 0; i < 12 * 120; ++i) { d.look.now += d.period; d.guard.Look(d.look, d.period); }
    CHECK(!d.guard.GaveUp());
    d.look.timed = true;
    d.look.syncTime = d.look.now;
    d.Clean(StrobeGuard::kProofSeconds[0] + 1);
    CHECK(d.guard.MayStrobe());
}

TEST(LeavingAndComingBackNeverUsesUpTheCheck) {
    Display d;
    for (int visit = 0; visit < 20; ++visit) {
        d.Clean(visit % 2 ? 10 : StrobeGuard::kProofSeconds[0] + 1);   // Every other visit is too short to pass.
        CHECK(!d.guard.GaveUp());
        CHECK(d.guard.MayStrobe() == (visit % 2 == 0));
        d.guard.Restart();
    }
}

TEST(MissesThatWereBlinksArentForgottenByTurningItOffAndOn) {
    Display d;
    for (int i = 0; i < StrobeGuard::kMaxFailures; ++i) {
        d.Clean(StrobeGuard::kProofSeconds[i] + 1);
        CHECK(d.guard.MayStrobe());
        d.Next(0);
        d.guard.TryAgain();
    }
    CHECK(d.guard.GaveUp());
    CHECK(!d.guard.Hopeless());
    d.Clean(600);
    CHECK(!d.guard.MayStrobe());
}

TEST(SimDisplaysSeenOnRealPcsAreGivenUpOn) {
    for (double slips : {33.0, 4.2}) {
        Scenario s;
        s.seconds = 62;
        s.slipsPerSecond = slips;
        Each(s, [](const Result& r) { CHECK(r.gaveUp); CHECK(r.failures == 0); });
    }
}
