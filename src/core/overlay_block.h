// "Keep overlays out of my games" (1.48, Experimental; EXPERIMENTAL.md): the pure rules.
//
// Flatline blocks an overlay by adding one entry to the DLL file's permissions: deny
// "execute" to INTERACTIVE (S-1-5-4, every signed-in user). The game can no longer load
// the file; the overlay's own app can still update or delete it. The owner and every
// other entry stay as they were. The entry is Flatline's mark: undo removes exactly that
// entry, from a file on the fixed list below, so undo works even without Flatline's notes.
// The Windows side (permissions, the folder search, the watch) is in src/app/overlay_block.cpp.
#pragma once

#include <optional>
#include <string>
#include <vector>

#include "overlays.h"

namespace spikebuster::core {

// One overlay Flatline offers to block.
struct BlockableOverlay {
    OverlayId id;
    const wchar_t* stops;   // What else blocking it changes, one short sentence.
};

// The overlays Flatline offers to block, in the order the list shows them.
const std::vector<BlockableOverlay>& BlockableOverlays();
const BlockableOverlay* FindBlockable(OverlayId id);

// The overlay a DLL (whole lower-case path) belongs to, when it's one Flatline may block:
// a known overlay file outside the Windows folder and the driver store. ReShade, Special K,
// OptiScaler and the GPU makers' own files are never blocked.
std::optional<OverlayId> BlockableFromPath(const std::wstring& pathLower);

// Where to look for the files, from Windows' known folders. `base`: 0 Program Files,
// 1 Program Files (x86), 2 Local AppData, 3 ProgramData, 4 the Steam folder.
struct OverlaySearchRoot {
    int base;
    const wchar_t* folder;   // Under the base, may be empty.
    int depth;               // Subfolder levels to look into.
};
const std::vector<OverlaySearchRoot>& OverlaySearchRoots();

// Flatline's own permission entry: deny (ACE type 1), exactly FILE_EXECUTE (0x20),
// for S-1-5-4, set on the file itself (not inherited, flag 0x10).
constexpr unsigned kFileExecute = 0x20;
bool IsFlatlineBlockEntry(int aceType, unsigned mask, int aceFlags, const std::wstring& sid);

// Flatline's note of the files it blocked ("exp.overlayblock.files"): paths joined by '|'.
std::vector<std::wstring> ParseBlockedFiles(const std::wstring& text);
std::wstring FormatBlockedFiles(const std::vector<std::wstring>& files);

} // namespace spikebuster::core
