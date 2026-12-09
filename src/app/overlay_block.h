// "Keep overlays out of my games" (1.48, Experimental): the Windows side. The rules
// (which files, Flatline's mark) are in src/core/overlay_block.h.
//
// Nothing here runs on its own: the search runs when the list opens and when Flatline
// starts with the feature on; the watch is one thread that sleeps in Windows until a
// watched overlay folder changes (an overlay app updating its files), and only while
// Flatline is open with the feature on.
#pragma once

#include <windows.h>

#include <filesystem>
#include <set>
#include <string>
#include <vector>

#include "../core/overlay_block.h"

namespace spikebuster::overlayblock {

struct OverlayFile {
    std::filesystem::path path;
    core::OverlayId id{};
    bool blocked = false;   // Carries Flatline's entry now.
};

// Looks through the overlays' usual folders (core::OverlaySearchRoots) for files Flatline may block.
std::vector<OverlayFile> FindOverlayFiles();

// Flatline's entry on this file.
bool IsBlocked(const std::filesystem::path& file);
// Adds Flatline's entry (needs Flatline's admin rights). True when the file is blocked afterward.
bool Block(const std::filesystem::path& file, std::wstring& error);
// Removes Flatline's entry and nothing else. True when no Flatline entry is left (or the file is gone).
bool Unblock(const std::filesystem::path& file, std::wstring& error);

// The search folders (core::OverlaySearchRoots) that exist on this PC.
struct SearchFolder {
    std::filesystem::path path;
    int depth = 0;
};
std::vector<SearchFolder> SearchFolders();

// While Flatline is open: watch these folders and post `message` to `window` when a DLL
// appears or changes in one (wParam/lParam unused). Calling it again replaces the watch;
// an empty list stops it. At most 60 folders.
void Watch(const std::vector<SearchFolder>& folders, HWND window, UINT message);
void StopWatch();

} // namespace spikebuster::overlayblock
