#include "../check.h"

#include "linux/launch.h"
#include "linux/limiter.h"
#include "linux/profile.h"

#include <filesystem>
#include <fstream>

#include <unistd.h>

using namespace flatline::linux_app;
namespace core = spikebuster::core;
namespace fs = std::filesystem;

namespace {

struct TempFolder {
    std::string path;
    TempFolder() {
        std::string name = (fs::temp_directory_path() / "flatline-test-XXXXXX").string();
        path = mkdtemp(name.data());
    }
    ~TempFolder() { std::error_code error; fs::remove_all(path, error); }
    std::string File(const std::string& relative) const {
        const fs::path file = fs::path(path) / relative;
        fs::create_directories(file.parent_path());
        std::ofstream(file) << "x";
        return file.string();
    }
};

} // namespace

TEST(LinuxOptionsLeaveTheGamesOwnOptionsAlone) {
    const auto o = ParseOptions({"--cap", "120", "game", "--cap", "30", "--help"});
    CHECK(o.error.empty() && !o.help);
    CHECK_EQ(o.capFps, 120);
    CHECK_EQ(o.command.size(), size_t{4});
}

TEST(LinuxRefreshPicksTheRecommendedCap) {
    CHECK_EQ(ParseOptions({"--refresh", "144", "game"}).capFps, 138);
    CHECK_EQ(ParseOptions({"--refresh", "90", "game"}).capFps, core::RecommendedCapFps(90));
}

TEST(LinuxOptionsThatMakeNoSenseSaySo) {
    CHECK(!ParseOptions({"--cap"}).error.empty());
    CHECK(!ParseOptions({"--cap", "fast", "game"}).error.empty());
    CHECK(!ParseOptions({"--cap", "60x", "game"}).error.empty());
    CHECK(!ParseOptions({"--cap", "5", "game"}).error.empty());
    CHECK(!ParseOptions({"--turbo", "game"}).error.empty());
    CHECK(!ParseOptions({"--game", "Game.exe"}).error.empty());
    CHECK(!ParseOptions({"--game", "Game.exe", "--cap", "60", "game"}).error.empty());
    CHECK(ParseOptions({}).help);
    const auto off = ParseOptions({"--cap", "off", "game"});
    CHECK(off.error.empty() && off.setsCap && off.capFps == 0);
}

TEST(LinuxFindsTheGameInSteamsCommandLine) {
    const std::string steam = "/data/Steam/";
    const auto proton = FindGame({steam + "ubuntu12_32/reaper", "SteamLaunch", "AppId=1462040", "--", steam + "ubuntu12_32/steam-launch-wrapper", "--",
        steam + "steamapps/common/SteamLinuxRuntime_sniper/_v2-entry-point", "--verb=waitforexitandrun", "--",
        steam + "steamapps/common/Proton 10.0/proton", "waitforexitandrun", steam + "steamapps/common/FFVII/ff7remake_.EXE", "-other.exe"});
    CHECK_EQ(proton.name, std::string("ff7remake_.EXE"));
    CHECK_EQ(proton.steamAppId, 1462040);
    const auto native = FindGame({"reaper", "SteamLaunch", "AppId=620", "--", "steam-launch-wrapper", "--", "/games/Portal 2/portal2.sh", "-novid"});
    CHECK_EQ(native.name, std::string("portal2.sh"));
    // The game's own options hold anything, "--" too.
    CHECK_EQ(FindGame({"reaper", "AppId=1", "--", "proton", "waitforexitandrun", "/g/r5apex.exe", "--", "-novid"}).name, std::string("r5apex.exe"));
    CHECK_EQ(FindGame({"/games/hello", "--", "-novid"}).name, std::string("hello"));
    CHECK_EQ(FindGame({"env", "A=1", "gamemoderun", "/games/hello", "x=1"}).name, std::string("hello"));
    CHECK_EQ(FindGame({"/games/hello", "a b"}).name, std::string("hello"));
    CHECK_EQ(FindGame({}).name, std::string());
}

TEST(LinuxFindsAntiCheatInTheGamesOwnFolderOnly) {
    TempFolder temp;
    const auto protectedGame = temp.File("common/Online Game/Binaries/Win64/Game.exe");
    temp.File("common/Online Game/EasyAntiCheat/settings.json");
    const auto otherGame = temp.File("common/Quiet Game/Game.exe");
    // A sign beside the "common" folder's games belongs to none of them.
    temp.File("common/BattlEye/x");
    CHECK_EQ(FindAntiCheat({protectedGame, "Game.exe", 0}), std::string("Easy Anti-Cheat"));
    CHECK_EQ(FindAntiCheat({otherGame, "Game.exe", 0}), std::string());
    // Known by name or by Steam's number, whatever is in the folder.
    CHECK_EQ(FindAntiCheat({temp.path + "/r5apex.exe", "r5apex.exe", 0}), std::string("Easy Anti-Cheat"));
    CHECK_EQ(FindAntiCheat({otherGame, "cs2.sh", 730}), std::string("Valve Anti-Cheat"));
}

TEST(LinuxWindowsPathsAreLookedUpInTheWineFolder) {
    TempFolder temp;
    temp.File("drive_c/Games/Online/Game.exe");
    fs::create_directories(temp.path + "/dosdevices");
    fs::create_directory_symlink("../drive_c", temp.path + "/dosdevices/c:");
    const auto local = LocalPath("C:\\Games\\Online\\Game.exe", temp.path);
    CHECK(fs::exists(local));
    CHECK_EQ(FindAntiCheat({local, "Game.exe", 0}), std::string());
    temp.File("drive_c/Games/Online/EasyAntiCheat/x");
    CHECK_EQ(FindAntiCheat({local, "Game.exe", 0}), std::string("Easy Anti-Cheat"));
    CHECK_EQ(LocalPath("D:\\Games\\Game.exe", temp.path), std::string());   // No such drive: Flatline stays out.
    CHECK_EQ(LocalPath("/games/Game.exe", temp.path), std::string("/games/Game.exe"));
}

TEST(LinuxCapFollowsANewSwapchainAtOnce) {
    TempFolder temp;
    core::GameRule rule;
    rule.mode = core::LimiterMode::Manual;
    rule.manualFps = 100;
    CHECK(SaveProfile(temp.path + "/p.ini", "game", rule));
    Limiter limiter(temp.path + "/p.ini", "");
    limiter.BeforePresent(1);
    const int64_t start = NowNs();
    for (int i = 0; i < 5; ++i) limiter.BeforePresent(1);
    limiter.ChainReplaced(1, 2);                            // A new size.
    for (int i = 0; i < 5; ++i) limiter.BeforePresent(2);
    limiter.ChainReplaced(2, 0);                            // Closed, then a new one.
    for (int i = 0; i < 5; ++i) limiter.BeforePresent(3);
    CHECK(NowNs() - start >= 149'000'000);                  // 15 frames at 100 fps: none slipped through.
    const int64_t other = NowNs();
    for (int i = 0; i < 100; ++i) limiter.BeforePresent(4); // A second window isn't held.
    CHECK(NowNs() - other < 100'000'000);
}

TEST(LinuxFirstCapDuringPlayGlides) {
    TempFolder temp;
    Limiter limiter(temp.path + "/p.ini", "");
    const auto frame = [&] { usleep(2000); limiter.BeforePresent(1); };
    const int64_t start = NowNs();
    while (NowNs() - start < 300'000'000) frame();
    core::GameRule rule;
    rule.mode = core::LimiterMode::Manual;
    rule.manualFps = 10;
    CHECK(SaveProfile(temp.path + "/p.ini", "game", rule));
    while (NowNs() - start < 1'050'000'000) frame();
    // At 10 fps at once, ten frames would take a second. Gliding from about 400 fps they take far less.
    const int64_t capped = NowNs();
    for (int i = 0; i < 10; ++i) frame();
    CHECK(NowNs() - capped < 500'000'000);
}

TEST(LinuxProfileReadsBackWhatWasSaved) {
    TempFolder temp;
    const std::string name = "J\xC3\xB6rd: Game.exe";
    const auto path = ProfilePath(temp.path, name);
    core::GameRule rule, back;
    rule.mode = core::LimiterMode::Manual;
    rule.manualFps = 97;
    CHECK(!LoadProfile(path, back));
    CHECK(SaveProfile(path, name, rule));
    CHECK(LoadProfile(path, back));
    CHECK_EQ(back.manualFps, 97);
    CHECK(back.mode == core::LimiterMode::Manual);
    CHECK_EQ(ProfilePath(temp.path, "GAME.EXE"), ProfilePath(temp.path, "game.exe"));
    CHECK_EQ(Narrow(Widen(name + "\xF0\x9F\x8E\xAE")), name + "\xF0\x9F\x8E\xAE");
    CHECK_EQ(Widen("a\xFFz").size(), size_t{3});   // Not UTF-8: one mark in its place.
}

TEST(LinuxReportShowsStuttersOfAnOtherwiseFlatGame) {
    Session session;
    session.game = "Game.exe";
    session.capFps = 100;
    session.paced = 2000;
    session.late = 3;
    int64_t now = 1'000'000'000;
    for (int i = 0; i < 2000; ++i) {
        now += i == 500 || i == 1000 || i == 1500 ? 45'000'000 : 10'000'000;
        session.releasedNs.push_back(now);
    }
    const auto text = SessionReport(session);
    CHECK(text.find("Cap                 100 fps") != std::string::npos);
    CHECK(text.find("Spikes              3") != std::string::npos);
    CHECK(text.find("Typical frame       10.00 ms") != std::string::npos);
    CHECK(text.find("Longest frame       45.00 ms") != std::string::npos);
    CHECK(text.find("0.15% of frames") != std::string::npos);
    CHECK(!SessionReport(Session{}).empty());
}
