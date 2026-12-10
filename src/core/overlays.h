// Flatline core: other overlays and frame tools running beside a game, and
// whether each one actually gets in the way.
//
// Sorted into three groups:
//   Conflict - another frame limiter or frame generator working on the same
//              frames as Flatline's cap (RTSS with a limit set, Special K,
//              Lossless Scaling). Only these are offered to close.
//   Latency  - an overlay window drawn on top of the game while Flatline
//              measures a composed (slower) display path. Worded as "possibly".
//   Info     - everything else that was seen (ReShade, Steam overlay, OBS...).
//              Listed in the check and the report, never warned about.
//
// Nothing here closes or changes anything; it only decides what to say.
// No Windows headers.
#pragma once

#include <map>
#include <optional>
#include <set>
#include <string>
#include <vector>

namespace spikebuster::core {

enum class OverlayId {
    Rtss, Afterburner, SpecialK, LosslessScaling, SteamOverlay, DiscordOverlay, NvidiaOverlay,
    GameBar, ObsCapture, Reshade, OptiScaler, Overwolf, Medal, WallpaperEngine, Nahimic,
    // 1.47: more overlays seen inside the game, and Windows/Steam extras that cost frame time.
    EpicOverlay, EaOverlay, UbisoftOverlay, GogOverlay, NvidiaCapture, AmdOverlay, SteamFossilize,
    FaultTolerantHeap, GameModeList, SensorApps,
    // OLED text-fringing fixes (a desktop copy over the screen, or text hooks inside every app).
    OledTextFix, PureType, MacType,
    Phosphor,   // 1.56: EeK's CRT filter app, with what its filter costs per frame.
};

enum class OverlayKind { Conflict, Latency, Info };

// "RTSS", "Steam overlay": the name people know it by.
std::wstring OverlayName(OverlayId id);

// A running process that is one of the tools, by its lower-case exe name.
std::optional<OverlayId> OverlayFromProcess(const std::wstring& exeLower);

// A window owned by this process, sitting over the game, is an overlay window.
std::optional<OverlayId> OverlayFromWindowProcess(const std::wstring& exeLower);

// A DLL loaded in the game. `fileLower` is the lower-case file name (no folder).
// `productLower` is the file's lower-case product name or description, read
// only for proxy DLLs outside the Windows folder (see IsProxyDllName); empty
// otherwise. dxgi.dll from a game folder is ReShade only if its file says so:
// Special K, OptiScaler and DXVK use the same names.
std::optional<OverlayId> OverlayFromModule(const std::wstring& fileLower, const std::wstring& productLower);

// The same from the DLL's whole lower-case path: also knows overlays whose file
// name alone is too common (Ubisoft Connect's overlay64.dll).
std::optional<OverlayId> OverlayFromModulePath(const std::wstring& pathLower, const std::wstring& productLower);

// Apps that read hardware sensors or drive RGB lighting in the background
// (iCUE, Armoury Crate, SignalRGB...): the name people know them by, from the
// lower-case exe name. Known on some PCs to cause frame-time spikes.
std::optional<std::wstring> SensorAppFromProcess(const std::wstring& exeLower);

// True when a process environment block ("NAME=value\0...\0\0", as read from
// the game) turns on Steam Fossilize's every-frame recording
// (STEAM_FOSSILIZE_PIPELINE_USE_DUMP_PATH set to a non-empty value).
bool FossilizeEveryFrame(const std::wstring& environmentBlock);

// True when Windows' Fault Tolerant Heap list (the value names under
// HKLM\SOFTWARE\Microsoft\FTH\State, full program paths) holds this game.
bool FthListsGame(const std::vector<std::wstring>& fthPaths, const std::wstring& gamePath);

// DLL names that mods load as (dxgi.dll, d3d11.dll...). Worth reading the
// file's product name when they load from outside the Windows folder.
bool IsProxyDllName(const std::wstring& fileLower);

// A DLL load worth re-reading the game's module list for: an overlay, a
// proxy DLL or an upscaler. Everything else a game loads is ignored.
bool IsWatchedModuleName(const std::wstring& fileLower);
// Phosphor's filter modules (EeK's CRT filter app): the latency comparison reads its status block.
bool IsPhosphorModuleName(const std::wstring& fileLower);

struct OverlayState {
    std::set<OverlayId> processes;      // Running processes.
    std::set<OverlayId> modules;        // Loaded inside the game.
    std::set<OverlayId> windowsOverGame;
    bool modulesReadable = true;        // False when anti-cheat blocks reading the game.
    bool composed = false;              // Flatline measures a composed display path.
    int rtssLimitFps = -1;              // RTSS frame limit for this game; 0 none, -1 unknown.
    std::set<std::wstring> sensorApps;  // Background sensor/RGB apps running (display names).
    bool fossilizeEveryFrame = false;   // Steam Fossilize records every frame in this game.
    bool fthActive = false;             // Windows' Fault Tolerant Heap is on for this game.
    int gameModeListed = -1;            // On Windows' game list (Game Mode): 1 yes, 0 no, -1 unknown or Game Mode off.
    // Phosphor's filter in this game (1.56), from its status block: -1 not in the game,
    // 0 in the game with the filter off, 1 drawing. phosphorGpuMs is its GPU time per
    // frame, -1 when unknown.
    int phosphorFilter = -1;
    float phosphorGpuMs = -1;
};

// "Phosphor's CRT filter is on: it adds about 0.42 ms per frame." (Check other apps).
std::wstring PhosphorCostText(int filter, float gpuMs);

struct OverlayFinding {
    OverlayId id{};
    OverlayKind kind{};
    std::wstring summary;   // One plain sentence.
    std::wstring steps;     // How to turn it off or make it harmless; may be empty.
    bool closable = false;  // Flatline may offer to close its process.
};

// Conflicts first, then Latency, then Info.
std::vector<OverlayFinding> AssessOverlays(const OverlayState& state);

// "RTSS and Special K" for the conflicts; empty when none.
std::wstring ConflictNames(const std::vector<OverlayFinding>& findings);

// Report lines: one per finding, plus a line when the game couldn't be read.
std::wstring OverlayReportText(const std::vector<OverlayFinding>& findings, bool modulesReadable);

// RTSS profile value "Limit" with "LimitDenominator" (a 59.94 limit is
// 5994/100): whole frames per second, rounded; 0 when no limit.
int RtssLimitFps(int limit, int denominator);

} // namespace spikebuster::core
