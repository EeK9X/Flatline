// AMD's and Intel's own driver DLLs (1.94): atiadlxx.dll (ADL) and ControlLib.dll (IGCL), loaded from
// System32 only when no NVIDIA card was found. core/gpu_apis.h has the calls and the undo rules.
//
// Reading is all the Stable build does. The Experimental build's AMD switches note the old value in
// amd-backup.ini first; RestoreAll works from that note in both builds, also after a crash.
// Nothing here runs on a timer or keeps a connection to the driver open.
#pragma once

#include <filesystem>
#include <string>

#include "core/other_gpu.h"

namespace flatline::othergpu {

void SetBackupFile(std::filesystem::path file);
bool HasBackup();

// The AMD card, else the Intel one; vendor None without either driver.
spikebuster::core::OtherGpu Read();

// AMD only. See core::AmdSwitches.
bool SetCap(int fps, std::wstring& error);
bool RestoreCap(std::wstring& error);
bool FreeSyncOff(const std::wstring& device, bool& changed, std::wstring& error);
bool RestoreFreeSync(std::wstring& error);
bool RestoreAll(std::wstring& error);

}  // namespace flatline::othergpu
