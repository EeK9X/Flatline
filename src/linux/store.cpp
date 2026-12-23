#include "linux/store.h"

#include "core/limiter_store.h"
#include "linux/frame_log.h"
#include "linux/profile.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <sstream>

#include <fcntl.h>
#include <sys/file.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

namespace flatline::linux_app {

namespace core = spikebuster::core;
namespace fs = std::filesystem;

namespace {

constexpr char kGraphHeading[] = "Longest frame in each of ";
constexpr size_t kReportLabelWidth = 20;

std::string LocalTime(const char* format) {
    const time_t now = time(nullptr);
    tm local{};
    localtime_r(&now, &local);
    char text[64];
    std::strftime(text, sizeof text, format, &local);
    return text;
}

// The end of a frame log, or all of it. It may still be growing.
bool ReadFrameLog(int fd, Session& session, size_t most) {
    struct stat info{};
    if (fstat(fd, &info) != 0 || info.st_size != static_cast<off_t>(kFrameLogBytes)) return false;
    void* const memory = mmap(nullptr, kFrameLogBytes, PROT_READ, MAP_SHARED, fd, 0);
    if (memory == MAP_FAILED) return false;
    const auto* log = static_cast<const FrameLog*>(memory);
    const bool good = log->magic == kFrameLogMagic;
    if (good) {
        const size_t count = std::min<size_t>(log->count.load(std::memory_order_acquire), kFrameLogCapacity);
        session.releasedNs.assign(log->releasedNs + (count - std::min(count, most)), log->releasedNs + count);
        session.capFps = log->capFps;
        session.paced = log->paced.load();
        session.late = log->late.load();
    }
    munmap(memory, kFrameLogBytes);
    return good;
}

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

// The game a folder in Data/Frames is for. Empty while another start is still making the folder.
std::string GameOf(const fs::path& start) {
    std::string name;
    std::getline(std::ifstream(start / "game"), name);
    return name;
}

// Whether the `flatline` that made the folder still waits for its game.
bool Waiting(const fs::path& start) {
    const int lock = open((start / "game").c_str(), O_RDONLY | O_CLOEXEC);
    const bool waiting = lock >= 0 && flock(lock, LOCK_SH | LOCK_NB) != 0;
    if (lock >= 0) close(lock);
    return waiting;
}

} // namespace

Values LoadValues(const std::string& path) {
    Values values;
    std::ifstream in(path);
    for (std::string line; std::getline(in, line);) {
        const auto equals = line.find('=');
        if (equals != std::string::npos && equals > 0) values[line.substr(0, equals)] = line.substr(equals + 1);
    }
    return values;
}

bool SaveValues(const std::string& path, const Values& values) {
    std::error_code error;
    fs::create_directories(fs::path(path).parent_path(), error);
    const std::string fresh = path + ".new";
    {
        std::ofstream out(fresh, std::ios::trunc);
        for (const auto& [key, value] : values) out << key << '=' << value << '\n';
        if (!out.flush()) return false;
    }
    fs::rename(fresh, path, error);
    return !error;
}

bool RememberGame(const std::string& data, const KnownGame& game) {
    if (game.name.empty()) return false;
    return SaveValues(data + "/Games/" + fs::path(ProfilePath(data, game.name)).filename().string(),
                      {{"name", game.name}, {"started", std::to_string(game.started)}, {"anti-cheat", game.antiCheat}});
}

std::vector<KnownGame> KnownGames(const std::string& data) {
    std::vector<KnownGame> games;
    std::error_code error;
    for (const auto& file : fs::directory_iterator(data + "/Games", error)) {
        if (file.path().extension() != ".ini") continue;
        auto values = LoadValues(file.path().string());
        if (!values["name"].empty())
            games.push_back({values["name"], std::strtoll(values["started"].c_str(), nullptr, 10), values["anti-cheat"]});
    }
    std::sort(games.begin(), games.end(), [](const auto& a, const auto& b) {
        return a.started != b.started ? a.started > b.started : a.name < b.name;
    });
    return games;
}

// A folder per start holds one log per program that drew something (a launcher, the game); the one with the most frames
// is the game. A folder goes only after its report is written.
bool WriteReports(const std::string& data, bool write) {
    bool allDone = true;
    std::error_code error;
    for (const auto& start : fs::directory_iterator(data + "/Frames", error)) {
        std::error_code ignored;
        Session session;
        session.game = GameOf(start.path());
        if (session.game.empty() || Waiting(start.path())) continue;

        bool running = false;
        size_t logs = 0;
        for (const auto& file : fs::directory_iterator(start.path(), ignored)) {
            if (file.path().filename() == "game") continue;
            ++logs;
            const int fd = open(file.path().c_str(), O_RDONLY | O_CLOEXEC);
            if (fd < 0) continue;
            running = flock(fd, LOCK_SH | LOCK_NB) != 0;   // The program that draws holds the lock.
            Session one;
            const bool good = !running && ReadFrameLog(fd, one, kFrameLogCapacity);
            close(fd);
            if (running) break;
            if (!good || one.releasedNs.size() <= session.releasedNs.size()) continue;
            one.game = session.game;
            session = std::move(one);
        }
        if (running) { allDone = false; continue; }
        // Nothing drawn yet: a script may have started the game and ended before its first frame. Kept for a day.
        const auto made = fs::last_write_time(start.path(), ignored);
        if (logs == 0 && fs::file_time_type::clock::now() - made < std::chrono::hours(24)) continue;
        if (!write || session.releasedNs.size() < 100 || WriteReport(data, session)) fs::remove_all(start.path(), ignored);
    }
    return allDone;
}

Live ReadLive(const std::string& data, double seconds) {
    Live live;
    std::error_code error;
    for (const auto& start : fs::directory_iterator(data + "/Frames", error)) {
        const auto name = GameOf(start.path());
        if (name.empty() || !Waiting(start.path())) continue;
        live.game = name;
        // No lock is tried on the logs here: at that moment the game's own try would fail, and it would keep no log.
        std::vector<int64_t> times;
        std::error_code ignored;
        for (const auto& file : fs::directory_iterator(start.path(), ignored)) {
            if (file.path().filename() == "game") continue;
            const int fd = open(file.path().c_str(), O_RDONLY | O_CLOEXEC);
            if (fd < 0) continue;
            Session one;
            // The program that drew last: a launcher stops when its game starts.
            if (ReadFrameLog(fd, one, static_cast<size_t>(seconds * 1000)) && !one.releasedNs.empty() &&
                (times.empty() || one.releasedNs.back() > times.back()))
                times = std::move(one.releasedNs);
            close(fd);
        }
        timespec now{};
        clock_gettime(CLOCK_MONOTONIC, &now);
        const int64_t oldest = static_cast<int64_t>(now.tv_sec) * 1'000'000'000 + now.tv_nsec - static_cast<int64_t>(seconds * 1e9);
        for (size_t i = 1; i < times.size(); ++i)
            if (times[i - 1] >= oldest) live.frameMs.push_back(static_cast<float>(static_cast<double>(times[i] - times[i - 1]) / 1e6));
        if (!live.frameMs.empty()) break;   // Of two running games, the one that draws.
    }
    return live;
}

std::string Report::Row(const std::string& name) const {
    for (const auto& [label, value] : rows) if (label == name) return value;
    return "";
}

Report ParseReport(const std::string& fileName, const std::string& text) {
    Report report;
    report.file = fileName;
    report.when = fileName.substr(0, 19);
    std::istringstream in(text);
    std::getline(in, report.game);
    report.text = report.game + "\n";
    for (std::string line; std::getline(in, line);) {
        if (line.rfind(kGraphHeading, 0) == 0) {
            for (float ms; in >> ms;) report.graph.push_back(ms);
            break;
        }
        report.text += line + "\n";
        if (line.size() <= kReportLabelWidth || line[kReportLabelWidth - 1] != ' ' || line[0] == ' ') continue;
        const auto end = line.find_last_not_of(' ', kReportLabelWidth - 1);
        if (line.substr(0, end).find("  ") == std::string::npos)
            report.rows.emplace_back(line.substr(0, end + 1), line.substr(kReportLabelWidth));
    }
    while (report.text.size() > 1 && report.text.ends_with("\n\n")) report.text.pop_back();
    return report;
}

std::vector<Report> Reports(const std::string& data) {
    std::vector<Report> reports;
    std::error_code error;
    for (const auto& file : fs::directory_iterator(data + "/Reports", error)) {
        if (file.path().extension() != ".txt") continue;
        std::ifstream in(file.path());
        const std::string text{std::istreambuf_iterator<char>(in), {}};
        reports.push_back(ParseReport(file.path().filename().string(), text));
    }
    std::sort(reports.begin(), reports.end(), [](const auto& a, const auto& b) { return a.file > b.file; });
    return reports;
}

std::string SteamLine(const std::string& flatline) {
    std::string line = "\"";
    for (const char c : flatline) {
        if (c == '"' || c == '\\' || c == '$' || c == '`') line += '\\';
        line += c;
    }
    return line + "\" %command%";
}

std::string RemoveFlatline(const std::string& folder, bool keepData) {
    std::error_code error;
    if (!fs::exists(folder + "/flatline", error) || !fs::is_directory(folder + "/share", error))
        return "Flatline's own files aren't in " + folder + ".";
    for (const auto& start : fs::directory_iterator(folder + "/Data/Frames", error))
        if (Waiting(start.path())) return "Close " + GameOf(start.path()) + " first. Flatline is running in it.";
    std::vector<std::string> names{"window", "share", "README.md", "LICENSE.txt"};
    if (!keepData) names.push_back("Data");
    names.push_back("flatline");   // Last, so a removal that fails can be tried again.
    for (const auto& name : names) {
        fs::remove_all(folder + "/" + name, error);
        if (error) return "Couldn't delete " + folder + "/" + name + ": " + error.message() + ".";
    }
    fs::remove(folder, error);   // Only when nothing else is in it.
    return "";
}

} // namespace flatline::linux_app
