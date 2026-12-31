#include "moved_settings.h"

#include <algorithm>
#include <iterator>

#include "core/driver_pacing.h"

namespace spikebuster::core {

namespace {
struct MovedSetting { const wchar_t* name; bool isSwitch; };   // The old name is "exp." + name.
constexpr MovedSetting kMoved[]{
    {kDriverPacingSetting, true}, {kInGameKeysSetting, true},
    {kInGameCapUpSetting, false}, {kInGameCapDownSetting, false}, {kInGameCapToggleSetting, false}, {kInGamePacingSetting, false},
};
}

bool IsMovedSetting(const std::wstring& key) {
    return std::any_of(std::begin(kMoved), std::end(kMoved), [&](const MovedSetting& m) { return key == m.name; });
}

void MoveTestedSettings(std::map<std::wstring, std::wstring>& settings, bool wentBackToStable) {
    settings.erase(L"exp.presentmethod.on");   // The noted old driver value says it now.
    for (const auto& moved : kMoved) {
        const auto old = settings.find(std::wstring(L"exp.") + moved.name);
        if (old == settings.end()) continue;
        if (!(moved.isSwitch && wentBackToStable)) settings.emplace(moved.name, old->second);
        settings.erase(old);
    }
}

bool MoveDriverPacing(std::map<std::wstring, std::wstring>& settings, GameRules& rules, int& pacing) {
    const auto found = settings.find(kDriverPacingSetting);
    if (found == settings.end()) return false;
    const bool on = found->second == L"1";
    settings.erase(found);
    if (!on) return true;
    if (pacing == kPacingLowLatency) pacing = kPacingNvidia;
    const auto all = rules.All();
    for (auto [exe, rule] : all)
        if (rule.pacing == kPacingLowLatency) { rule.pacing = kPacingNvidia; rules.Set(exe, rule); }
    return true;
}

bool MoveAppPacing(GameRules& rules, int& pacing) {
    if (pacing == kPacingSmooth) return false;
    const auto all = rules.All();
    for (auto [exe, rule] : all)
        if (rule.pacing == kPacingAuto) { rule.pacing = pacing; rules.Set(exe, rule); }
    pacing = kPacingSmooth;
    return true;
}

} // namespace spikebuster::core
