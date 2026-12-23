// What `flatline` and its window keep in the Data folder (src/linux/store.h).
#include "../check.h"

#include <algorithm>
#include <chrono>

#include "linux/frame_log.h"
#include "linux/store.h"

#include <cstdlib>
#include <cstring>
#include <ctime>
#include <filesystem>
#include <fstream>

#include <fcntl.h>
#include <sys/file.h>
#include <unistd.h>

#include "fake_start.h"

using namespace flatline::linux_app;
namespace fs = std::filesystem;

namespace {

struct Folder {
    std::string path;
    Folder() { char name[] = "/tmp/flatline-store-XXXXXX"; path = mkdtemp(name); }
    ~Folder() { fs::remove_all(path); }
};

void Touch(const std::string& path) { fs::create_directories(fs::path(path).parent_path()); std::ofstream(path) << "x"; }

} // namespace

TEST(LinuxSettingsComeBackAsSaved) {
    const Folder f;
    const std::string path = f.path + "/Data/settings.ini";
    CHECK(LoadValues(path).empty());
    CHECK(SaveValues(path, {{"theme", "light"}, {"text-size", "125"}, {"odd", "a=b"}}));
    const auto values = LoadValues(path);
    CHECK_EQ(values.size(), size_t{3});
    CHECK(values.at("theme") == "light" && values.at("odd") == "a=b");
}

TEST(LinuxKnownGamesListTheLastPlayedFirst) {
    const Folder f;
    CHECK(KnownGames(f.path).empty());
    CHECK(RememberGame(f.path, {"Racer.exe", 100, ""}));
    CHECK(RememberGame(f.path, {"Arena.exe", 300, "Easy Anti-Cheat", true}));
    CHECK(RememberGame(f.path, {"RACER.exe", 200, ""}));   // The same game: Windows names have no case.
    CHECK(!RememberGame(f.path, {"", 1, ""}));
    const auto games = KnownGames(f.path);
    CHECK_EQ(games.size(), size_t{2});
    CHECK(games[0].name == "Arena.exe" && games[0].antiCheat == "Easy Anti-Cheat" && games[0].notChecked);
    CHECK(games[1].name == "RACER.exe" && games[1].started == 200 && !games[1].notChecked);
}

TEST(LinuxReportReadsBackWhatWasWritten) {
    Session session;
    session.game = "Game.exe";
    session.capFps = 100;
    session.paced = 1000;
    for (int64_t i = 0, now = 1; i <= 1000; ++i) session.releasedNs.push_back(now += i == 500 ? 45'000'000 : 10'000'000);
    const auto report = ParseReport("2026-12-23 20.14.05 Game.exe.txt", SessionReport(session));
    CHECK(report.game == "Game.exe" && report.when == "2026-12-23 20.14.05");
    CHECK(report.Row("Cap") == "100 fps");
    CHECK(report.Row("Longest frame") == "45.00 ms");
    CHECK(report.Row("Late for the cap") == "0.00% of frames");
    CHECK(report.Row("Nothing").empty());
    CHECK_EQ(report.graph.size(), size_t{240});
    CHECK_EQ(std::count(report.graph.begin(), report.graph.end(), 45.0f), 1);
    CHECK(report.text.find("Longest frame in each") == std::string::npos);
    CHECK(report.text.find("isn't measured") != std::string::npos);
    CHECK(ParseReport("x.txt", "").rows.empty());
}

TEST(LinuxLiveNumbersComeFromTheRunningGameOnly) {
    const Folder f;
    CHECK(ReadLive(f.path, 5).game.empty());
    const int lock = FakeStart(f.path, "Game.exe", 300);
    const auto live = ReadLive(f.path, 2);
    CHECK(live.game == "Game.exe");
    CHECK(live.frameMs.size() > 150 && live.frameMs.size() <= 200);   // 2 of its 3 seconds.
    CHECK(live.frameMs.front() > 9.9f && live.frameMs.front() < 10.1f);
    CHECK(WriteReports(f.path, true));      // Not while it runs.
    CHECK(Reports(f.path).empty());
    close(lock);
    CHECK(ReadLive(f.path, 2).game.empty());
    CHECK(WriteReports(f.path, true));
    const auto reports = Reports(f.path);
    CHECK_EQ(reports.size(), size_t{1});
    CHECK(reports[0].game == "Game.exe" && reports[0].Row("Cap") == "100 fps");
    CHECK(fs::is_empty(f.path + "/Frames"));
}

TEST(LinuxGameThatOutlivesItsStartScriptIsStillRunning) {
    const Folder f;
    close(FakeStart(f.path + "/Data", "Game.exe", 300));   // `flatline` has ended.
    const int game = open((f.path + "/Data/Frames/abc/frames-1").c_str(), O_RDWR);
    CHECK_EQ(flock(game, LOCK_EX), 0);
    Touch(f.path + "/flatline");
    Touch(f.path + "/window/files.txt");
    std::ofstream(f.path + "/window/files.txt") << "flatline\n";
    CHECK(ReadLive(f.path + "/Data", 2).game == "Game.exe");
    CHECK(RemoveFlatline(f.path, true).find("Close Game.exe first") == 0);
    close(game);
    CHECK(ReadLive(f.path + "/Data", 2).game.empty());
}

TEST(LinuxLateReportHasTheDateOfItsSession) {
    const Folder f;
    close(FakeStart(f.path, "Game.exe", 300));
    fs::last_write_time(f.path + "/Frames/abc/frames-1", fs::file_time_type::clock::now() - std::chrono::hours(72));
    CHECK(WriteReports(f.path, true));
    const time_t then = time(nullptr) - 72 * 3600;
    char day[16];
    tm local{};
    std::strftime(day, sizeof day, "%Y-%m-%d", localtime_r(&then, &local));
    const auto reports = Reports(f.path);
    CHECK(reports.size() == 1 && reports[0].when.substr(0, 10) == day);
}

TEST(LinuxReportsTurnedOffLeaveNothingBehind) {
    const Folder f;
    close(FakeStart(f.path, "Game.exe", 300));
    CHECK(WriteReports(f.path, false));
    CHECK(Reports(f.path).empty() && fs::is_empty(f.path + "/Frames"));
}

TEST(LinuxSteamLineKeepsAnyFolderNameInOnePiece) {
    CHECK(SteamLine("/games/My Flatline/flatline") == "\"/games/My Flatline/flatline\" %command%");
    CHECK(SteamLine("/a$b\"c/flatline") == "\"/a\\$b\\\"c/flatline\" %command%");
}

TEST(LinuxRemoveDeletesOnlyFlatlinesFiles) {
    const Folder f;
    const std::string app = f.path + "/Flatline";
    const auto make = [&] {
        std::string list;
        for (const char* file : {"flatline", "window/flatline-window", "share/vulkan/implicit_layer.d/x.json", "README.md"}) { Touch(app + "/" + file); list += std::string(file) + "\n"; }
        std::ofstream(app + "/window/files.txt") << list;
        for (const char* file : {"/Data/settings.ini", "/Data/Reports/r.txt"}) Touch(app + file);
    };
    make();
    fs::remove(app + "/window/files.txt");
    CHECK(!RemoveFlatline(app, false).empty());   // Not known which files are Flatline's.
    Touch(f.path + "/outside");
    std::ofstream(app + "/window/files.txt") << "flatline\n../outside\n";
    CHECK(!RemoveFlatline(app, false).empty());
    CHECK(fs::exists(f.path + "/outside") && fs::exists(app + "/flatline"));
    make();
    // Unpacked into a folder with other things in it.
    Touch(app + "/mine.txt");
    Touch(app + "/share/other/save.dat");
    const int lock = FakeStart(app + "/Data", "Game.exe", 10);
    CHECK(RemoveFlatline(app, false).find("Close Game.exe first") == 0);
    CHECK(fs::exists(app + "/flatline"));
    close(lock);
    CHECK(RemoveFlatline(app, true).empty());
    CHECK(fs::exists(app + "/mine.txt") && fs::exists(app + "/Data/settings.ini"));
    CHECK(fs::exists(app + "/share/other/save.dat"));
    CHECK(!fs::exists(app + "/flatline") && !fs::exists(app + "/window") && !fs::exists(app + "/share/vulkan"));
    fs::remove(app + "/mine.txt");
    fs::remove_all(app + "/share");
    make();
    CHECK(RemoveFlatline(app, false).empty());
    CHECK(!fs::exists(app));
}
