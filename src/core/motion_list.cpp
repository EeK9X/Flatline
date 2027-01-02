#include "core/motion_list.h"

#include "core/gsync.h"
#include "core/text.h"

#include <algorithm>
#include <cmath>

namespace spikebuster::core {

std::vector<MotionListGame> MotionGameList(const GameRules& rules, const std::wstring& onTop, MotionSort sort, MotionShow show) {
    struct Row { MotionListGame game; int key; };
    std::vector<Row> rows;   // By name already: the rules are kept in that order.
    const auto top = LowerName(onTop);
    for (const auto& [exe, rule] : rules.All()) {
        const bool on = rule.motionMode != 0;
        if ((!on && rule.motionKept == 0) || exe == top) continue;
        if (show != MotionShow::All && on != (show == MotionShow::On)) continue;
        rows.push_back({{exe, rule.name.empty() ? exe : rule.name, on ? rule.motionMode : rule.motionKept, on}, sort == MotionSort::LastPlayed ? rule.lastPlayed : sort == MotionSort::Added ? rule.motionAdded : 0});
    }
    std::stable_sort(rows.begin(), rows.end(), [](const Row& a, const Row& b) { return a.key > b.key; });
    std::vector<MotionListGame> games;
    for (auto& row : rows) games.push_back(std::move(row.game));
    return games;
}

const wchar_t* MotionSortName(MotionSort sort) { return sort == MotionSort::Name ? L"A to Z" : sort == MotionSort::Added ? L"Date added" : L"Last played"; }
const wchar_t* MotionShowName(MotionShow show) { return show == MotionShow::On ? L"On" : show == MotionShow::Off ? L"Off" : L"All games"; }

std::wstring MotionListText(MotionSort sort, MotionShow show) {
    const std::wstring text = std::wstring(L"Sort by: ") + MotionSortName(sort);
    return show == MotionShow::All ? text : text + L" · Show: " + MotionShowName(show);
}

void SetMotionModeIn(GameRule& rule, int mode, int nowMinutes) {
    if (mode == 0 && rule.motionMode == 0) return;
    if (mode != 0 && rule.motionAdded == 0) rule.motionAdded = nowMinutes;
    rule.motionKept = mode != 0 ? mode : rule.motionMode;
    rule.motionMode = mode;
}

bool MotionOffWhereItWas(GameRules& rules, bool all) {
    bool changed = false;
    const auto saved = rules.All();
    for (const auto& [exe, rule] : saved) {
        auto now = rule;
        if (all && now.motionMode) now.motionKept = std::exchange(now.motionMode, 0);
        for (int* mode : {&now.motionMode, &now.motionKept}) if (*mode == static_cast<int>(MotionMode::Pulsar)) *mode = 0;
        if (now.motionMode == rule.motionMode && now.motionKept == rule.motionKept) continue;
        rules.Set(exe, now);
        changed = true;
    }
    return changed;
}

bool AnyMotionOn(const GameRules& rules) {
    return std::any_of(rules.All().begin(), rules.All().end(), [](const auto& game) { return game.second.motionMode != 0; });
}

std::wstring MotionRunningText(MotionMode mode, int contentMilliHz, double ratio, double hz, bool anyRate, double gameFps) {
    const std::wstring at = hz > 0 ? L" at " + FormatFps(hz) + L" Hz" : std::wstring();
    if (!MotionStrobes(mode)) {
        std::wstring text = mode == MotionMode::Display ? L"A new picture for every flash" : L"A new picture on every refresh";
        if (gameFps > 0) text += L", from the game's " + FormatFps(std::round(gameFps)) + L" fps";
        return text + at;
    }
    const auto rate = FormatFps(contentMilliHz / 1000.0);
    return anyRate ? rate + L" flashes a second, one every " + FormatFps(ratio) + L" refreshes" + at : rate + L" fps, " + FormatFps(ratio) + L" refreshes each" + at;
}

std::wstring MotionGsyncShort(bool nvidia, bool on, bool fixed) {
    return !nvidia || !on ? std::wstring() : fixed ? L"G-SYNC off" : L"G-SYNC on";
}

std::wstring MotionGsyncAction(bool nvidia, bool on, bool fixed, bool cantRun, int64_t gsyncAppAtStart) {
    if (!nvidia) return {};
    if (on && fixed) return MotionNeedsGameRestart(gsyncAppAtStart, fixed) ? L"Restart the game to finish turning G-SYNC off." : L"";
    if (!fixed && (!on || cantRun)) return gsyncAppAtStart == 4 ? L"Restart the game to get G-SYNC back." : L"";   // 4: it started with fixed refresh.
    return on ? L"G-SYNC is still on for this game. Turn motion clarity off and on again to turn it off." : L"";
}

std::wstring MotionGsyncTip(bool nvidia, bool on, bool fixed, bool byMotion, bool cantRun) {
    if (!nvidia || !on) return {};
    if (fixed) return byMotion ? L"G-SYNC comes back when you turn Motion clarity off." : L"You turned G-SYNC off for this game in G-SYNC > Flicker fix.";
    return cantRun ? L"Flatline leaves G-SYNC on in this game." : L"";
}

} // namespace spikebuster::core
