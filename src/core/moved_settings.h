// Settings of features that moved from the Experimental build to Stable (EXPERIMENTAL.md).
//
// Experimental features keep their settings under "exp." keys in Flatline.ini. When a feature
// moves to Stable, its keys lose that prefix, and a file from an older version is read once with
// the old names. No Windows headers: unit tested on any platform.
#pragma once

#include <map>
#include <string>

namespace spikebuster::core {

// 1.88: in-game shortcuts, NVIDIA driver low latency and Prefer layered on DXGI swapchain.
inline constexpr wchar_t kPresentLayeredSetting[] = L"presentmethod.on";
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
// driver pacing and in-game shortcut switches on in the file, so those two are dropped then.
// (Prefer layered was turned off for real, so if it is on, the driver still has it.)
void MoveTestedSettings(std::map<std::wstring, std::wstring>& settings, bool wentBackToStable);

} // namespace spikebuster::core
