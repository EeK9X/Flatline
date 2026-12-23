#include "linux/launch.h"

#include "core/anticheat.h"
#include "core/frame_analysis.h"
#include "linux/profile.h"

#include <algorithm>
#include <charconv>
#include <cstdio>
#include <filesystem>

namespace flatline::linux_app {

namespace core = spikebuster::core;
namespace fs = std::filesystem;

namespace {

bool ToNumber(const std::string& text, int& value) {
    const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), value);
    return error == std::errc{} && end == text.data() + text.size();
}

bool EndsWithExe(const std::string& text) {
    if (text.size() < 5) return false;
    const auto lower = core::LowerName(Widen(text.substr(text.size() - 4)));
    return lower == L".exe";
}

// Steam's numbers of games with Valve Anti-Cheat that run on Linux (Steam store, December 2026).
constexpr int kValveAntiCheatApps[]{10, 20, 30, 40, 50, 60, 70, 80, 240, 300, 320, 360, 440, 500, 550, 570, 730, 4000,
                                    17500, 17520, 222880, 224260, 1422450};

std::string BaseName(const std::string& path) {
    const auto slash = path.find_last_of("/\\");
    return slash == std::string::npos ? path : path.substr(slash + 1);
}

} // namespace

Options ParseOptions(const std::vector<std::string>& args) {
    Options o;
    const auto fail = [&](std::string why) { o.error = std::move(why); return o; };
    size_t i = 0;
    for (; i < args.size(); ++i) {
        const auto& arg = args[i];
        if (arg == "--") { ++i; break; }
        if (arg.empty() || arg[0] != '-') break;
        if (arg == "--help" || arg == "-h") { o.help = true; return o; }
        if (arg == "--version") { o.version = true; return o; }
        if (arg == "--allow-anti-cheat") { o.allowAntiCheat = true; continue; }
        if (arg != "--cap" && arg != "--refresh" && arg != "--game") return fail("Flatline doesn't know the option " + arg + ".");
        if (++i >= args.size()) return fail(arg + " needs a value after it.");
        const auto& value = args[i];
        if (arg == "--game") { o.game = BaseName(value); continue; }
        int number = 0;
        if (arg == "--cap") {
            if (value != "off" && (!ToNumber(value, number) || number < 10 || number > 1000))
                return fail("--cap takes a frame rate from 10 to 1000, or off.");
        } else {
            if (!ToNumber(value, number) || number < 30 || number > 1000)
                return fail("--refresh takes your screen's refresh rate in Hz, from 30 to 1000.");
            number = core::RecommendedCapFps(number);
        }
        o.setsCap = true;
        o.capFps = number;
    }
    o.command.assign(args.begin() + static_cast<std::ptrdiff_t>(std::min(i, args.size())), args.end());
    if (!o.game.empty() && !o.command.empty()) return fail("--game changes a cap and starts nothing, so leave out the command after it.");
    if (!o.game.empty() && !o.setsCap) return fail("--game needs --cap or --refresh with it.");
    if (o.game.empty() && o.command.empty()) o.help = true;
    return o;
}

Game FindGame(const std::vector<std::string>& command) {
    Game game;
    for (const auto& word : command)
        if (word.rfind("AppId=", 0) == 0) { ToNumber(word.substr(6), game.steamAppId); break; }
    // The first Windows program is the one Proton or Wine runs. Later words are the game's own options.
    const auto windows = std::find_if(command.begin(), command.end(), EndsWithExe);
    if (windows != command.end()) {
        game.path = *windows;
    } else {
        // A Linux game: step over the programs that only start the next one. Never past the game itself, whose
        // own options may hold anything.
        auto word = command.begin();
        while (word != command.end()) {
            const auto name = BaseName(*word);
            if (name == "reaper" || name == "steam-launch-wrapper" || name == "_v2-entry-point" ||
                name == "scout-on-soldier-entry-point-v2" || name == "gamescope") {
                const auto dashes = std::find(word, command.end(), "--");
                if (dashes == command.end()) break;
                word = dashes + 1;
            } else if (name == "env" || name == "gamemoderun" || name == "mangohud") {
                ++word;
                while (word != command.end() && word->find('=') != std::string::npos) ++word;
            } else break;
        }
        if (word != command.end()) game.path = *word;
    }
    game.name = BaseName(game.path);
    return game;
}

std::string LocalPath(const std::string& path, const std::string& winePrefix) {
    if (path.size() < 2 || path[1] != ':') return path.find('\\') == std::string::npos ? path : "";
    std::string drive(1, static_cast<char>(path[0] | 0x20)), rest = path.substr(2);
    std::replace(rest.begin(), rest.end(), '\\', '/');
    const std::string local = winePrefix + "/dosdevices/" + drive + ":" + rest;
    std::error_code error;
    return fs::is_directory(fs::path(local).parent_path(), error) ? fs::canonical(fs::path(local).parent_path(), error).string() + "/" + BaseName(local) : "";
}

std::string FindAntiCheat(const Game& game) {
    // Games with Valve Anti-Cheat leave no files to find, and run on Linux under names the Windows list doesn't have.
    for (const int id : kValveAntiCheatApps)
        if (game.steamAppId == id) return "Valve Anti-Cheat";

    std::vector<std::wstring> names;
    std::error_code error;
    fs::path folder = fs::absolute(game.path, error).parent_path();
    for (int level = 0; level < 4 && folder.has_relative_path(); ++level, folder = folder.parent_path()) {
        if (folder.filename() == "common") break;   // Steam's folder of all games: the others' files say nothing about this one.
        for (fs::directory_iterator entry(folder, fs::directory_options::skip_permission_denied, error), end; !error && entry != end; entry.increment(error))
            names.push_back(Widen(entry->path().filename().string()));
    }
    return Narrow(core::DetectAntiCheat(Widen(game.name), {}, names));
}

std::string SessionReport(const Session& session) {
    core::FrameAnalyzer analyzer;
    analyzer.SetQpcFrequency(1'000'000'000);
    for (size_t i = 1; i < session.releasedNs.size(); ++i) {
        core::FrameRecord frame;
        frame.presentQpc = static_cast<uint64_t>(session.releasedNs[i]);
        frame.swapChain = 1;
        frame.msBetweenPresents = static_cast<float>(static_cast<double>(session.releasedNs[i] - session.releasedNs[i - 1]) / 1e6);
        // When the screen showed the frame isn't known here, so flatness and spikes are those of the frames as sent.
        frame.msBetweenDisplayChange = frame.msBetweenPresents;
        frame.msUntilDisplayed = 0.001f;
        analyzer.Add(frame);
    }
    const auto s = analyzer.Stats();
    std::string out;
    const auto line = [&out](const char* format, auto... values) {
        char text[256];
        std::snprintf(text, sizeof text, format, values...);
        out += text;
        out += '\n';
    };
    out += session.game + "\n\n";
    if (session.capFps > 0) line("Cap                 %.0f fps", session.capFps);
    else out += "Cap                 none\n";
    line("Average             %.1f fps", s.avgFps);
    line("1%% low              %.1f fps", s.low1Fps);
    line("0.1%% low            %.1f fps", s.low01Fps);
    line("Typical frame       %.2f ms", s.p50FrameTimeMs);
    line("Longest frame       %.2f ms", s.maxFrameTimeMs);
    line("Even frames         %.1f%% (within 0.5 ms of the ones around them)", s.flatnessPct);
    line("Spikes              %zu", s.spikes);
    if (session.paced) line("Late for the cap    %.2f%% of frames", 100.0 * static_cast<double>(session.late) / static_cast<double>(session.paced));
    if (s.pauses) line("Pauses left out     %zu (%.0f s: loading, menus)", s.pauses, s.pauseSeconds);
    line("Frames              %zu in %.0f s", s.frames, s.seconds);
    out += "\nTimes are when the game's frames were sent to the screen. When the screen showed them isn't measured on Linux yet.\n";
    // For the graph in the window. The longest of each part, so no spike is lost.
    const size_t frames = session.releasedNs.empty() ? 0 : session.releasedNs.size() - 1, parts = std::min<size_t>(frames, 240);
    if (parts) out += "\nLongest frame in each of " + std::to_string(parts) + " equal parts, in ms:\n";
    for (size_t part = 0; part < parts; ++part) {
        int64_t longest = 0;
        for (size_t i = part * frames / parts; i < (part + 1) * frames / parts; ++i)
            longest = std::max(longest, session.releasedNs[i + 1] - session.releasedNs[i]);
        char number[32];
        std::snprintf(number, sizeof number, "%.2f%c", static_cast<double>(longest) / 1e6, part + 1 == parts ? '\n' : ' ');
        out += number;
    }
    return out;
}

} // namespace flatline::linux_app
