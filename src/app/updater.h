// Update check and install (Settings > About > Check for updates).
//
// Runs when the user clicks, and (1.79, can be turned off) once at start, at most once a day; never on a
// timer, and nothing downloads or installs without a click. Reads
// latest.json and the portable zip from the `builds` branch of the app's own
// GitHub repository through the contents API (WinHTTP, no extra library), or
// from raw.githubusercontent.com when the API says its hourly limit is reached.
// The repository is public, so no sign-in or token is sent.
//
// Install: download into Data\update, check the SHA-256, unpack with Windows'
// own tar.exe, back up the settings, rename the running files to *.old, move the
// new files in. The caller then starts the new Flatline.exe with /updated and
// exits; the new copy removes the *.old files. Any failure puts the old files back.
#pragma once

#include <windows.h>
#include <filesystem>
#include <string>
#include <vector>

#include "../core/update.h"

namespace spikebuster::updater {

constexpr wchar_t kRepo[] = L"EeK9X/Flatline";   // The one place the repository is named.

// A test switch's value (core/test_switches.h), or empty when unset.
std::wstring TestSwitch(const wchar_t* name);
// The same for a file or folder: empty unless it is inside Flatline's own folder (1.94).
std::wstring TestSwitchPath(const wchar_t* name);

// Folder for the download (the app's Data folder).
void SetDataFolder(std::filesystem::path folder);

// Deletes Data\update.ini, which only builds from before 1.59 wrote. Quiet; call once at start.
void ForgetOldToken();

struct CheckResult {
    // SwitchChannel: the other kind of build (to Experimental, or "Go back to Stable").
    enum class State { UpToDate, Newer, SwitchChannel, Error } state = State::Error;
    core::UpdateInfo info;
    std::wstring message;   // Error: one plain sentence.
    // 1.70: the Experimental channel was chosen but has no build (no experimental features right
    // now), so `info` and `state` are Stable's. SwitchChannel then means "Go back to Stable".
    bool noExperimentalFeatures = false;
};

// Blocking: a public text file over https (1.41: the HDR mod
// lists, fetched only when "Find HDR mods" is clicked). Call it on a worker thread.
bool FetchText(const std::wstring& url, std::string& body, std::wstring& error);

// 1.79: the calling thread's requests give up after 5 s to connect and 8 s to read (the check at start).
void SetQuickTimeouts(bool on);

// Blocking (seconds): call it on a worker thread. Reads the chosen channel's file
// (latest.json or latest-experimental.json, 1.48).
CheckResult Check(const std::string& currentVersion, bool runningExperimental, core::UpdateChannel channel);

// Blocking: download, verify, unpack, back up `profiles` and swap the files in `appFolder`.
// On success the new files are in place and the old ones renamed *.old.
bool Install(const core::UpdateInfo& info, const std::filesystem::path& appFolder, const std::filesystem::path& profiles, std::wstring& error);

// After a failed start of the new exe: put the old files back.
void RollBack(const std::filesystem::path& appFolder);

// At start: removes *.old files and Data\update left by an update. Returns true
// when an update had just been installed.
bool CleanUpAfterUpdate(const std::filesystem::path& appFolder);

} // namespace spikebuster::updater
