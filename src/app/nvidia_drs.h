// NVIDIA driver frame-rate cap through NVAPI driver settings (DRS).
//
// Writes the per-game "Max Frame Rate" (FRL_FPS, the setting the NVIDIA app and
// Control Panel show) into the game's driver profile. No hooks and no game
// memory access: the driver's own limiter does the waiting, so it is as safe
// with anti-cheat as changing the setting by hand.
//
// Every change is recorded in driver-backup.ini before it is written, and
// Restore puts the profile back exactly as it was (or deletes the profile if
// SpikeBuster created it).
//
// Driver calls take tens to hundreds of milliseconds, so they run on a worker
// thread. Results are posted to the window given to StartDrsWorker.
#pragma once

#include <windows.h>
#include <filesystem>
#include <string>
#include <vector>

namespace spikebuster::nvidia {

struct DriverInfo {
    bool checked = false;        // The worker has tried to load NVAPI.
    bool available = false;      // NVAPI loaded and an NVIDIA driver answered.
    std::wstring version;        // "581.57"
    std::wstring error;          // Why it is unavailable.
};

// Result of one request, delivered with the window message.
struct DrsResult {
    enum class Kind { Apply, Restore, RestoreAll, Read, NgxState, FixedRefresh, FixedRefreshAll, PresentMethod } kind = Kind::Apply;
    std::wstring exe;
    int requestedFps = 0;        // FixedRefresh: 1 to turn it on, 0 to undo it.
    bool ok = false;
    int fps = 0;                 // Value now in the profile (0: none).
    std::wstring profileName;
    std::wstring message;        // Error or summary, one sentence.
    // Read only: the DLSS Super Resolution preset the NVIDIA app forces for this
    // game (or for all games). -1 none, 1 = A ... 26 = Z, 0xFFFFFF = latest.
    int dlssPresetOverride = -1;
    std::wstring dlssProfile;    // The game's own driver profile; empty: it has none.
    // Same for Ray Reconstruction (0x10E41DF7).
    int dlssRrPresetOverride = -1;
    // DLSS the driver supplies instead of the game's file (NVIDIA app DLSS
    // Override, DLSSX): core::kDriverDlssSr | Rr | Fg for 0x10E41E01/02/03 = 1.
    int dlssDriverMask = 0;
    // Read only: Frame Generation preset forced in the profile (0x10E41DF1); 0xFFFFFE = default.
    int dlssFgPresetOverride = -1;
    // Read only (1.41): RTX HDR on for this game (1), off (0), -1 not read.
    int rtxHdr = -1;
    // Read only (1.68): the settings that decide whether a present waits for the
    // refresh, as they apply to this game (core::DriverSync): Vertical sync
    // (VSYNCMODE), Monitor Technology (VRR_APP_OVERRIDE), G-SYNC globally
    // (VRR_MODE); -1 not read. *From: core::DriverSettingFrom.
    long long vsync = -1, gsyncApp = -1, gsyncGlobal = -1;
    int vsyncFrom = 0, gsyncAppFrom = 0, gsyncGlobalFrom = 0;

    // NgxState only: what the driver says it did in the running game (NVAPI
    // NGX override state, driver 570 and newer). Works in anti-cheat games too.
    DWORD pid = 0;
    bool ngxRead = false;                 // The driver answered.
    int ngxSrPreset = -1, ngxRrPreset = -1, ngxFgPreset = -1;   // Applied preset per part; -1 none.
    int ngxDriverMask = 0;                // core::kDriverDlss*: parts the driver loaded its own DLSS for.
    int ngxCreatedMask = 0;               // core::kDriverDlss*: parts the game has created so far.

    // PresentMethod only (1.53): the global "Vulkan/OpenGL present method" now
    // (core::PresentMethod values), -1 when it could not be read.
    int presentMethod = -1;
};

// Starts the worker. `message` is posted to `window` (wParam 0, lParam 0) when results are ready.
void StartDrsWorker(HWND window, UINT message, std::filesystem::path backupFile);
// Stops the worker after the current request. Pending requests are dropped.
void StopDrsWorker();

DriverInfo Driver();

// Requests are coalesced: a newer Apply for the same game replaces an older pending one.
void RequestApply(const std::wstring& exe, int fps);
void RequestRestore(const std::wstring& exe);
void RequestRestoreAll();
void RequestRead(const std::wstring& exe, const std::wstring& path);   // `path`: the running game's full path, empty when unknown.
// The driver's DLSS override state for a running game (see DrsResult::NgxState).
void RequestNgxState(DWORD pid);

std::vector<DrsResult> TakeResults();

// Synchronous restore of everything in the backup, for exit. Returns the number of games restored.
int RestoreAllNow(std::wstring& error);
// Points RestoreAllNow and BackedUpGames at the backup file without starting the worker (uninstall).
void SetBackupFile(std::filesystem::path backupFile);
// Games with a change recorded in the backup file.
std::vector<std::wstring> BackedUpGames();

// Fixed refresh for apps (1.38): G-SYNC off in an app's driver profile, the
// Control Panel's "Monitor Technology: Fixed Refresh", for apps that flicker on
// OLED VRR screens (the Xbox app, browsers, Electron apps). Recorded in its own
// backup file next to the cap backup before the first change; undoing it puts
// the profile back exactly as it was. Applies the next time the app starts.
void RequestFixedRefresh(const std::wstring& exe, bool on);
// Undoes it for every app (Restore NVIDIA defaults).
void RequestFixedRefreshOffAll();
// Apps with fixed refresh set by Flatline (lower-case exe names), from the backup file.
std::vector<std::wstring> FixedRefreshApps();
// Synchronous undo for every app, for uninstall. Returns the number of apps.
int RestoreFixedRefreshNow(std::wstring& error);
// The same for these apps only (2.05).
bool RestoreFixedRefreshNow(const std::vector<std::wstring>& exes, std::wstring& error);

// Vulkan/OpenGL present method (1.53): the Control Panel's global setting of that
// name (OGL_CPL_PREFER_DXPRESENT) in the current global profile. Reading is always
// safe. Setting "Prefer layered on DXGI swapchain" is opt-in: the old state is
// recorded in its own backup file first, and undoing it puts that state back.
void RequestPresentMethodRead();
// layered: record the old state and set Prefer layered. Otherwise put the old state back.
void RequestPresentMethod(bool layered);
// Flatline's change is in place (its backup file exists).
bool PresentMethodChanged();
// Synchronous undo, for uninstall.
bool RestorePresentMethodNow(std::wstring& error);

} // namespace spikebuster::nvidia
