// Flatline core: anti-cheat detection for the live limiter.
//
// The live limiter loads FlatlinePacer.dll into the game, the way RTSS and
// Special K do. Anti-cheat systems can treat that as cheating, so Flatline
// refuses to load it when a game shows any sign of anti-cheat and uses the
// NVIDIA driver cap instead.
//
// Signs checked, all by name only:
//   - the game's executable (online games whose anti-cheat leaves no files),
//   - modules loaded in the game process,
//   - files and folders next to the game and up to three folders above it.
//
// No Windows headers: this file builds and is unit tested on any platform.
#pragma once

#include <string>
#include <vector>

namespace spikebuster::core {

// Returns the anti-cheat's name ("Easy Anti-Cheat"), or empty when none is found.
// Names are compared without case.
std::wstring DetectAntiCheat(const std::wstring& exeName,
                             const std::vector<std::wstring>& loadedModules,
                             const std::vector<std::wstring>& nearbyEntries);

} // namespace spikebuster::core
