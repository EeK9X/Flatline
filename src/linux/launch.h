// Flatline for Linux: what the `flatline` command does before and after a game runs. Unit tested.
#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace flatline::linux_app {

struct Options {
    bool help = false, version = false;
    bool allowAntiCheat = false;
    bool setsCap = false;
    int capFps = 0;                      // With setsCap; 0: no cap.
    std::string game;                    // --game: change a game's cap without starting it.
    std::vector<std::string> command;    // The game's command line, untouched.
    std::string error;                   // One sentence when the options make no sense.
};
Options ParseOptions(const std::vector<std::string>& args);

// The game a Steam command line starts: the Windows program Proton runs, else the program after Steam's own
// wrappers. `path` is as written there; `name` is its file name.
struct Game {
    std::string path, name;
    int steamAppId = 0;
};
Game FindGame(const std::vector<std::string>& command);

// Where a Windows path ("C:\\Games\\Game.exe") is on this PC, looked up in the Wine folder. Other paths come back as they
// are. Empty when it can't be found.
std::string LocalPath(const std::string& path, const std::string& winePrefix);

// The name of the anti-cheat this game uses, or empty. Looks at the names of files next to the game and up to
// three folders above it, inside the game's own Steam folder.
std::string FindAntiCheat(const Game& game);

// The report on a finished game, from the times its frames were handed on.
struct Session {
    std::string game;
    std::vector<int64_t> releasedNs;
    double capFps = 0;
    uint64_t paced = 0, late = 0;
};
std::string SessionReport(const Session& session);

} // namespace flatline::linux_app
