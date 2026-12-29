// 1.88: settings of features that moved from Experimental to Stable (core/moved_settings.h).
#include "check.h"

#include "core/moved_settings.h"

using namespace spikebuster::core;

namespace {
std::map<std::wstring, std::wstring> From187() {
    return {{L"exp.presentmethod.on", L"1"}, {L"exp.driverpacing.on", L"1"}, {L"exp.ingamekeys.on", L"1"},
            {L"exp.ingamekeys.capup", L"Ctrl+Up"}, {L"exp.ingamekeys.pacing", L"none"}, {L"exp.motion.on", L"1"}};
}
}

TEST(MovedFeaturesKeepTheirSettings) {
    auto s = From187();
    MoveTestedSettings(s, false);
    const std::map<std::wstring, std::wstring> want{
        {L"driverpacing.on", L"1"}, {L"ingamekeys.on", L"1"},
        {L"ingamekeys.capup", L"Ctrl+Up"}, {L"ingamekeys.pacing", L"none"}, {L"exp.motion.on", L"1"}};
    CHECK(s == want);
    MoveTestedSettings(s, true);   // Moved once: the new names are never dropped.
    CHECK(s == want);
}

TEST(MovedFeaturesStayOffAfterGoingBackToStable) {
    auto s = From187();
    MoveTestedSettings(s, true);
    const std::map<std::wstring, std::wstring> want{
        {L"ingamekeys.capup", L"Ctrl+Up"}, {L"ingamekeys.pacing", L"none"}, {L"exp.motion.on", L"1"}};
    CHECK(s == want);
}

TEST(MovedFeaturesAreOffByDefaultAndTheNewNameWins) {
    std::map<std::wstring, std::wstring> s;
    MoveTestedSettings(s, false);
    CHECK(s.empty());
    s = {{L"exp.ingamekeys.capup", L"Ctrl+Up"}, {L"ingamekeys.capup", L"Alt+U"}};
    MoveTestedSettings(s, false);
    CHECK(s.size() == 1 && s[L"ingamekeys.capup"] == L"Alt+U");
    CHECK(IsMovedSetting(L"driverpacing.on") && IsMovedSetting(L"ingamekeys.captoggle"));
    CHECK(!IsMovedSetting(L"exp.driverpacing.on") && !IsMovedSetting(L"hotkey"));
}

// 2.11: the driver pacing switch for every game became a choice per game.
TEST(DriverPacingSwitchMovesToTheGamesOnLowLatency) {
    GameRules rules;
    GameRule rule;
    for (const auto& [exe, pacing] : std::map<std::wstring, int>{{L"low.exe", 1}, {L"smooth.exe", 0}, {L"default.exe", -1}}) {
        rule.pacing = pacing;
        rules.Set(exe, rule);
    }
    auto off = rules;
    std::map<std::wstring, std::wstring> s{{L"driverpacing.on", L"1"}, {L"ingamekeys.on", L"1"}};
    int pacing = 1;
    CHECK(MoveDriverPacing(s, rules, pacing));
    CHECK_EQ(pacing, 2);
    CHECK_EQ(rules.Get(L"low.exe").pacing, 2);
    CHECK_EQ(rules.Get(L"smooth.exe").pacing, 0);
    CHECK_EQ(rules.Get(L"default.exe").pacing, -1);
    CHECK(s.size() == 1 && !MoveDriverPacing(s, rules, pacing));   // Once.

    s[L"driverpacing.on"] = L"";   // Turned off by hand: nothing moves.
    pacing = 1;
    CHECK(MoveDriverPacing(s, off, pacing));
    CHECK_EQ(pacing, 1);
    CHECK_EQ(off.Get(L"low.exe").pacing, 1);
}
