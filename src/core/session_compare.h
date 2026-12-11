// Before/after comparison (1.48, Experimental; EXPERIMENTAL.md). Nothing is recorded for
// it: Flatline already writes one line per game session to Data\sessions.csv. This reads
// those lines and compares each game's sessions before an experimental change with the
// sessions after it.
#pragma once

#include <istream>
#include <string>
#include <vector>

namespace spikebuster::core {

struct LoggedSession {
    std::string started;      // "2026-12-06 21:14:03", local time
    std::string application;  // "game.exe"
    double seconds = 0;
    double avgFps = 0;
    double low1Fps = 0;
    double spikes = 0;
    double uneven = -1;       // Uneven-pacing episodes (1.61); -1 when the line has none.
};

// Reads sessions.csv by its header names. Lines that don't parse are skipped.
std::vector<LoggedSession> ParseSessionLog(std::istream& in);

// True when the log's newest header line differs from `header` (or there is none), so the
// caller appends `header` before the next row. Older rows keep their own columns.
bool SessionLogNeedsHeader(std::istream& in, const std::string& header);

constexpr int kCompareMinSessions = 3;       // On each side.
constexpr double kCompareMinSeconds = 60;    // Shorter sessions (menus, crashes) don't count.

struct GameComparison {
    std::string application;
    int before = 0, after = 0;                // Sessions that count, on each side.
    double spikesPerMinBefore = 0, spikesPerMinAfter = 0;     // Medians.
    double lowShareBefore = 0, lowShareAfter = 0;             // 1% low as a share of the average, medians.
    double unevenPerMinBefore = -1, unevenPerMinAfter = -1;   // Medians; -1 when a session predates 1.61.
    bool unevenKnown = false;                 // Every counted session on both sides logged it.
    bool ready = false;                       // Enough sessions on both sides.
};

// `since`: the change's local time in the log's format. Games with no session after it are left out.
// The newest 10 sessions on each side count, so an old setup long ago doesn't weigh in.
std::vector<GameComparison> CompareBeforeAfter(const std::vector<LoggedSession>& sessions, const std::string& since);

// Three or four short lines: stutters a minute, uneven pacing a minute (when known), 1% lows as a share of the average, and the overall verdict.
// Changes under 15% read as "about the same".
std::wstring ComparisonLine(const GameComparison& game);

} // namespace spikebuster::core
