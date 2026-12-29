// Which files are Flatline's own (2.04). Flatline can sit in a folder with other files (Downloads) and keep its settings
// copy in a folder the user picked, so it copies and deletes only what is listed here, never a whole folder.
// std::filesystem only, no Windows headers: unit tested on any platform.
#pragma once

#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace spikebuster::core {

// What the zip holds, and the file Flatline adds beside them.
inline constexpr const wchar_t* kProgramFiles[] = {
    L"Flatline.exe", L"FlatlinePacer.dll", L"FlatlinePacer32.dll", L"PresentMon.exe", L"Flatline-LICENSE.txt",
    L"THIRD-PARTY-NOTICES.txt", L"Flatline-portable.ini"};

// In the zip until 2.10. An update removes them, and so does Uninstall.
inline constexpr const wchar_t* kRetiredFiles[] = {
    L"CapFrameX-LICENSE.txt", L"MinHook-LICENSE.txt", L"PresentMon-LICENSE.txt", L"Vulkan-Headers-LICENSE.md",
    L"CRT-Beam-Simulator-LICENSE.txt", L"Lottes-RBF-LICENSE.txt", L"PumboAutoHDR-LICENSE.md"};

// Everything Flatline writes in its Data folder. "*" stands for any text; the folder part is always literal.
inline constexpr const wchar_t* kDataFiles[] = {
    L"sessions.csv", L"settings.ini", L"limiter.ini", L"limiter.ini.migrated", L"update.ini",
    L"driver-backup.ini", L"driver-backup.ini.tmp", L"fixed-refresh-backup.ini", L"fixed-refresh-backup.ini.tmp",
    L"present-method-backup.ini", L"present-method-backup.ini.tmp", L"gsync-backup.ini", L"gsync-backup.ini.tmp",
    L"amd-backup.ini", L"amd-backup.ini.tmp",
    L"Verify\\presentmon-*.csv", L"Verify\\presentmon-*.txt", L"Diagnostics\\spikebuster-diagnostics-*.zip",
    L"update\\swapped.txt", L"update\\Flatline-*-portable.zip"};

// The folders in Data that only Flatline fills: a downloaded update being unpacked, and the settings from before it.
inline constexpr const wchar_t* kDataTrees[] = {L"update\\new", L"settings.pre-update"};

// "<program file>.old" and ".old1" to ".old9": what an update set aside. Any other .old file is someone else's.
bool IsOldProgramFile(std::wstring_view name);

// The settings in a Profiles folder or a settings copy, relative to it: Flatline.ini, driver-backup.ini and the per-game
// profiles in Apps. Another program's .ini in Apps is told apart by its content.
std::vector<std::filesystem::path> SettingsFiles(const std::filesystem::path& folder);
// The files in a Data folder, relative to it, without what kDataTrees names.
std::vector<std::filesystem::path> DataFiles(const std::filesystem::path& folder);

// Copies `files` (relative) and writes over older copies, each only once its new copy is whole. False when one couldn't be
// copied. `plainOnly`: also false for a file that is a link or is reached through one, so a link can't bring in files from
// somewhere else.
bool CopyFiles(const std::filesystem::path& from, const std::filesystem::path& to, const std::vector<std::filesystem::path>& files, bool plainOnly = false);
// False, with nothing copied, when Flatline.ini in `from` is damaged (HasContent), so it can't replace a good one.
bool CopySettings(const std::filesystem::path& from, const std::filesystem::path& to);
// Copies only the settings files that `to` doesn't have yet.
bool AddMissingSettings(const std::filesystem::path& from, const std::filesystem::path& to);

// Before the settings are read (2.05): what a power cut left empty in `profiles` comes back from the settings copy. Without a
// usable Flatline.ini, the game profiles that are missing come back too. True when Flatline.ini did.
bool RecoverSettings(const std::filesystem::path& profiles, const std::filesystem::path& copy);
// The settings in a copy folder move into a new "Earlier settings" folder in there, so other settings can be copied to it.
// False when that failed: they are all still where they were, and nothing may be copied to it.
bool SetAsideSettings(const std::filesystem::path& copy);
// Deletes the settings in a copy folder, the ones set aside too.
void RemoveSettingsCopy(const std::filesystem::path& copy);

// Deletes `files` (relative), then their folders and `folder` itself when nothing else is in them. Never through a link.
void RemoveFiles(const std::filesystem::path& folder, const std::vector<std::filesystem::path>& files);
// `keep` (2.06): files directly in the Data folder that stay, because they hold values Uninstall couldn't put back.
void RemoveData(const std::filesystem::path& folder, const std::vector<std::wstring>& keep = {});
void ClearUpdateFolder(const std::filesystem::path& dataFolder);

// Where the settings copy goes in a folder the user picked: a folder of its own in there.
inline constexpr wchar_t kSettingsCopyName[] = L"Flatline Settings";
std::filesystem::path SettingsCopyIn(const std::filesystem::path& picked);

// After an update.
void RemoveRetiredFiles(const std::filesystem::path& folder);

// The cmd commands that delete the program files and the Data folder's files from `folder` once Flatline has closed, then
// each folder that is empty. `elsewhere`: the folder cmd stands in before and after. `keep`: as for RemoveData.
std::wstring RemovalCommands(const std::filesystem::path& folder, const std::filesystem::path& elsewhere, const std::vector<std::wstring>& keep = {});

} // namespace spikebuster::core
