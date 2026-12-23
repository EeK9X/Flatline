// Flatline for Linux: the limiter inside the game. No Vulkan here; layer.cpp calls it.
#pragma once

#include "core/frame_pacer.h"
#include "linux/frame_log.h"

#include <cstdint>
#include <mutex>
#include <string>

namespace flatline::linux_app {

int64_t NowNs();   // CLOCK_MONOTONIC.

// Sleeps until shortly before `deadline`, then spins. How long it spins follows how late this PC wakes up.
class Waiter {
public:
    void WaitUntil(int64_t deadline);

private:
    double m_late = 0;           // Smoothed wake-up delay, ns.
    double m_spin = 200'000;     // Spin this long before the deadline, ns.
};

// Everything the layer needs per process: the cap from the game's profile, the frame clock, the frame log.
class Limiter {
public:
    // `profile`: the game's profile file, read again when it changes. `framesFolder`: where the frame log goes.
    // Either may be empty.
    Limiter(std::string profile, std::string framesFolder);

    // Called just before the game's frame is handed on. `chain` is the window (swapchain) it is for.
    // Waits for the frame's slot when that window is the paced one.
    void BeforePresent(uint64_t chain);
    // The game made `now` in place of `old` (0: `old` is gone). The cap moves along without a gap.
    void ChainReplaced(uint64_t old, uint64_t now);

private:
    void ReadProfileWhenChanged(int64_t now);
    void OpenLog();

    std::mutex m_chainLock;       // m_chain, m_chainSeen. Never held during a wait.
    uint64_t m_chain = 0;
    int64_t m_chainSeen = 0;

    std::mutex m_lock;            // Everything below.
    std::string m_profile, m_framesFolder;
    int64_t m_nextCheck = 0;      // 0: the profile wasn't looked for yet.
    int64_t m_profileTime = -1;   // Modification time of the profile last read, ns.
    spikebuster::core::FramePacer m_pacer{1'000'000'000};
    Waiter m_waiter;
    FrameLog* m_log = nullptr;    // Stays mapped until the process ends.
    bool m_logTried = false;
};

} // namespace flatline::linux_app
