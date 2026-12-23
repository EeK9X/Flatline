#include "core/load_cap.h"

#include <algorithm>
#include <cmath>

namespace spikebuster::core {

LoadCap::LoadCap(int64_t ticksPerSecond) : m_tps(ticksPerSecond > 0 ? static_cast<double>(ticksPerSecond) : 1.0) {}

void LoadCap::ClearFrames() { m_frames = m_frameAt = 0; }
void LoadCap::ClearSamples() { m_samples = m_sampleAt = 0; m_work = 0; m_roomSince = m_trySince = 0; }

void LoadCap::Reset() {
    ClearFrames();
    ClearSamples();
    m_last = m_changed = m_raisedAt = m_settled = 0;
    m_hold = kHoldSeconds;
    m_tryHold = kTrySeconds;
    m_tried = false;
    m_level = m_steps - 1;
    m_fps = m_step[static_cast<size_t>(m_level)];
}

void LoadCap::Configure(double topFps, double lowFps) {
    if (topFps == m_top && lowFps == m_low) return;
    m_top = topFps;
    m_low = lowFps;
    m_steps = 1;
    m_step[0] = topFps;
    if (lowFps > 0 && topFps > lowFps * 1.05) {
        // About 15% apart, evenly spaced.
        const double ratio = topFps / lowFps;
        const int parts = std::clamp(static_cast<int>(std::ceil(std::log(ratio) / std::log(1.17))), 1, kMaxSteps - 1);
        m_steps = parts + 1;
        for (int i = 0; i <= parts; ++i) m_step[static_cast<size_t>(i)] = lowFps * std::pow(ratio, static_cast<double>(i) / parts);
        m_step[static_cast<size_t>(parts)] = topFps;
    }
    Reset();
}

void LoadCap::OnFrame(const LoadCapFrame& f) {
    if (!Active()) return;
    const double gap = m_last > 0 ? static_cast<double>(f.now - m_last) : 0;
    m_last = f.now;
    if (gap <= 0 || gap > m_tps * 0.25) {
        // The first frame, or a pause (loading, Alt-Tab): nothing before it says anything about what comes.
        if (gap >= kLongPauseSeconds * m_tps) m_settled = f.now + static_cast<int64_t>(kSettleSeconds * m_tps);
        ClearFrames();
        ClearSamples();
        return;
    }

    // On the way up the cap moves 4% a second, so the display's rate drifts instead of jumping.
    const double step = StepFps();
    if (m_fps < step) m_fps = std::min(step, m_fps * (1.0 + 0.04 * gap / m_tps));
    else m_fps = step;

    if (std::fabs(f.intervalTicks * m_fps / m_tps - 1.0) > 0.02) {
        // The limiter is still on its way to a new step: its frames say nothing about that step.
        ClearFrames();
        ClearSamples();
        m_changed = f.now;
        return;
    }

    const bool missed = f.gpuPending || f.cpuTicks > f.intervalTicks * 1.02;
    if (missed) ++m_missedAll;
    m_missed[static_cast<size_t>(m_frameAt)] = missed;
    m_gap[static_cast<size_t>(m_frameAt)] = gap;
    m_frameAt = (m_frameAt + 1) % kFrames;
    m_frames = std::min(m_frames + 1, kFrames);
    const int misses = static_cast<int>(std::count(m_missed.begin(), m_missed.begin() + m_frames, true));

    if (f.workTicks >= 0) {
        m_works[static_cast<size_t>(m_sampleAt)] = f.workTicks;
        m_sampleAt = (m_sampleAt + 1) % kSamples;
        m_samples = std::min(m_samples + 1, kSamples);
        if (m_samples >= kSamples / 2) {
            auto sorted = m_works;
            const auto at = sorted.begin() + m_samples * 9 / 10;
            std::nth_element(sorted.begin(), at, sorted.begin() + m_samples);
            m_work = *at;
        }
    }

    const double sinceChange = m_changed > 0 ? static_cast<double>(f.now - m_changed) / m_tps : 1e9;
    if (m_level > 0 && misses >= kFrames / 3 && sinceChange > 1.0 && f.now >= m_settled) {
        double sum = 0;
        for (int i = 0; i < m_frames; ++i) sum += m_gap[static_cast<size_t>(i)];
        const double reached = m_tps * m_frames / sum;
        if (reached < m_low * 0.9) { m_roomSince = m_trySince = 0; return; }   // Far below the lowest cap: no step would help.
        // Too heavy: the next step down, or lower when the game doesn't reach that either.
        int level = m_level - 1;
        while (level > 0 && m_step[static_cast<size_t>(level)] > reached * 0.95) --level;
        m_level = level;
        m_fps = std::min(m_fps, StepFps());
        const bool failed = m_raisedAt > 0 && static_cast<double>(f.now - m_raisedAt) < 60 * m_tps;
        if (m_tried) m_tryHold = failed ? std::min(kMaxTrySeconds, m_tryHold * 2) : kTrySeconds;
        else m_hold = failed ? std::min(kMaxHoldSeconds, m_hold * 2) : kHoldSeconds;
        m_tried = false;
        m_changed = f.now;
        ++m_drops;
        ClearFrames();
        ClearSamples();
        return;
    }

    if (m_level + 1 >= m_steps || m_work <= 0) return;
    int fits = m_level;
    while (fits + 1 < m_steps && m_work <= kRoom * m_tps / m_step[static_cast<size_t>(fits + 1)]) ++fits;
    if (misses > 3) { m_roomSince = m_trySince = 0; return; }
    const auto held = [&](int64_t since, double seconds) { return static_cast<double>(f.now - since) >= seconds * m_tps; };
    const auto raise = [&](int level, bool tried) {
        m_level = level;
        m_tried = tried;
        m_changed = m_raisedAt = f.now;
        m_roomSince = m_trySince = 0;
        ++m_raises;
    };
    if (fits > m_level) {
        if (!m_roomSince) { m_roomSince = f.now; m_roomStep = fits; }
        m_roomStep = std::min(m_roomStep, fits);
        m_trySince = 0;   // Not a try: its own wait counts.
        if (held(m_roomSince, m_hold)) raise(m_roomStep, false);
        return;
    }
    m_roomSince = 0;
    if (m_work > TryTicks()) { m_trySince = 0; return; }
    if (!m_trySince) m_trySince = f.now;
    if (held(m_trySince, m_tryHold)) raise(m_level + 1, true);
}

LoadCapBlock LoadCapBlocked(const LoadCapSituation& s) {
    if (s.antiCheat) return LoadCapBlock::AntiCheat;
    if (s.gameReflex) return LoadCapBlock::GameReflex;
    if (s.frameGeneration) return LoadCapBlock::FrameGeneration;
    if (s.motionClarity) return LoadCapBlock::MotionClarity;
    if (s.driverPacing) return LoadCapBlock::DriverPacing;
    if (s.capFps > 0 && !(s.capFps > s.lowFps * 1.05)) return LoadCapBlock::NoRoom;
    return LoadCapBlock::None;
}

const wchar_t* LoadCapBlockText(LoadCapBlock block) {
    switch (block) {
    case LoadCapBlock::AntiCheat: return L"The cap isn't lowered in games with anti-cheat.";
    case LoadCapBlock::GameReflex: return L"The cap isn't lowered here: this game has NVIDIA Reflex, whose own waits look like a heavy scene.";
    case LoadCapBlock::FrameGeneration: return L"The cap isn't lowered here: this game has frame generation loaded.";
    case LoadCapBlock::MotionClarity: return L"The cap isn't lowered while motion clarity is on: it needs a steady frame rate.";
    case LoadCapBlock::DriverPacing: return L"The cap isn't lowered while the NVIDIA driver paces the game.";
    case LoadCapBlock::NoRoom: return L"The cap isn't lowered: the lowest cap is at or above it.";
    case LoadCapBlock::None: break;
    }
    return L"";
}

const wchar_t* LoadCapNoSignalText(uint32_t dllVersion) {
    if (dllVersion < kLoadCapAllApisDll) return L"Restart the game to let the cap step down in heavy scenes.";   // An older DLL still in the game.
    return L"The cap isn't lowered here: this game doesn't let Flatline see when the graphics card finishes a frame.";
}

std::wstring LoadCapText(int nowFps, int capFps) {
    if (nowFps > 0 && nowFps < capFps) return std::to_wstring(nowFps) + L" of " + std::to_wstring(capFps) + L" fps";
    return std::to_wstring(capFps) + L" fps";
}

} // namespace spikebuster::core
