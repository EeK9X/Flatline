#include "linux/limiter.h"

#include "linux/profile.h"

#include <algorithm>
#include <cerrno>
#include <cstdlib>
#include <ctime>

#include <fcntl.h>
#include <sys/file.h>
#include <sys/mman.h>
#include <sys/prctl.h>
#include <sys/stat.h>
#include <unistd.h>

namespace flatline::linux_app {

namespace core = spikebuster::core;

int64_t NowNs() {
    timespec t{};
    clock_gettime(CLOCK_MONOTONIC, &t);
    return static_cast<int64_t>(t.tv_sec) * 1'000'000'000 + t.tv_nsec;
}

void Waiter::WaitUntil(int64_t deadline) {
    constexpr double kMinSpin = 50'000, kMaxSpin = 2'000'000;
    const int64_t wake = deadline - static_cast<int64_t>(m_spin);
    if (wake > NowNs()) {
        // Linux may wake a thread 50 us late on purpose to save power. Ask for no slack during this sleep only.
        const int slack = prctl(PR_GET_TIMERSLACK);
        prctl(PR_SET_TIMERSLACK, 1UL);
        const timespec t{static_cast<time_t>(wake / 1'000'000'000), static_cast<long>(wake % 1'000'000'000)};
        while (clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, &t, nullptr) == EINTR) {}
        if (slack > 0) prctl(PR_SET_TIMERSLACK, static_cast<unsigned long>(slack));
        const double late = static_cast<double>(std::max<int64_t>(0, NowNs() - wake));
        m_late = m_late * 0.95 + late * 0.05;
        m_spin = std::clamp(std::max(m_late * 1.5, late > m_spin ? late * 1.1 : 0.0) + kMinSpin, kMinSpin, kMaxSpin);
    }
    while (NowNs() < deadline) {
#if defined(__x86_64__) || defined(__i386__)
        __builtin_ia32_pause();
#endif
    }
}

Limiter::Limiter(std::string profile, std::string framesFolder)
    : m_profile(std::move(profile)), m_framesFolder(std::move(framesFolder)) {}

void Limiter::ReadProfileWhenChanged(int64_t now) {
    if (m_profile.empty() || now < m_nextCheck) return;
    const bool starting = m_nextCheck == 0;
    m_nextCheck = now + 1'000'000'000;
    struct stat info{};
    if (stat(m_profile.c_str(), &info) != 0) return;   // Being replaced, or never saved: keep the cap in force.
    const int64_t changed = static_cast<int64_t>(info.st_mtim.tv_sec) * 1'000'000'000 + info.st_mtim.tv_nsec;
    if (changed == m_profileTime) return;
    core::GameRule rule;
    if (!LoadProfile(m_profile, rule)) return;
    m_profileTime = changed;
    // A cap set during play glides to the new rate, so an OLED's brightness drifts instead of jumping.
    m_pacer.SetTarget(rule.mode == core::LimiterMode::Off ? 0 : rule.manualFps, !starting);
}

void Limiter::OpenLog() {
    m_logTried = true;
    if (m_framesFolder.empty()) return;
    std::string path = m_framesFolder + "/frames-XXXXXX";
    const int fd = mkostemp(path.data(), O_CLOEXEC);
    if (fd < 0) return;
    void* memory = MAP_FAILED;
    // The space is taken now: a disk that fills up later would otherwise crash the game at the next frame.
    if (flock(fd, LOCK_EX | LOCK_NB) == 0 && posix_fallocate(fd, 0, static_cast<off_t>(kFrameLogBytes)) == 0)
        memory = mmap(nullptr, kFrameLogBytes, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    if (memory == MAP_FAILED) {
        unlink(path.c_str());
        close(fd);
        return;
    }
    // The file is all zeros, which is what every counter starts at. `fd` stays open: it holds the lock.
    m_log = static_cast<FrameLog*>(memory);
    m_log->magic = kFrameLogMagic;
}

void Limiter::ChainReplaced(uint64_t old, uint64_t now) {
    const std::lock_guard hold(m_chainLock);
    if (old && m_chain == old) m_chain = now;
}

void Limiter::BeforePresent(uint64_t chain) {
    const int64_t arrived = NowNs();
    {
        // Only one window is paced and measured, so a second one neither splits the cap nor waits for it.
        const std::lock_guard hold(m_chainLock);
        core::PacedChain paced;
        paced.known = m_chain != 0;
        paced.stale = arrived - m_chainSeen > 500'000'000;
        if (!core::TakesPacing(paced, m_chain == chain, false)) return;
        m_chain = chain;
        m_chainSeen = arrived;
    }

    const std::lock_guard hold(m_lock);
    ReadProfileWhenChanged(arrived);
    const int64_t deadline = m_pacer.Deadline(arrived);
    if (deadline > arrived) m_waiter.WaitUntil(deadline);
    const int64_t released = NowNs();
    m_pacer.Release(released);

    if (!m_logTried) OpenLog();
    if (!m_log) return;
    const uint64_t frame = m_log->count.load(std::memory_order_relaxed);
    if (frame >= kFrameLogCapacity) return;
    m_log->releasedNs[frame] = released;
    m_log->capFps = m_pacer.TargetFps();
    m_log->paced.store(m_pacer.PacedFrames(), std::memory_order_relaxed);
    m_log->late.store(m_pacer.LateFrames(), std::memory_order_relaxed);
    m_log->count.store(frame + 1, std::memory_order_release);
}

} // namespace flatline::linux_app
