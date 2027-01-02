// Which apps Flatline treats as games (1.20). Flatline runs in the background all
// the time, so the overlay, measuring and the limiter must only follow games:
// Windows itself, browsers, launchers, chat, media players, overlay and capture
// tools, office and creative apps are never treated as games.
//
// Order of the rules, first match wins:
//   1. "Never ignored" (the user's own list).
//   2. "Ignored apps" (the user's own list).
//   3. Built-in games: emulators, which show no other sign of a game (1.21).
//   4. The built-in list below, by file name.
//   5. Anything that runs from the Windows folder.
// An app that passes still has to look like a game (full screen, a saved game
// profile, or a 3D runtime plus signs of a game): see LooksLikeWindowedGame.
#pragma once

#include <string>
#include <vector>

namespace spikebuster::core {

enum class AppVerdict {
    Unlisted,        // On no list: Flatline decides from the window and its 3D runtime.
    UserAllowed,     // "Never ignored".
    UserBlocked,     // "Ignored apps".
    BuiltInGame,     // On the built-in list of emulators (1.21).
    BuiltIn,         // On the built-in list.
    WindowsFolder,   // Runs from the Windows folder (Explorer, Settings, Task Manager...).
};

inline bool IsBlocked(AppVerdict verdict) {
    return verdict == AppVerdict::UserBlocked || verdict == AppVerdict::BuiltIn || verdict == AppVerdict::WindowsFolder;
}

// Short reason for the diagnostics report: "built-in list (Browsers)".
std::wstring VerdictText(AppVerdict verdict, const std::wstring& exe);

struct BlockCategory {
    const wchar_t* name;                  // "Browsers"
    std::vector<const wchar_t*> apps;     // Lower-case file names.
};

const std::vector<BlockCategory>& BuiltInBlocklist();
size_t BuiltInBlockCount();

// The category of a built-in entry ("Browsers"), or null. `exe` may be a path; case is ignored.
const wchar_t* BuiltInCategory(const std::wstring& exe);
inline bool IsBuiltInBlocked(const std::wstring& exe) { return BuiltInCategory(exe) != nullptr; }

// `exePath` is the full path of the program when known (else just its name).
// `windowsFolder` is C:\Windows or wherever Windows lives (empty: rule 4 is off).
// The user lists hold lower-case file names (SplitList).
AppVerdict ClassifyApp(const std::wstring& exePath, const std::wstring& windowsFolder,
                       const std::vector<std::wstring>& userBlocked, const std::vector<std::wstring>& userAllowed);

// Settings from before 1.20 kept a few defaults in the user's own list; they are
// built in now. Returns the list without built-in entries and without repeats,
// in the user's order, joined with ", ".
std::wstring WithoutBuiltIns(const std::wstring& list);

// The built-in list as dialog text: one "- Browsers: chrome, msedge, ..." line per group (names without .exe).
std::wstring BuiltInListText();

// Emulators: always games, although they load no game library (1.21).
const std::vector<const wchar_t*>& BuiltInGames();
bool IsBuiltInGame(const std::wstring& exe);

// How sure Flatline is that a program is a game, from where it is installed and
// the DLLs it has loaded (1.21). Desktop apps load Direct3D too, just to draw
// their windows, so a 3D runtime alone is no longer enough.
//   Strong: a game-store folder (Steam, Epic, GOG, Xbox, EA, Ubisoft, Riot,
//           Amazon), a game SDK (Steam, Epic Online Services, GOG Galaxy,
//           Xbox GDK, Discord Game SDK), an engine (Unity, Unreal Shipping), or
//           an upscaler (DLSS, Streamline, FSR, XeSS).
//   Weak:   gamepad or game-audio libraries (XInput, DirectInput 8, GameInput,
//           SDL, FMOD, OpenAL, XAudio 2.7, Bink, PhysX). Browsers and Electron
//           apps load XInput for gamepads, so it takes two of these.
enum class GameEvidence { None, Weak, Strong };
struct GameSignals {
    GameEvidence evidence = GameEvidence::None;
    int weak = 0;               // Weak signs found (distinct).
    std::wstring sign;          // The first sign found, for the report: "steam_api64.dll".
};
// `exePath` may be a bare name (then folders give no sign); `modules` are names or paths.
GameSignals FindGameSignals(const std::wstring& exePath, const std::vector<std::wstring>& modules);

// A 3D runtime is loaded: Direct3D 8-12, Vulkan or OpenGL.
bool HasGraphicsRuntime(const std::vector<std::wstring>& modules);

// Whether a window that doesn't fill its monitor is worth measuring as a game:
// not a built-in desktop app, a 3D runtime loaded, and one strong or two weak
// signs of a game (FindGameSignals). Built-in games (emulators) only need the runtime.
bool LooksLikeWindowedGame(const std::wstring& exePath, const std::vector<std::wstring>& modules);

// A list setting's names as they were written ("a.exe, B.exe", or one per line).
std::vector<std::wstring> ListItems(const std::wstring& list);
// Toggles a name in a list setting ("a.exe, b.exe"): removes it when present
// (any case), else appends it. Returns true when it was added.
bool ToggleListItem(std::wstring& list, const std::wstring& name);

} // namespace spikebuster::core
