// Settings of features that moved from the Experimental build to Stable (EXPERIMENTAL.md).
//
// Experimental features keep their settings under "exp." keys in Flatline.ini. When a feature
// moves to Stable, its keys lose that prefix, and a file from an older version is read once with
// the old names. No Windows headers: unit tested on any platform.
#pragma once

#include <map>
#include <string>

#include "core/limiter_store.h"

namespace spikebuster::core {

// 1.88: in-game shortcuts and NVIDIA driver low latency. Prefer layered on DXGI swapchain moved
// too, but it has no setting any more: the noted old driver value says whether it is on.
inline constexpr wchar_t kDriverPacingSetting[] = L"driverpacing.on";
inline constexpr wchar_t kInGameKeysSetting[] = L"ingamekeys.on";
inline constexpr wchar_t kInGameCapUpSetting[] = L"ingamekeys.capup";
inline constexpr wchar_t kInGameCapDownSetting[] = L"ingamekeys.capdown";
inline constexpr wchar_t kInGameCapToggleSetting[] = L"ingamekeys.captoggle";
inline constexpr wchar_t kInGamePacingSetting[] = L"ingamekeys.pacing";

// `key` (lower case) is one of the settings above.
bool IsMovedSetting(const std::wstring& key);

// Gives settings saved under the old "exp." names their new ones; a value already under the new
// name wins. `wentBackToStable`: this is the Stable build and Stable was picked in About. Going
// back said it turned every experimental feature off, but the versions before 1.88 left the
// driver pacing and in-game shortcut switches on in the file, so those are dropped then.
void MoveTestedSettings(std::map<std::wstring, std::wstring>& settings, bool wentBackToStable);

// 2.11: "Let the NVIDIA driver pace Low latency" was one switch for every game; now NVIDIA is a
// choice in each game's Pacing row. With the switch on, games and the app-wide choice (`pacing`)
// on Low latency move to NVIDIA. True when the switch was in the file: save both after it.
bool MoveDriverPacing(std::map<std::wstring, std::wstring>& settings, GameRules& rules, int& pacing);

// Games without a pacing of their own used the app-wide choice (`pacing`) until Auto took its place.
// Games Flatline already knows keep it as their own; `pacing` goes to Smooth, its value from then on.
// True when something moved: save both after it.
bool MoveAppPacing(GameRules& rules, int& pacing);

} // namespace spikebuster::core
