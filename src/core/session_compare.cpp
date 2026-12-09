#include "session_compare.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <map>

namespace spikebuster::core {
namespace {

std::vector<std::string> CsvFields(const std::string& line) {
    std::vector<std::string> fields;
    std::string field;
    bool quoted = false;
    for (size_t i = 0; i < line.size(); ++i) {
        const char c = line[i];
        if (quoted) {
            if (c == '"' && i + 1 < line.size() && line[i + 1] == '"') { field += '"'; ++i; }
            else if (c == '"') quoted = false;
            else field += c;
        } else if (c == '"') quoted = true;
        else if (c == ',') { fields.push_back(field); field.clear(); }
        else if (c != '\r') field += c;
    }
    fields.push_back(field);
    return fields;
}

bool Number(const std::string& text, double& out) {
    if (text.empty()) return false;
    char* end = nullptr;
    out = std::strtod(text.c_str(), &end);
    return end && *end == '\0' && std::isfinite(out);
}

double Median(std::vector<double> values) {
    if (values.empty()) return 0;
    std::sort(values.begin(), values.end());
    const size_t n = values.size();
    return n % 2 ? values[n / 2] : (values[n / 2 - 1] + values[n / 2]) / 2;
}

std::wstring Fixed(double value, int digits) {
    wchar_t text[32]{};
    std::swprintf(text, 32, L"%.*f", digits, value);
    return text;
}

// "better", "worse" or "about the same" for a value where lower is better.
int Direction(double before, double after, bool lowerIsBetter) {
    const double base = std::max(std::abs(before), 0.05);
    const double change = (after - before) / base;
    if (std::abs(change) < 0.15) return 0;
    return (change < 0) == lowerIsBetter ? 1 : -1;
}

} // namespace

std::vector<LoggedSession> ParseSessionLog(std::istream& in) {
    std::vector<LoggedSession> sessions;
    std::string line;
    if (!std::getline(in, line)) return sessions;
    const auto header = CsvFields(line);
    auto column = [&](const char* name) -> int {
        for (size_t i = 0; i < header.size(); ++i) if (header[i] == name) return static_cast<int>(i);
        return -1;
    };
    const int started = column("Started"), app = column("Application"), seconds = column("Seconds"),
              avg = column("AvgFps"), low = column("Low1PctFps"), spikes = column("Spikes");
    if (started < 0 || app < 0 || seconds < 0 || avg < 0 || low < 0 || spikes < 0) return sessions;
    const int needed = std::max({started, app, seconds, avg, low, spikes});
    while (std::getline(in, line)) {
        if (line.rfind("Started,", 0) == 0) continue;   // A header repeated after a version change.
        const auto f = CsvFields(line);
        if (static_cast<int>(f.size()) <= needed) continue;
        LoggedSession s;
        s.started = f[static_cast<size_t>(started)];
        s.application = f[static_cast<size_t>(app)];
        if (s.started.size() < 19 || s.application.empty()) continue;
        if (!Number(f[static_cast<size_t>(seconds)], s.seconds) || !Number(f[static_cast<size_t>(avg)], s.avgFps) ||
            !Number(f[static_cast<size_t>(low)], s.low1Fps) || !Number(f[static_cast<size_t>(spikes)], s.spikes)) continue;
        sessions.push_back(s);
    }
    return sessions;
}

std::vector<GameComparison> CompareBeforeAfter(const std::vector<LoggedSession>& sessions, const std::string& since) {
    struct Sides { std::vector<const LoggedSession*> before, after; };
    std::map<std::string, Sides> games;
    for (const auto& s : sessions) {
        if (s.seconds < kCompareMinSeconds || s.avgFps <= 0) continue;
        std::string key = s.application;
        for (auto& c : key) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        auto& g = games[key];
        (s.started < since ? g.before : g.after).push_back(&s);
    }
    std::vector<GameComparison> out;
    for (auto& [key, sides] : games) {
        if (sides.after.empty()) continue;
        auto newest = [](std::vector<const LoggedSession*>& list) {
            std::sort(list.begin(), list.end(), [](const LoggedSession* a, const LoggedSession* b) { return a->started > b->started; });
            if (list.size() > 10) list.resize(10);
        };
        newest(sides.before);
        newest(sides.after);
        auto rate = [](const std::vector<const LoggedSession*>& list) {
            std::vector<double> v;
            for (const auto* s : list) v.push_back(s->spikes * 60.0 / s->seconds);
            return Median(v);
        };
        auto share = [](const std::vector<const LoggedSession*>& list) {
            std::vector<double> v;
            for (const auto* s : list) v.push_back(std::clamp(s->low1Fps / s->avgFps, 0.0, 1.0));
            return Median(v);
        };
        GameComparison g;
        g.application = sides.after.front()->application;
        g.before = static_cast<int>(sides.before.size());
        g.after = static_cast<int>(sides.after.size());
        g.spikesPerMinBefore = rate(sides.before);
        g.spikesPerMinAfter = rate(sides.after);
        g.lowShareBefore = share(sides.before);
        g.lowShareAfter = share(sides.after);
        g.ready = g.before >= kCompareMinSessions && g.after >= kCompareMinSessions;
        out.push_back(g);
    }
    std::sort(out.begin(), out.end(), [](const GameComparison& a, const GameComparison& b) {
        if (a.ready != b.ready) return a.ready;
        return a.after > b.after;
    });
    return out;
}

std::wstring ComparisonLine(const GameComparison& g) {
    if (!g.ready) {
        auto sessions = [](int n) { return std::to_wstring(n) + (n == 1 ? L" session" : L" sessions"); };
        if (g.before < kCompareMinSessions)
            return L"Can't compare: Flatline logged " + sessions(g.before) + L" of a minute or longer before the change, and needs " +
                   std::to_wstring(kCompareMinSessions) + L".";
        const int more = kCompareMinSessions - g.after;
        return L"Play " + std::to_wstring(more) + (more == 1 ? L" more session" : L" more sessions") + L" of a minute or longer to compare.";
    }
    const int stutter = Direction(g.spikesPerMinBefore, g.spikesPerMinAfter, true);
    const int lows = Direction(g.lowShareBefore, g.lowShareAfter, false);
    std::wstring text = L"Stutters a minute: " + Fixed(g.spikesPerMinBefore, 1) + L" \u2192 " + Fixed(g.spikesPerMinAfter, 1) +
                        L"\n1% lows (share of average): " + Fixed(g.lowShareBefore * 100, 0) + L"% \u2192 " + Fixed(g.lowShareAfter * 100, 0) +
                        L"%\nOverall: ";
    if (stutter > 0 && lows >= 0) text += L"better.";
    else if (stutter < 0 && lows <= 0) text += L"worse.";
    else if (stutter == 0 && lows == 0) text += L"about the same.";
    else if (lows > 0 && stutter == 0) text += L"better.";
    else if (lows < 0 && stutter == 0) text += L"worse.";
    else text += L"mixed (one better, one worse).";
    return text;
}

} // namespace spikebuster::core
