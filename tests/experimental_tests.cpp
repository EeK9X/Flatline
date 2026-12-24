// 1.48 Experimental features' rules: background apps and the before/after comparison.
#include "check.h"

#include <sstream>

#include "core/background_apps.h"
#include "core/frame_analysis.h"
#include "core/session_compare.h"

using namespace spikebuster::core;

TEST(ExeComesFromQuotedAndPlainCommands) {
    CHECK(ExeFromCommand(L"\"C:\\Program Files\\Corsair\\iCUE.exe\" --autorun") == L"icue.exe");
    CHECK(ExeFromCommand(L"C:\\Program Files\\ASUS\\ArmouryCrate.Service.exe -k") == L"armourycrate.service.exe");
    CHECK(ExeFromCommand(L"  signalrgb.exe") == L"signalrgb.exe");
    CHECK(ExeFromCommand(L"") == L"");
    CHECK(BackgroundAppFromCommand(L"\"C:\\x\\LightingService.exe\"") == std::wstring(L"ASUS Aura"));
    CHECK(BackgroundAppFromCommand(L"\"C:\\x\\Corsair.Service.exe\"") == std::wstring(L"iCUE"));
    CHECK(!BackgroundAppFromCommand(L"\"C:\\Windows\\System32\\svchost.exe\" -k netsvcs").has_value());
}

TEST(BackgroundNoteRoundTrips) {
    std::vector<BackgroundChange> changes(2);
    changes[0] = {BackgroundChange::Kind::Service, L"iCUE", L"CorsairService", L"", 2, L"", true};
    changes[1] = {BackgroundChange::Kind::Startup, L"iCUE", L"Corsair iCUE5 Software", L"HKLM", 1, L"020000000000000000000000", false};
    const auto back = ParseBackgroundChanges(FormatBackgroundChanges(changes));
    CHECK_EQ(back.size(), static_cast<size_t>(2));
    CHECK(back[0].kind == BackgroundChange::Kind::Service && back[0].name == L"CorsairService" && back[0].before == 2 && back[0].wasRunning);
    CHECK(back[1].kind == BackgroundChange::Kind::Startup && back[1].where == L"HKLM" && back[1].beforeData == L"020000000000000000000000");
    // One line in settings.ini.
    CHECK(FormatBackgroundChanges(changes).find_first_of(L"\r\n") == std::wstring::npos);
    CHECK(!NoteSafe(L"a;b") && !NoteSafe(L"a|b") && NoteSafe(L"Corsair iCUE5 Software"));
}

TEST(BackgroundNoteNeverRestoresBootOrSystemStart) {
    // Start types 0 and 1 are drivers: a damaged note must not set one.
    CHECK(ParseBackgroundChanges(L"service|X|Svc||0||0;").empty());
    CHECK(ParseBackgroundChanges(L"service|X|Svc||1||0;").empty());
    CHECK(ParseBackgroundChanges(L"junk;|||;").empty());
    CHECK_EQ(ParseBackgroundChanges(L"service|X|Svc||3||0;").size(), static_cast<size_t>(1));
}

TEST(StartupSwitchBytes) {
    CHECK(StartupApprovedIsOff({3, 0, 0, 0}));
    CHECK(!StartupApprovedIsOff({2, 0, 0, 0}));
    CHECK(!StartupApprovedIsOff({6, 0, 0, 0}));
    CHECK(!StartupApprovedIsOff({}));
    const std::vector<unsigned char> bytes{0x03, 0x00, 0xab, 0xff};
    CHECK(FromHex(ToHex(bytes)) == bytes);
    CHECK(FromHex(L"0g").empty());
    CHECK(FromHex(L"abc").empty());
}

namespace {
std::string Log(const std::vector<std::string>& rows) {
    std::string text = "Started,Application,ProcessID,Seconds,Frames,NotDisplayed,AvgFps,Low1PctFps,Low01PctFps,P99FrameTimeMs,"
                       "MaxFrameTimeMs,AvgDisplayHz,DisplayJitterMs,FlatnessPct,Spikes,RateSwings,LfcCrossings,LfcTimePct,"
                       "Below80HzTimePct,FlickerScore,FlickerRisk,Truncated\n";
    for (const auto& r : rows) text += r + "\n";
    return text;
}
std::string Row(const char* started, const char* app, double seconds, double avg, double low, int spikes) {
    char line[256];
    std::snprintf(line, sizeof(line), "%s,%s,100,%.1f,1000,0,%.2f,%.2f,1,1,1,1,1,1,%d,0,0,0,0,0,Low,0", started, app, seconds, avg, low, spikes);
    return line;
}
}

TEST(SessionLogReadsByColumnName) {
    std::istringstream in(Log({Row("2026-12-01 20:00:00", "game.exe", 120, 100, 80, 10), "broken,line"}));
    const auto sessions = ParseSessionLog(in);
    CHECK_EQ(sessions.size(), static_cast<size_t>(1));
    CHECK(sessions[0].application == "game.exe");
    CHECK(sessions[0].seconds == 120 && sessions[0].spikes == 10);
}

TEST(ComparisonNeedsThreeLongSessionsEachSide) {
    std::istringstream in(Log({
        Row("2026-12-01 20:00:00", "game.exe", 120, 100, 70, 8),
        Row("2026-12-02 20:00:00", "game.exe", 120, 100, 70, 8),
        Row("2026-12-03 20:00:00", "game.exe", 120, 100, 70, 8),
        Row("2026-12-04 20:00:00", "game.exe", 30, 100, 90, 0),    // Too short: doesn't count.
        Row("2026-12-07 20:00:00", "game.exe", 120, 100, 85, 2),
        Row("2026-12-08 20:00:00", "game.exe", 120, 100, 85, 2),
        Row("2026-12-09 20:00:00", "other.exe", 120, 60, 50, 1),   // No sessions before: still listed.
    }));
    auto games = CompareBeforeAfter(ParseSessionLog(in), "2026-12-06 12:00:00");
    CHECK_EQ(games.size(), static_cast<size_t>(2));
    const GameComparison* game = &games[0];
    for (const auto& g : games) if (g.application == "game.exe") game = &g;
    CHECK_EQ(game->before, 3);
    CHECK_EQ(game->after, 2);
    CHECK(!game->ready);
    CHECK(ComparisonLine(*game) == L"Play 1 more session of a minute or longer to compare.");
    for (const auto& g : games) if (g.application == "other.exe") CHECK(ComparisonLine(g).find(L"Can't compare") != std::wstring::npos);
}

TEST(ComparisonSaysBetterWorseOrAboutTheSame) {
    GameComparison g;
    g.before = g.after = 3;
    g.ready = true;
    g.spikesPerMinBefore = 4; g.spikesPerMinAfter = 1; g.lowShareBefore = 0.70; g.lowShareAfter = 0.85;
    CHECK(ComparisonLine(g).find(L"better") != std::wstring::npos);
    g.spikesPerMinAfter = 6; g.lowShareAfter = 0.60;
    CHECK(ComparisonLine(g).find(L"worse") != std::wstring::npos);
    g.spikesPerMinAfter = 4.2; g.lowShareAfter = 0.71;
    CHECK(ComparisonLine(g).find(L"about the same") != std::wstring::npos);
    g.spikesPerMinAfter = 1; g.lowShareAfter = 0.50;
    CHECK(ComparisonLine(g).find(L"mixed") != std::wstring::npos);
}

TEST(ComparisonUsesMediansSoOneBadSessionDoesntDecide) {
    std::vector<LoggedSession> s;
    for (int i = 0; i < 3; ++i) s.push_back({"2026-12-0" + std::to_string(1 + i) + " 20:00:00", "g.exe", 120, 100, 80, 4});
    s.push_back({"2026-12-07 20:00:00", "g.exe", 120, 100, 80, 200});   // One awful session after.
    s.push_back({"2026-12-08 20:00:00", "g.exe", 120, 100, 80, 4});
    s.push_back({"2026-12-09 20:00:00", "g.exe", 120, 100, 80, 4});
    const auto games = CompareBeforeAfter(s, "2026-12-06 00:00:00");
    CHECK_EQ(games.size(), static_cast<size_t>(1));
    CHECK(games[0].ready);
    CHECK(std::abs(games[0].spikesPerMinAfter - 2.0) < 1e-9);
}

// 1.61: sessions.csv gains UnevenPacing, Pauses and PauseSeconds. An older file gets the new
// header appended below its rows, and both parts still read.
TEST(SessionLogKeepsOlderRowsWhenColumnsAreAdded) {
    std::string text = Log({Row("2026-12-01 20:00:00", "game.exe", 120, 100, 80, 10)});
    {
        std::istringstream in(text);
        CHECK(SessionLogNeedsHeader(in, SessionLogHeader()));
    }
    text += SessionLogHeader();
    text += "2026-12-08 20:00:00,game.exe,100,120.0,1000,0,100.00,80.00,1,1,1,1,1,1,4,0,0,0,0,0,LOW,0,6,1,5.0,43.0,129.0,82.0\n";
    {
        std::istringstream in(text);
        CHECK(!SessionLogNeedsHeader(in, SessionLogHeader()));
    }
    std::istringstream in(text);
    const auto sessions = ParseSessionLog(in);
    CHECK_EQ(sessions.size(), static_cast<size_t>(2));
    CHECK(sessions[0].uneven < 0);
    CHECK(sessions[1].spikes == 4 && sessions[1].uneven == 6);
    std::istringstream empty("");
    CHECK(SessionLogNeedsHeader(empty, SessionLogHeader()));
}

TEST(ComparisonAddsUnevenPacingWhenBothSidesLoggedIt) {
    std::vector<LoggedSession> s;
    for (int i = 0; i < 3; ++i) s.push_back({"2026-12-0" + std::to_string(1 + i) + " 20:00:00", "g.exe", 120, 100, 80, 4, 10});
    for (int i = 0; i < 3; ++i) s.push_back({"2026-12-0" + std::to_string(7 + i) + " 20:00:00", "g.exe", 120, 100, 80, 4, 2});
    auto games = CompareBeforeAfter(s, "2026-12-06 00:00:00");
    CHECK(games[0].unevenKnown);
    CHECK(std::abs(games[0].unevenPerMinBefore - 5.0) < 1e-9);
    auto line = ComparisonLine(games[0]);
    CHECK(line.find(L"Uneven pacing a minute: 5.0 \u2192 1.0") != std::wstring::npos);
    CHECK(line.find(L"Overall: better.") != std::wstring::npos);   // Spikes and lows the same, uneven better.
    // One session from before 1.61 on a side: the line is left out, as before.
    s[0].uneven = -1;
    games = CompareBeforeAfter(s, "2026-12-06 00:00:00");
    CHECK(!games[0].unevenKnown);
    line = ComparisonLine(games[0]);
    CHECK(line.find(L"Uneven") == std::wstring::npos);
    CHECK(line.find(L"about the same") != std::wstring::npos);
}
