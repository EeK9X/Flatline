// 1.81: games whose swap chains ReShade (or another tool) wraps: the limiter joins them as they start.
#include "check.h"

#include "core/game_join.h"
#include "core/limiter_store.h"
#include "core/pacer_protocol.h"

#include <sstream>

using namespace spikebuster::core;

TEST(JoinAtStartRoundTripsInBothFiles) {
    GameRule rule;
    rule.mode = LimiterMode::Manual;
    rule.manualFps = 90;
    rule.joinAtStart = true;
    GameRules rules;
    rules.Set(L"Game.exe", rule);
    std::wstringstream text;
    rules.Write(text);
    GameRules loaded;
    loaded.Read(text);
    CHECK(loaded.Get(L"game.exe").joinAtStart);
    std::wstring exe;
    GameRule fromProfile;
    CHECK(ReadAppProfile(WriteAppProfile(L"Game.exe", rule), exe, fromProfile));
    CHECK(fromProfile.joinAtStart);
    // Older files have no such field: off.
    GameRules old;
    std::wstringstream oldText(L"a.exe|1|90|0|2|0|-1|0|0|0|0|1|1|0|100|0|0|1|0|0|0\n");
    old.Read(oldText);
    CHECK(!old.Get(L"a.exe").joinAtStart);
    CHECK(ReadAppProfile(L"exe=a.exe\nmode=manual\n", exe, fromProfile));
    CHECK(!fromProfile.joinAtStart);
}

TEST(JoinsLiveAtStartOnlyForFlatlinesLimiterWithACap) {
    GameRule rule;
    rule.mode = LimiterMode::Manual;
    rule.joinAtStart = true;
    CHECK(JoinsLiveAtStart(rule, LimiterEngine::Live));             // Default engine is Flatline's.
    CHECK(!JoinsLiveAtStart(rule, LimiterEngine::Driver));          // Default engine is the driver's.
    rule.engine = LimiterEngine::Live;
    CHECK(JoinsLiveAtStart(rule, LimiterEngine::Driver));           // Picked for this game.
    rule.engine = LimiterEngine::Game;
    CHECK(!JoinsLiveAtStart(rule, LimiterEngine::Live));
    rule.engine = LimiterEngine::Default;
    rule.mode = LimiterMode::Off;
    CHECK(!JoinsLiveAtStart(rule, LimiterEngine::Live));            // No cap: nothing to join for.
    rule.mode = LimiterMode::Recommended;
    rule.joinAtStart = false;
    CHECK(!JoinsLiveAtStart(rule, LimiterEngine::Live));            // Not marked: joined as before.
}

TEST(WrapperTextsNameTheTool) {
    CHECK(WrapperWaitText(L"ReShade").rfind(L"ReShade is in this game", 0) == 0);
    CHECK(WrapperWaitText(L"").rfind(L"Another tool is in this game", 0) == 0);
    CHECK(WrapperWaitText(L"ReShade").find(L"Restart the game") != std::wstring::npos);
    CHECK_EQ(DxgiJoinText(kDxgiJoinProbe, L""), std::wstring(L"probe"));
    CHECK(DxgiJoinText(kDxgiJoinWaiting, L"ReShade").find(L"ReShade wraps them; restart the game") != std::wstring::npos);
    CHECK(DxgiJoinText(kDxgiJoinFound, L"").find(L"another tool wraps them") != std::wstring::npos);
}
