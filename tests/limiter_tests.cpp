#include "check.h"

#include "core/limiter_store.h"

#include <sstream>

using namespace spikebuster::core;

TEST(RecommendedCapMatchesTheReflexFormula) {
    CHECK_EQ(RecommendedCapFps(144), 138);
    CHECK_EQ(RecommendedCapFps(120), 116);
    CHECK_EQ(RecommendedCapFps(60), 59);
    CHECK_EQ(RecommendedCapFps(240), 224);
    CHECK_EQ(RecommendedCapFps(0), 0);
}

TEST(GameRulesRoundTrip) {
    GameRules rules;
    rules.Set(L"FF7Remake_.exe", {LimiterMode::Recommended, 0});
    rules.Set(L"Cyberpunk2077.exe", {LimiterMode::Manual, 90});
    std::wstringstream text;
    rules.Write(text);
    GameRules loaded;
    loaded.Read(text);
    CHECK_EQ(loaded.All().size(), size_t(2));
    const auto ff7 = loaded.Get(L"ff7remake_.EXE");
    CHECK(ff7.mode == LimiterMode::Recommended);
    CHECK(loaded.Get(L"cyberpunk2077.exe").mode == LimiterMode::Manual);
    CHECK_EQ(loaded.Get(L"cyberpunk2077.exe").manualFps, 90);
    CHECK(loaded.Get(L"unknown.exe").mode == LimiterMode::Off);
}

TEST(GameRulesSkipBadLines) {
    // v1.2 files have a fourth field (the parked Auto-Lock cap); it is ignored.
    std::wstringstream text(L"# comment\n\ngame.exe|9|abc|\nok.exe|1|60|0\nnew.exe|2|0\nshort.exe|1\n");
    GameRules rules;
    rules.Read(text);
    CHECK_EQ(rules.All().size(), size_t(3));
    CHECK(rules.Get(L"game.exe").mode == LimiterMode::Recommended);   // Clamped to the highest mode.
    CHECK_EQ(rules.Get(L"game.exe").manualFps, 0);
    CHECK(rules.Get(L"ok.exe").mode == LimiterMode::Manual);
    CHECK_EQ(rules.Get(L"ok.exe").manualFps, 60);
    CHECK(rules.Get(L"new.exe").mode == LimiterMode::Recommended);
}

TEST(DriverBackupRoundTrip) {
    DriverBackup backup;
    DriverBackupEntry created;
    created.profileName = L"SpikeBuster: game.exe";
    created.createdProfile = true;
    backup.Set(L"Game.exe", created);
    DriverBackupEntry existing;
    existing.profileName = L"Final Fantasy VII Remake";
    existing.hadValue = true;
    existing.value = 141;
    backup.Set(L"ff7remake_.exe", existing);
    std::wstringstream text;
    backup.Write(text);
    DriverBackup loaded;
    loaded.Read(text);
    CHECK(loaded.Has(L"GAME.EXE"));
    CHECK(loaded.Get(L"game.exe").createdProfile);
    CHECK_EQ(loaded.Get(L"game.exe").profileName, std::wstring(L"SpikeBuster: game.exe"));
    CHECK(loaded.Get(L"ff7remake_.exe").hadValue);
    CHECK_EQ(loaded.Get(L"ff7remake_.exe").value, uint32_t(141));
    loaded.Remove(L"game.exe");
    CHECK(!loaded.Has(L"game.exe"));
    CHECK(!loaded.Empty());
}

TEST(ACapInANewDriverProfileGetsItsOwnNote) {
    DriverBackup backup;
    CHECK(!backup.Outdated(L"game.exe", L"Some Game"));   // Nothing noted yet.
    DriverBackupEntry made;
    made.profileName = L"SpikeBuster game.exe";
    made.createdProfile = true;
    backup.Set(L"game.exe", made);
    CHECK(!backup.Outdated(L"Game.exe", L"SpikeBuster game.exe"));
    CHECK(!backup.Outdated(L"Game.exe", L""));   // The driver gave no name.
    CHECK(backup.Outdated(L"Game.exe", L"Some Game"));   // A driver installation brought NVIDIA's own profile.
    DriverBackupEntry theirs;
    theirs.profileName = L"Some Game";
    theirs.hadValue = true;
    theirs.value = 90;
    backup.Set(L"game.exe", theirs);
    CHECK(!backup.Outdated(L"game.exe", L"Some Game"));
    CHECK(!backup.Outdated(L"game.exe", L"Some Game, renamed"));   // The old value still has to come back.
}

TEST(ADriverCapOutlivesAGameTheLimiterCantRunIn) {
    // An anti-cheat game: capped by the driver while it runs. Closed, nothing says the limiter can't run any more.
    CHECK(StepForDriverCap(false, false, true, true) == DriverCapStep::Hold);
    CHECK(StepForDriverCap(true, false, false, true) == DriverCapStep::Hold);
    // The next start, until the game is checked again.
    CHECK(StepForDriverCap(true, false, true, true) == DriverCapStep::Leave);
    CHECK(StepForDriverCap(true, false, true, false) == DriverCapStep::Leave);
    // Flatline's limiter really runs: the driver cap goes.
    CHECK(StepForDriverCap(true, true, true, false) == DriverCapStep::Remove);
    // A closed game that only needed a restart for the limiter: its next start is without the driver cap.
    CHECK(StepForDriverCap(true, false, false, false) == DriverCapStep::Remove);
}

TEST(PowerSafeguardClosesOnlyTheMeasuredGame) {
    CHECK_EQ(PowerCloseTarget(10, 10, false), 10u);
    CHECK_EQ(PowerCloseTarget(10, 20, true), 10u);   // Another app is picked by hand in the limiter.
    CHECK_EQ(PowerCloseTarget(0, 20, true), 0u);
    CHECK_EQ(PowerCloseTarget(0, 20, false), 20u);
    CHECK_EQ(PowerCloseTarget(10, 0, false), 10u);
    CHECK_EQ(PowerCloseTarget(0, 0, false), 0u);
}

TEST(GameEngineRoundTrips) {
    GameRules rules;
    GameRule rule{LimiterMode::Recommended, 0};
    rule.engine = LimiterEngine::Game;
    rules.Set(L"screamer.exe", rule);
    std::wstringstream text;
    rules.Write(text);
    GameRules loaded;
    loaded.Read(text);
    CHECK(loaded.Get(L"screamer.exe").engine == LimiterEngine::Game);
    std::wstring exe;
    GameRule fromProfile;
    CHECK(ReadAppProfile(WriteAppProfile(L"screamer.exe", rule), exe, fromProfile));
    CHECK(fromProfile.engine == LimiterEngine::Game);
    // Profiles written before 1.21 call Flatline's own limiter "in-game".
    CHECK(ReadAppProfile(L"exe=a.exe\nmethod=in-game\n", exe, fromProfile));
    CHECK(fromProfile.engine == LimiterEngine::Live);
}

TEST(TargetWatchSettlesBeforeChanging) {
    CHECK(TargetWatch::Classify(138, 138) == TargetFit::Holding);
    CHECK(TargetWatch::Classify(141.5, 138) == TargetFit::Holding);   // 3% of 138 is 4.1.
    CHECK(TargetWatch::Classify(160, 138) == TargetFit::Above);
    CHECK(TargetWatch::Classify(90, 138) == TargetFit::Below);
    CHECK(TargetWatch::Classify(0, 138) == TargetFit::Unknown);
    TargetWatch watch;
    CHECK(watch.Update(160, 138, 0) == TargetFit::Unknown);
    CHECK(watch.Update(160, 138, 2000) == TargetFit::Unknown);
    CHECK(watch.Update(160, 138, 3000) == TargetFit::Above);
    CHECK(watch.Update(138, 138, 4000) == TargetFit::Above);      // A short change doesn't flip it.
    CHECK(watch.Update(160, 138, 5000) == TargetFit::Above);
    CHECK(watch.Update(138, 138, 6000) == TargetFit::Above);
    CHECK(watch.Update(138, 138, 9000) == TargetFit::Holding);
    CHECK(watch.Update(0, 138, 20000) == TargetFit::Holding);     // No frames: keep the answer.
    watch.Reset();
    CHECK(watch.Fit() == TargetFit::Unknown);
}
