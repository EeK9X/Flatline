#include "check.h"

#include "core/windows_hdr.h"

using namespace spikebuster::core;

namespace {

// A display that does what the keeper asks, checked once a second as the app does.
struct Run {
    HdrKeeper keeper;
    HdrKeepFacts facts;
    bool refuses = false;
    int turnedOn = 0, turnedOff = 0;
    Run() { facts.known = facts.supported = true; }
    void Seconds(int count) {
        for (int i = 0; i < count; ++i, facts.nowMs += 1000) {
            const auto step = keeper.Next(facts);
            if (step == HdrStep::None) continue;
            const bool ok = step == HdrStep::Release || !refuses;
            if (ok && step == HdrStep::TurnOn) { facts.on = true; ++turnedOn; }
            if (ok && step == HdrStep::TurnOff) { facts.on = false; ++turnedOff; }
            keeper.Done(step, ok);
        }
    }
    void Game(uint32_t process) { facts.game = process; facts.ready = process != 0; }
};

} // namespace

TEST(WindowsHdrIsOnWhileAGameMadeHdrRuns) {
    Run run;
    run.Seconds(5);
    CHECK(!run.facts.on);
    run.Game(7);
    run.Seconds(1);
    CHECK(run.facts.on && run.keeper.Ours());
    run.Seconds(60);
    run.Game(0);
    run.Seconds(2);
    CHECK(run.facts.on);   // It may be restarting itself.
    run.Seconds(3);
    CHECK(!run.facts.on && !run.keeper.Ours());
    run.Seconds(60);
    CHECK_EQ(run.turnedOn, 1);
    CHECK_EQ(run.turnedOff, 1);
}

TEST(WindowsHdrThatWasOnBeforeTheGameStaysOn) {
    Run run;
    run.facts.on = true;
    run.Game(7);
    run.Seconds(60);
    run.Game(0);
    run.Seconds(60);
    CHECK(run.facts.on && !run.keeper.Ours());
    CHECK_EQ(run.turnedOn + run.turnedOff, 0);
}

TEST(WindowsHdrStaysOffForAGameThatIsNotReady) {
    Run run;
    run.Game(7);
    run.facts.ready = false;   // Already running when the setting was turned on, or it can't be made HDR.
    run.Seconds(30);
    CHECK(!run.facts.on);
    run.facts.ready = true;    // It drew its first picture.
    run.Seconds(1);
    CHECK(run.facts.on);
}

TEST(WindowsHdrTurnedOffByTheUserStaysOff) {
    Run run;
    run.Game(7);
    run.Seconds(20);
    run.facts.on = false;   // In Windows.
    run.Seconds(60);
    CHECK(!run.facts.on && !run.keeper.Ours());
    CHECK_EQ(run.turnedOn, 1);
    run.facts.on = true;    // And on again: now it is the user's.
    run.Seconds(5);
    run.Game(0);
    run.Seconds(30);
    CHECK(run.facts.on);
    run.facts.on = false;
    run.Game(8);            // The next start is a new one.
    run.Seconds(1);
    CHECK_EQ(run.turnedOn, 2);
}

TEST(WindowsHdrClickedOnDuringTheGameGoesOffWithIt) {
    Run run;
    run.Game(7);
    run.facts.ready = false;
    run.Seconds(5);
    run.facts.on = true;
    run.keeper.Clicked(true, 7);
    run.Seconds(5);
    CHECK(run.keeper.Ours());
    run.Game(0);
    run.Seconds(10);
    CHECK(!run.facts.on);
    // Clicked with no game running: it is the user's.
    run.facts.on = true;
    run.keeper.Clicked(true, 0);
    run.Game(8);
    run.Seconds(5);
    run.Game(0);
    run.Seconds(10);
    CHECK(run.facts.on);
    // Off by a click during the game: not on again by itself.
    run.facts.on = false;
    run.Game(9);
    run.Seconds(5);
    run.facts.on = false;
    run.keeper.Clicked(false, 9);
    run.Seconds(30);
    CHECK(!run.facts.on);
}

TEST(WindowsHdrLeftOnByACrashGoesOffAtTheNextStart) {
    Run run;
    run.facts.on = true;
    run.keeper.Restore(true);
    run.Seconds(10);
    CHECK(!run.facts.on && !run.keeper.Ours());
    // The game outlived Flatline: HDR stays until it closes.
    Run still;
    still.facts.on = true;
    still.keeper.Restore(true);
    still.Game(7);
    still.Seconds(30);
    CHECK(still.facts.on);
    still.Game(0);
    still.Seconds(10);
    CHECK(!still.facts.on);
    // Someone turned it off in between.
    Run gone;
    gone.keeper.Restore(true);
    gone.Seconds(1);
    CHECK(!gone.keeper.Ours());
}

TEST(WindowsHdrTriesAgainWhenWindowsRefuses) {
    Run run;
    run.Game(7);
    run.refuses = true;
    run.Seconds(30);
    CHECK(!run.keeper.Ours());   // Not asked over and over while the game runs.
    run.refuses = false;
    run.Game(8);
    run.Seconds(5);
    run.Game(0);
    run.refuses = true;
    run.Seconds(10);
    CHECK(run.facts.on && run.keeper.Ours());
    run.refuses = false;
    run.Seconds(5);
    CHECK(!run.facts.on);
}

TEST(WindowsHdrGoesOffWhenFlatlineClosesRightAfterTurningItOn) {
    HdrKeeper keeper;
    HdrKeepFacts facts;
    facts.game = 7;
    facts.ready = facts.known = facts.supported = true;
    facts.nowMs = 5000;
    keeper.Done(keeper.Next(facts), true);
    CHECK(keeper.Closing(true, false, 6000) == HdrStep::TurnOff);     // The display is still switching.
    CHECK(keeper.Closing(false, false, 60000) == HdrStep::TurnOff);   // It couldn't be read.
    CHECK(keeper.Closing(true, true, 60000) == HdrStep::TurnOff);
    CHECK(keeper.Closing(true, false, 60000) == HdrStep::Release);    // Someone else turned it off.
}
