// G-SYNC driver values in the NVIDIA adapter's driver registry key
// (HKLM\SYSTEM\CurrentControlSet\Control\Class\{4d36e968-...}\000N), found
// through SetupAPI. The driver reads them when it starts, so a change applies
// after a driver restart (RestartAdapters) or a Windows restart.
//
// Before Flatline first changes a value, its original state (value or absent)
// is saved to a backup file. RestoreBackup puts every value back as it was
// (Uninstall); RemoveAll returns them to the driver defaults.
//
// Nothing here runs on a timer: reads happen at start, when the G-SYNC tab
// opens and after a change.
#pragma once

#include <windows.h>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

namespace spikebuster::nvidia::vrr {

struct Adapter {
    std::wstring name;        // "NVIDIA GeForce RTX 4090"
    std::wstring driverKey;   // "{4d36e968-e325-11ce-bfc1-08002be10318}\0001"
    std::wstring instanceId;  // PCI\VEN_10DE&...
};

// Present NVIDIA display adapters.
std::vector<Adapter> FindAdapters();

// Value in the first adapter's key (all adapters get the same values). Absent: nullopt.
std::optional<uint32_t> Read(const wchar_t* valueName);

void SetBackupFile(std::filesystem::path file);
bool HasBackup();

// Writes the value on every NVIDIA adapter (nullopt removes it, so the driver
// default applies). The original is backed up first. False with `error` set on failure.
bool Write(const wchar_t* valueName, const std::optional<uint32_t>& value, std::wstring& error);

// Puts back every value recorded in the backup, then deletes the backup.
bool RestoreBackup(std::wstring& error);

// Restarts the NVIDIA display driver (screens go dark for a few seconds).
// `needsReboot` is set when Windows wants a restart to finish instead.
bool RestartAdapters(bool& needsReboot, std::wstring& error);

} // namespace spikebuster::nvidia::vrr
