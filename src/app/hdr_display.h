// Flatline: HDR facts read from Windows (1.41), for the HDR tab.
//
// - The display's brightness values, as Windows reports them to every HDR game
//   (DXGI): after the Windows HDR Calibration app has run, these are the values
//   set there; before, they come from the display's own data.
// - Windows' "SDR content brightness" (DisplayConfig SDR white level).
// - Whether a Windows HDR Calibration profile is set for the display (Windows 11).
// - Windows Auto HDR: on for all games, or forced for one game.
//
// Everything but SetWindowsHdr only reads. Calls take a few milliseconds and run when the
// HDR tab opens, when a game starts and after a display change.
#pragma once

#include <windows.h>
#include <filesystem>
#include <string>

#include "core/hdr.h"

namespace spikebuster::hdr {

// The display `monitor` is on (the primary display when null).
core::HdrDisplayFacts ReadDisplay(HMONITOR monitor);

// FLATLINE_TEST_HDR's display is there, and in HDR (tests only).
bool TestDisplayOn();

// Turns Windows HDR on or off for that display (2.11), as the switch in Windows Settings does. False: Windows refused.
// Off also does what ReapplyColors does.
bool SetWindowsHdr(HMONITOR monitor, bool on);
// Makes Windows use "Automatically manage color for apps" again where that is on (2.16, core/color_management.h), once HDR
// is off, however that happened. On a thread of its own: ColorsBusy until it is done, a second or two.
void ReapplyColors(HMONITOR monitor);
// "SDR", "wide" or "HDR", and whether that setting is on, for the report (Windows 11 24H2 and later, else empty).
std::wstring ColorReport(HMONITOR monitor);
bool ColorsBusy();
void FinishColors();   // Waits for it, so the setting isn't left off when Flatline closes.

// Windows Auto HDR on for all games (Settings > System > Display > Graphics).
bool AutoHdrGlobalOn();
// Windows Auto HDR forced on for the game at `exePath` (Direct3D Application keys).
bool AutoHdrForcedFor(const std::wstring& exePath);

// Opens an https, Microsoft Store or Windows Settings link in the user's browser, Store or Settings, through the
// desktop's Explorer, so it never gets Flatline's administrator rights. False when it couldn't (Explorer isn't
// running) and for any other link; nothing is opened then.
bool OpenLink(const std::wstring& url);

// Opens a text file in the user's editor the same way.
bool OpenTextFile(const std::filesystem::path& file);

} // namespace spikebuster::hdr
