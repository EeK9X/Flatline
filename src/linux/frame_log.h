// Flatline for Linux: the frame times the game-side layer leaves for the launcher.
//
// One file per process that draws, in the folder FLATLINE_FRAMES names. The layer maps it and
// stores one time per frame, so a frame costs one memory write, and the times survive a game
// that crashes or is killed. The layer keeps the file locked (flock) while the game runs.
#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>

namespace flatline::linux_app {

constexpr uint64_t kFrameLogMagic = 0x31474F4C454E4C46;   // "FLNELOG1"
constexpr size_t kFrameLogCapacity = size_t{1} << 22;     // About 8 hours at 144 fps, 32 MB.

struct FrameLog {
    uint64_t magic;
    std::atomic<uint64_t> count;    // Frames written.
    std::atomic<uint64_t> paced;    // Frames the limiter held to a cap.
    std::atomic<uint64_t> late;     // Of those, frames the game delivered too late.
    double capFps;                  // The cap in force last; 0: none.
    uint64_t reserved;
    int64_t releasedNs[1];          // CLOCK_MONOTONIC, when each frame was handed on. kFrameLogCapacity of them.
};
static_assert(std::atomic<uint64_t>::is_always_lock_free);

static_assert(offsetof(FrameLog, releasedNs) == 48);   // 32-bit games and the 64-bit launcher share the file.
constexpr size_t kFrameLogBytes = offsetof(FrameLog, releasedNs) + kFrameLogCapacity * sizeof(int64_t);

} // namespace flatline::linux_app
