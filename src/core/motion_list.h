// The games of the Motion tab (2.25): which ones its list shows, in what order, and the words around it.
#pragma once

#include "core/limiter_store.h"
#include "core/motion.h"

#include <string>
#include <vector>

namespace spikebuster::core {

enum class MotionSort { LastPlayed, Name, Added, Count };
enum class MotionShow { All, On, Off, Count };

struct MotionListGame {
    std::wstring exe;
    std::wstring name;   // The exe as Windows writes it.
    int mode = 0;        // The one it runs with, or had before it was turned off.
    bool on = false;
};

// Every game motion clarity was turned on in once, without the one on top of the tab.
std::vector<MotionListGame> MotionGameList(const GameRules& rules, const std::wstring& onTop, MotionSort sort, MotionShow show);
// "Sort by: Last played", or "Sort by: Last played · Show: On".
std::wstring MotionListText(MotionSort sort, MotionShow show);
const wchar_t* MotionSortName(MotionSort sort);
const wchar_t* MotionShowName(MotionShow show);

// Turns motion clarity on with `mode`, or off with 0. The mode is kept for the next time.
void SetMotionModeIn(GameRule& rule, int mode, int nowMinutes);
// 2.25: each game has its own switch and there is none for all games. `all`: that one was off, so every game stays off and
// keeps its mode. Either way the Pulsar-style mode (3), which is no longer offered, goes.
bool MotionOffWhereItWas(GameRules& rules, bool all);
bool AnyMotionOn(const GameRules& rules);

// How the game on top is shown now, for the status line's tooltip, without its period: "60 fps, 2 refreshes each at 120 Hz".
std::wstring MotionRunningText(MotionMode mode, int contentMilliHz, double ratio, double hz, bool anyRate, double gameFps);

// G-SYNC in the status line of a game: "G-SYNC off", or nothing to say.
std::wstring MotionGsyncShort(bool nvidia, bool on, bool fixed);
// What the user has to do about it, or empty.
std::wstring MotionGsyncAction(bool nvidia, bool on, bool fixed, bool cantRun, int64_t gsyncAppAtStart);
// The rest, for the tooltip.
std::wstring MotionGsyncTip(bool nvidia, bool on, bool fixed, bool byMotion, bool cantRun);

} // namespace spikebuster::core
