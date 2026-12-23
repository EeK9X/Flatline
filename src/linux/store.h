// Flatline for Linux: what is in the Data folder, shared by the `flatline` command and the window. Unit tested.
#pragma once

#include "linux/launch.h"

#include <cstdint>
#include <ctime>
#include <map>
#include <string>
#include <utility>
#include <vector>

namespace flatline::linux_app {

std::string LocalTime(const char* format, time_t when);

// Small "key=value" files. An unreadable one is empty.
using Values = std::map<std::string, std::string>;
Values LoadValues(const std::string& path);
bool SaveValues(const std::string& path, const Values& values);

// A game that was started with Flatline. One file each, so two starts at the same time don't lose one.
struct KnownGame {
    std::string name;
    int64_t started = 0;      // Unix seconds.
    std::string antiCheat;    // Its name when Flatline stays out of this game.
    bool notChecked = false;  // Flatline stayed out because it couldn't find the game's folder to look for anti-cheat.
    bool operator==(const KnownGame&) const = default;
};
bool RememberGame(const std::string& data, const KnownGame& game);
std::vector<KnownGame> KnownGames(const std::string& data);   // The last one played first.

// Writes the reports of finished games (or only clears up, with `write` off). False while one of them still runs.
bool WriteReports(const std::string& data, bool write);

// The last frames of the game that runs now; no name when none does.
struct Live {
    std::string game;
    std::vector<float> frameMs;
};
Live ReadLive(const std::string& data, double seconds);

struct Report {
    std::string file, game;
    std::string when;                                        // "2026-12-23 20.14.05"
    std::vector<std::pair<std::string, std::string>> rows;   // "Average", "137.9 fps"
    std::vector<float> graph;
    std::string text;                                        // Without the numbers of the graph.
    std::string Row(const std::string& name) const;
};
Report ParseReport(const std::string& fileName, const std::string& text);
std::vector<Report> Reports(const std::string& data);        // The newest first.

// The line for Steam's Launch Options.
std::string SteamLine(const std::string& flatline);

// Deletes the files the download came with (window/files.txt lists them) and, unless `keepData`, what Flatline saved.
// Anything else in those folders stays. Empty when it worked, else one sentence that says why not.
std::string RemoveFlatline(const std::string& folder, bool keepData);

} // namespace flatline::linux_app
