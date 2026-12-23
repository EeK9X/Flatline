#include "moved_settings.h"

#include <algorithm>
#include <iterator>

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

} // namespace spikebuster::core
