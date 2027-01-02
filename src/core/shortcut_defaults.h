#pragma once

// Default keyboard shortcuts (1.63), and how saved ones move to them.
//
// Up to 1.61 the overlay was Ctrl+Alt+R and motion clarity Ctrl+Alt+M: three
// keys each, and Ctrl+Alt+M is the NVIDIA app's microphone shortcut. From 1.63
// they are Alt+F and Alt+M. Alt and a letter opens a menu in most Windows
// apps (Alt+F: File), so Flatline takes these two only while a game is in
// front; everywhere else the keys stay the app's own. None of the common game
// tools uses them by default: NVIDIA (Alt+Z, Alt+R, Alt+F1 to F12), AMD
// (Alt+R, Alt+Z, Ctrl+Shift and a letter), Steam (Shift+Tab, F12), Xbox Game
// Bar (Win+G, Win+Alt and a key), Discord (Shift+`).

#include <algorithm>
#include <cwctype>
#include <initializer_list>
#include <string>

namespace spikebuster::core {

constexpr const wchar_t* kOverlayShortcut = L"Alt+F";
constexpr const wchar_t* kMotionShortcut = L"Alt+M";
// 2.24: opens Flatline over the game, and goes back to it. Not among the keys above or Phosphor's (Ctrl+F5 to Ctrl+F11).
constexpr const wchar_t* kOpenShortcut = L"Alt+O";
constexpr const wchar_t* kOverlayShortcut161 = L"Ctrl+Alt+R";
constexpr const wchar_t* kMotionShortcut161 = L"Ctrl+Alt+M";
// Saved as shortcutDefaults: 2 once the 1.63 defaults were applied.
constexpr int kShortcutDefaultsVersion = 2;

// The same keys, whatever the spacing and case ("ctrl + alt + r"). The order of the keys is the app's own.
inline std::wstring ShortcutKey(std::wstring text) {
    text.erase(std::remove_if(text.begin(), text.end(), [](wchar_t c) { return std::iswspace(c) != 0; }), text.end());
    std::transform(text.begin(), text.end(), text.begin(), [](wchar_t c) { return static_cast<wchar_t>(std::towlower(c)); });
    return text;
}

// A shortcut saved by an older version: still the old default (never changed
// by the user) moves to the new default, unless one of the user's other
// shortcuts already uses those keys. Anything else is the user's choice and stays.
inline std::wstring UpgradeShortcut(const std::wstring& saved, int savedDefaultsVersion, const wchar_t* oldDefault, const wchar_t* newDefault,
                                    std::initializer_list<std::wstring> others) {
    if (savedDefaultsVersion >= kShortcutDefaultsVersion || ShortcutKey(saved) != ShortcutKey(oldDefault)) return saved;
    for (const auto& other : others)
        if (ShortcutKey(other) == ShortcutKey(newDefault)) return saved;
    return newDefault;
}

// The default of a shortcut that is new in this version: none when one of the user's own shortcuts has those keys.
inline std::wstring NewShortcut(const wchar_t* keys, std::initializer_list<std::wstring> others) {
    for (const auto& other : others)
        if (ShortcutKey(other) == ShortcutKey(keys)) return {};
    return keys;
}

} // namespace spikebuster::core
