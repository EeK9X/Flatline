// Reads a game's own files for NVIDIA Reflex (1.38, see core/reflex.h) on a
// background thread at low CPU and disk priority, once per game start. Results
// are kept per file (path, size, time) for the rest of the session.
#pragma once

#include <windows.h>
#include <string>
#include <vector>

namespace spikebuster::reflex {

// Starts reading `files` (the game's exe and its own DLLs) for process `pid`.
// Posts `message` (wParam: pid) to `window` when done. A newer request replaces
// an unfinished one.
void StartScan(HWND window, UINT message, DWORD pid, std::vector<std::wstring> files);

// The finished result for `pid`: true when Reflex was found. False while still reading.
bool TakeResult(DWORD pid, bool& found);

} // namespace spikebuster::reflex
