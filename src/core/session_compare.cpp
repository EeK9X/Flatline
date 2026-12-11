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
    // Columns come from the newest header line above each row: a version that adds columns
    // writes its header again below the older rows (SessionLogNeedsHeader).
    int started = -1, app = -1, seconds = -1, avg = -1, low = -1, spikes = -1, uneven = -1, needed = 0;
    auto readHeader = [&](const std::string& text) {
        const auto header = CsvFields(text);
        auto column = [&](const char* name) -> int {
            for (size_t i = 0; i < header.size(); ++i) if (header[i] == name) return static_cast<int>(i);
            return -1;
        };
        started = column("Started"); app = column("Application"); seconds = column("Seconds");
        avg = column("AvgFps"); low = column("Low1PctFps"); spikes = column("Spikes"); uneven = column("UnevenPacing");
        needed = std::max({started, app, seconds, avg, low, spikes});
        return started >= 0 && app >= 0 && seconds >= 0 && avg >= 0 && low >= 0 && spikes >= 0;
    };
    if (!readHeader(line)) return sessions;
    while (std::getline(in, line)) {
        if (line.rfind("Started,", 0) == 0) {
            if (!readHeader(line)) return sessions;
            continue;
        }
        const auto f = CsvFields(line);
        if (static_cast<int>(f.size()) <= needed) continue;
        LoggedSession s;
        s.started = f[static_cast<size_t>(started)];
        s.application = f[static_cast<size_t>(app)];
        if (s.started.size() < 19 || s.application.empty()) continue;
        if (!Number(f[static_cast<size_t>(seconds)], s.seconds) || !Number(f[static_cast<size_t>(avg)], s.avgFps) ||
            !Number(f[static_cast<size_t>(low)], s.low1Fps) || !Number(f[static_cast<size_t>(spikes)], s.spikes)) continue;
        if (uneven >= 0 && static_cast<int>(f.size()) > uneven && !Number(f[static_cast<size_t>(uneven)], s.uneven)) s.uneven = -1;
        sessions.push_back(s);
    }
    return sessions;
}

bool SessionLogNeedsHeader(std::istream& in, const std::string& header) {
    std::string line, last;
    while (std::getline(in, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (line.rfind("Started,", 0) == 0) last = line;
    }
    std::string want = header;
    while (!want.empty() && (want.back() == '\n' || want.back() == '\r')) want.pop_back();
    return last != want;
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
        auto unevenRate = [](const std::vector<const LoggedSession*>& list) {
            std::vector<double> v;
            for (const auto* s : list) {
                if (s->uneven < 0) return -1.0;   // Logged before 1.61: unknown.
                v.push_back(s->uneven * 60.0 / s->seconds);
            }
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
        g.unevenPerMinBefore = unevenRate(sides.before);
        g.unevenPerMinAfter = unevenRate(sides.after);
        g.unevenKnown = g.unevenPerMinBefore >= 0 && g.unevenPerMinAfter >= 0 && !sides.before.empty();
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
    const int uneven = g.unevenKnown ? Direction(g.unevenPerMinBefore, g.unevenPerMinAfter, true) : 0;
    std::wstring text = L"Stutters a minute: " + Fixed(g.spikesPerMinBefore, 1) + L" \u2192 " + Fixed(g.spikesPerMinAfter, 1);
    if (g.unevenKnown) text += L"\nUneven pacing a minute: " + Fixed(g.unevenPerMinBefore, 1) + L" \u2192 " + Fixed(g.unevenPerMinAfter, 1);
    text += L"\n1% lows (share of average): " + Fixed(g.lowShareBefore * 100, 0) + L"% \u2192 " + Fixed(g.lowShareAfter * 100, 0) +
            L"%\nOverall: ";
    // Better when something improved and nothing got worse; worse the other way round.
    const bool better = stutter > 0 || lows > 0 || uneven > 0;
    const bool worse = stutter < 0 || lows < 0 || uneven < 0;
    if (better && !worse) text += L"better.";
    else if (worse && !better) text += L"worse.";
    else if (!better && !worse) text += L"about the same.";
    else text += L"mixed (one better, one worse).";
    return text;
}

} // namespace spikebuster::core
