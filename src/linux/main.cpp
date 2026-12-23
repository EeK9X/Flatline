// Flatline for Linux: the `flatline` command. As a Steam launch option it starts the game with the limiter in it
// and writes a frame-time report when the game ends. Everything it saves is in Data next to it.
#include "linux/frame_log.h"
#include "linux/launch.h"
#include "linux/profile.h"

#include <algorithm>
#include <cerrno>
#include <chrono>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#include <fcntl.h>
#include <sys/file.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

namespace {

namespace fs = std::filesystem;
namespace core = spikebuster::core;
using namespace flatline::linux_app;

constexpr char kHelp[] =
    "Flatline " FLATLINE_LINUX_VERSION " for Linux: a frame-rate limiter for flat frame times.\n"
    "\n"
    "In Steam, right-click a game, choose Properties, and put this under Launch Options:\n"
    "  \"%s\" --cap 120 %%command%%\n"
    "\n"
    "  --cap 120       Hold the game at 120 fps. --cap off takes the cap away.\n"
    "  --refresh 144   Pick the cap for a 144 Hz screen with VRR (138 fps).\n"
    "  --allow-anti-cheat   Load into a game with anti-cheat. This can get you banned online.\n"
    "\n"
    "The cap is saved for each game. To change it while the game runs:\n"
    "  \"%s\" --game Game.exe --cap 90\n"
    "\n"
    "A report on each session is written to %s\n";

volatile sig_atomic_t g_child = 0;
void PassOn(int signal) { if (g_child > 0) kill(static_cast<pid_t>(g_child), signal); }

std::string LocalTime(const char* format) {
    const time_t now = time(nullptr);
    tm local{};
    localtime_r(&now, &local);
    char text[64];
    std::strftime(text, sizeof text, format, &local);
    return text;
}

// Steam shows no output, so what happened at each start is kept in a file. Only the last start.
void Say(const std::string& data, const std::string& text) {
    std::fprintf(stderr, "Flatline: %s\n", text.c_str());
    std::error_code error;
    fs::create_directories(data, error);
    std::ofstream(data + "/last-start.txt", std::ios::trunc) << LocalTime("%Y-%m-%d %H:%M:%S") << "  " << text << "\n";
}

// Reads one program's frame log. False while that program still runs (it holds the lock).
bool ReadFrameLog(const std::string& path, Session& session) {
    const int fd = open(path.c_str(), O_RDONLY | O_CLOEXEC);
    if (fd < 0) return true;
    if (flock(fd, LOCK_SH | LOCK_NB) != 0) { close(fd); return false; }
    struct stat info{};
    if (fstat(fd, &info) == 0 && info.st_size == static_cast<off_t>(kFrameLogBytes)) {
        void* const memory = mmap(nullptr, kFrameLogBytes, PROT_READ, MAP_SHARED, fd, 0);
        if (memory != MAP_FAILED) {
            const auto* log = static_cast<const FrameLog*>(memory);
            if (log->magic == kFrameLogMagic) {
                const size_t count = std::min<size_t>(log->count.load(std::memory_order_acquire), kFrameLogCapacity);
                session.releasedNs.assign(log->releasedNs, log->releasedNs + count);
                session.capFps = log->capFps;
                session.paced = log->paced.load();
                session.late = log->late.load();
            }
            munmap(memory, kFrameLogBytes);
        }
    }
    close(fd);
    return true;
}

// False when it couldn't be written.
bool WriteReport(const std::string& data, const Session& session) {
    std::error_code error;
    fs::create_directories(data + "/Reports", error);
    const std::string base = data + "/Reports/" + LocalTime("%Y-%m-%d %H.%M.%S ") + session.game;
    std::string path = base + ".txt";
    for (int n = 2; fs::exists(path, error); ++n) path = base + " (" + std::to_string(n) + ").txt";
    std::ofstream out(path);
    out << SessionReport(session);
    if (!out.flush()) {
        std::fprintf(stderr, "Flatline: couldn't write %s. The next start tries again.\n", path.c_str());
        return false;
    }
    std::fprintf(stderr, "Flatline: report in %s\n", path.c_str());
    return true;
}

// Writes the reports of finished games. A folder per start holds one log per program that drew something (a launcher,
// the game); the one with the most frames is the game. A folder goes only after its report is written. False while a
// game whose `flatline` has ended still runs.
bool WriteReports(const std::string& data) {
    bool allDone = true;
    std::error_code error;
    for (const auto& start : fs::directory_iterator(data + "/Frames", error)) {
        std::error_code ignored;
        Session session;
        std::getline(std::ifstream(start.path() / "game"), session.game);
        if (session.game.empty()) continue;   // Being made by another start right now.
        const int lock = open((start.path() / "game").c_str(), O_RDONLY | O_CLOEXEC);
        const bool waiting = lock >= 0 && flock(lock, LOCK_SH | LOCK_NB) != 0;   // Its `flatline` still runs.
        if (lock >= 0) close(lock);
        if (waiting) continue;

        bool running = false;
        size_t logs = 0;
        for (const auto& file : fs::directory_iterator(start.path(), ignored)) {
            if (file.path().filename() == "game") continue;
            ++logs;
            Session one;
            if (!ReadFrameLog(file.path().string(), one)) { running = true; break; }
            if (one.releasedNs.size() <= session.releasedNs.size()) continue;
            one.game = session.game;
            session = std::move(one);
        }
        if (running) { allDone = false; continue; }
        // Nothing drawn yet: a script may have started the game and ended before its first frame. Kept for a day.
        const auto made = fs::last_write_time(start.path(), ignored);
        if (logs == 0 && fs::file_time_type::clock::now() - made < std::chrono::hours(24)) continue;
        if (session.releasedNs.size() < 100 || WriteReport(data, session)) fs::remove_all(start.path(), ignored);
    }
    return allDone;
}

// Turns the layer on for the game about to start. The Vulkan loader looks for layers in the folders of XDG_DATA_DIRS,
// and Steam's container for Proton games does too, so nothing has to be installed.
void ShowLayer(const std::string& folder) {
    const char* old = std::getenv("XDG_DATA_DIRS");
    setenv("XDG_DATA_DIRS", (folder + "/share:" + (old && *old ? old : "/usr/local/share:/usr/share")).c_str(), 1);
    setenv("FLATLINE_LAYER", "1", 1);
}

} // namespace

int main(int argc, char** argv) {
    std::error_code error;
    const fs::path self = fs::read_symlink("/proc/self/exe", error);
    const std::string folder = self.parent_path().string();
    const std::string data = folder + "/Data";

    const Options options = ParseOptions({argv + 1, argv + argc});
    if (!options.error.empty()) { std::fprintf(stderr, "%s\n", options.error.c_str()); return 2; }
    if (options.version) { std::puts(FLATLINE_LINUX_VERSION); return 0; }
    if (options.help) { std::printf(kHelp, self.c_str(), self.c_str(), (data + "/Reports").c_str()); return 0; }

    const Game game = options.game.empty() ? FindGame(options.command) : Game{options.game, options.game, 0};
    const std::string profile = ProfilePath(data, game.name);
    if (options.setsCap) {
        core::GameRule rule;
        LoadProfile(profile, rule);
        rule.mode = options.capFps > 0 ? core::LimiterMode::Manual : core::LimiterMode::Off;
        rule.manualFps = options.capFps;
        if (!SaveProfile(profile, game.name, rule)) {
            Say(data, "couldn't save the cap in " + profile + ". Put Flatline in a folder you can write to.");
            if (options.command.empty()) return 1;
        }
    }
    if (options.command.empty()) {
        std::printf("%s: %s\n", game.name.c_str(), options.capFps > 0 ? (std::to_string(options.capFps) + " fps").c_str() : "no cap");
        return 0;
    }

    WriteReports(data);   // Of a game that outlived the last start, or a PC that went off.

    // Whatever goes wrong from here on, the game still starts.
    std::string frames;
    int gameFile = -1;   // Locked while the game runs, so another start leaves its folder alone.
    const char* prefix = std::getenv("WINEPREFIX");
    const char* home = std::getenv("HOME");
    const std::string local = LocalPath(game.path, prefix ? prefix : std::string(home ? home : "") + "/.wine");
    const std::string antiCheat = options.allowAntiCheat ? "" : FindAntiCheat({local, game.name, game.steamAppId});
    if (local.empty() && !options.allowAntiCheat) {
        Say(data, "couldn't find the folder of " + game.path + " to check it for anti-cheat, so Flatline stayed out of the game.");
    } else if (!antiCheat.empty()) {
        Say(data, game.name + " uses " + antiCheat + ", so Flatline stayed out of it. Use the game's own frame limit.");
    } else {
        fs::create_directories(data + "/Frames", error);
        frames = data + "/Frames/XXXXXX";
        if (mkdtemp(frames.data())) {
            gameFile = open((frames + "/game").c_str(), O_CREAT | O_WRONLY | O_CLOEXEC, 0600);
            if (gameFile >= 0 && (flock(gameFile, LOCK_EX) != 0 || write(gameFile, game.name.data(), game.name.size()) < 0)) {}
            setenv("FLATLINE_FRAMES", frames.c_str(), 1);
        }
        setenv("FLATLINE_PROFILE", profile.c_str(), 1);
        ShowLayer(folder);
        core::GameRule rule;
        LoadProfile(profile, rule);
        Say(data, "started " + game.name + (rule.mode != core::LimiterMode::Off && rule.manualFps > 0
            ? " with a cap of " + std::to_string(rule.manualFps) + " fps." : " without a cap."));
    }

    std::vector<char*> command;
    for (const auto& word : options.command) command.push_back(const_cast<char*>(word.c_str()));
    command.push_back(nullptr);
    const pid_t child = fork();
    if (child <= 0) {   // The game; or, when no process could be made, the game in place of Flatline.
        execvp(command[0], command.data());
        std::fprintf(stderr, "Flatline: couldn't start %s: %s\n", command[0], std::strerror(errno));
        _exit(127);
    }
    g_child = child;
    for (const int signal : {SIGINT, SIGTERM, SIGHUP}) {
        struct sigaction action{};
        action.sa_handler = PassOn;
        sigaction(signal, &action, nullptr);
    }
    int status = 0;
    while (waitpid(child, &status, 0) < 0 && errno == EINTR) {}
    g_child = 0;
    if (gameFile >= 0) close(gameFile);
    // Wine comes back a moment before the game itself is gone. One that stays longer gets its report at the next start.
    for (int tries = 0; !WriteReports(data) && tries < 30; ++tries) usleep(100'000);
    return WIFEXITED(status) ? WEXITSTATUS(status) : 128 + WTERMSIG(status);
}
