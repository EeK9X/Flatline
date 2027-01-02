// The Motion tab's list of games and the words around it (core/motion_list.h, 2.25).
#include "check.h"

#include "core/motion_list.h"

using namespace spikebuster::core;

namespace {

GameRules Games() {
    GameRules rules;
    const auto add = [&](const wchar_t* exe, int mode, int kept, int added, int played, const wchar_t* name = L"") {
        GameRule r;
        r.motionMode = mode; r.motionKept = kept; r.motionAdded = added; r.lastPlayed = played; r.name = name;
        rules.Set(exe, r);
    };
    add(L"zeta.exe", 2, 2, 100, 400, L"Zeta.exe");
    add(L"alpha.exe", 0, 4, 300, 200);
    add(L"mid.exe", 1, 1, 200, 300);
    add(L"never.exe", 0, 0, 0, 500);   // Motion clarity was never on here.
    return rules;
}

std::wstring Names(const std::vector<MotionListGame>& games) {
    std::wstring text;
    for (const auto& game : games) text += (text.empty() ? L"" : L" ") + game.name + (game.on ? L"+" : L"-");
    return text;
}

} // namespace

TEST(MotionListHoldsEveryGameThatUsedItInTheChosenOrder) {
    const auto rules = Games();
    CHECK(Names(MotionGameList(rules, L"", MotionSort::LastPlayed, MotionShow::All)) == L"Zeta.exe+ mid.exe+ alpha.exe-");
    CHECK(Names(MotionGameList(rules, L"", MotionSort::Name, MotionShow::All)) == L"alpha.exe- mid.exe+ Zeta.exe+");
    CHECK(Names(MotionGameList(rules, L"", MotionSort::Added, MotionShow::All)) == L"alpha.exe- mid.exe+ Zeta.exe+");
    CHECK(Names(MotionGameList(rules, L"", MotionSort::Name, MotionShow::On)) == L"mid.exe+ Zeta.exe+");
    CHECK(Names(MotionGameList(rules, L"", MotionSort::Name, MotionShow::Off)) == L"alpha.exe-");
    // The game on top of the tab isn't listed a second time (EeK).
    CHECK(Names(MotionGameList(rules, L"ZETA.exe", MotionSort::Name, MotionShow::All)) == L"alpha.exe- mid.exe+");
    // A game that is off shows the mode it had.
    CHECK(MotionGameList(rules, L"", MotionSort::Name, MotionShow::Off)[0].mode == 4);
}

TEST(MotionListBoxNamesItsOrderAndFilter) {
    CHECK(MotionListText(MotionSort::LastPlayed, MotionShow::All) == L"Sort by: Last played");
    CHECK(MotionListText(MotionSort::LastPlayed, MotionShow::On) == L"Sort by: Last played \u00B7 Show: On");
    CHECK(MotionListText(MotionSort::Name, MotionShow::All) == L"Sort by: A to Z");
}

TEST(AGameKeepsItsMotionModeWhileItIsOff) {
    GameRule r;
    SetMotionModeIn(r, 0, 10);
    CHECK(r.motionKept == 0 && r.motionAdded == 0);   // Never on: nothing to remember.
    SetMotionModeIn(r, 2, 20);
    CHECK(r.motionMode == 2 && r.motionKept == 2 && r.motionAdded == 20);
    SetMotionModeIn(r, 0, 30);
    CHECK(r.motionMode == 0 && r.motionKept == 2);
    SetMotionModeIn(r, 1, 40);
    CHECK(r.motionMode == 1 && r.motionKept == 1 && r.motionAdded == 20);   // Added once.
}

TEST(GamesStayOffWhereMotionClarityWasOffForAllGames) {
    // Before 2.25 one switch covered every game. With it off, no game may start flickering after the update.
    auto rules = Games();
    CHECK(AnyMotionOn(rules));
    CHECK(!MotionOffWhereItWas(rules, false));   // It was on: every game keeps its own.
    CHECK(MotionOffWhereItWas(rules, true));
    CHECK(!AnyMotionOn(rules));
    CHECK(rules.Get(L"zeta.exe").motionKept == 2 && rules.Get(L"mid.exe").motionKept == 1 && rules.Get(L"alpha.exe").motionKept == 4);
    CHECK(!MotionOffWhereItWas(rules, true));   // Once.
}

TEST(TheOldPulsarStyleModeLeavesTheGamesList) {
    // No longer offered: the list would show a game as on in which nothing runs.
    GameRules rules;
    GameRule rule;
    rule.motionMode = static_cast<int>(MotionMode::Pulsar);
    rules.Set(L"old.exe", rule);
    CHECK(MotionOffWhereItWas(rules, false));
    CHECK(!AnyMotionOn(rules) && MotionGameList(rules, L"", MotionSort::Name, MotionShow::All).empty());
    rules.Set(L"old.exe", rule);
    CHECK(MotionOffWhereItWas(rules, true) && rules.Get(L"old.exe").motionKept == 0);
}

TEST(MotionStatusLineAndItsTooltip) {
    CHECK(MotionRunningText(MotionMode::CrtBeam, 60000, 2, 120, false, 60) == L"60 fps, 2 refreshes each at 120 Hz");
    CHECK(MotionRunningText(MotionMode::Steady, 0, 0, 120, false, 59.8) == L"A new picture on every refresh, from the game's 60 fps at 120 Hz");
    CHECK(MotionGsyncShort(true, true, true) == L"G-SYNC off" && MotionGsyncShort(true, true, false) == L"G-SYNC on");
    CHECK(MotionGsyncShort(false, true, true).empty() && MotionGsyncShort(true, false, true).empty());   // No NVIDIA card, or nothing on.
    // 1.84 (EeK): motion clarity says what it changes, and what the player has to do.
    CHECK(MotionGsyncAction(true, true, true, false, 0) == L"Restart the game to finish turning G-SYNC off.");
    CHECK(MotionGsyncAction(true, true, true, false, 4).empty());
    CHECK(MotionGsyncAction(true, false, false, false, 4) == L"Restart the game to get G-SYNC back.");
    CHECK(MotionGsyncAction(true, true, false, true, 0).empty());   // It can't run here, so G-SYNC stays.
    CHECK(MotionGsyncAction(true, true, false, false, 0).find(L"G-SYNC is still on") == 0);
    CHECK(MotionGsyncAction(false, true, false, false, -1).empty());
    CHECK(MotionGsyncTip(true, true, true, true, false) == L"G-SYNC comes back when you turn Motion clarity off.");
    CHECK(MotionGsyncTip(true, true, true, false, false).find(L"Flicker fix") != std::wstring::npos);   // The user's own choice.
    CHECK(MotionGsyncTip(true, true, false, false, true) == L"Flatline leaves G-SYNC on in this game.");
}
