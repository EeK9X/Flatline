// Display refresh rate for motion clarity at 60 fps (1.31).
//
// "60 fps · display at 120 Hz" runs a 144 Hz display at 120 Hz while the game
// runs, so each 60 fps frame takes exactly two refreshes. The switch uses
// ChangeDisplaySettingsEx with CDS_FULLSCREEN: a temporary mode that Windows
// never saves. Flatline puts Windows' own setting back when the game closes,
// when motion clarity is turned off and when Flatline exits; if Flatline is
// closed some other way, Windows restores its own setting itself (and a
// restart always does). Nothing here runs on a timer.
#pragma once

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <string>

namespace spikebuster::display {

// "\\.\DISPLAY1" for a monitor; empty when unknown.
std::wstring DeviceOf(HMONITOR monitor);

// Refresh rate the display runs at now (whole Hz), 0 when unknown.
int CurrentRefresh(const std::wstring& device);

// The display offers `hz` (or `hz` - 1, as 119 for 120) at its current resolution.
bool HasRefresh(const std::wstring& device, int hz);

// The highest refresh rate it offers at its current resolution, 0 when unknown.
int TopRefresh(const std::wstring& device);

// The display's model as Windows names it ("MONITOR\\GSM5B09\\..."); empty when unknown.
std::wstring ModelId(const std::wstring& device);

// Runs the display at `hz` for now (Windows' saved setting is not changed).
// False with `error` set when Windows refused.
bool SwitchRefresh(const std::wstring& device, int hz, std::wstring& error);

// Back to the mode Windows has saved for the display.
void RestoreRefresh(const std::wstring& device);

} // namespace spikebuster::display
