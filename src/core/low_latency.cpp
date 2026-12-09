#include "low_latency.h"

#include <algorithm>
#include <bit>
#include <cmath>

namespace spikebuster::core {

LeadEstimator::LeadEstimator(int64_t ticksPerSecond)
    : m_tps(ticksPerSecond > 0 ? static_cast<double>(ticksPerSecond) : 1.0), m_margin(m_tps * 0.0005) {}

void LeadEstimator::Add(double cpuTicks) {
    if (!(cpuTicks >= 0)) return;
    // A pause (loading, alt-tab) says nothing about the game's frames.
    if (cpuTicks > m_tps * 0.25) return;
    m_samples[static_cast<size_t>(m_next)] = cpuTicks;
    m_next = (m_next + 1) % kWindow;
    m_count = std::min(m_count + 1, kWindow);
}

void LeadEstimator::Reset() {
    m_count = 0;
    m_next = 0;
}

double LeadEstimator::CpuP95() const {
    if (m_count <= 0) return 0;
    std::array<double, kWindow> sorted{};
    std::copy_n(m_samples.begin(), m_count, sorted.begin());
    std::sort(sorted.begin(), sorted.begin() + m_count);
    const int index = std::clamp(static_cast<int>(std::ceil(0.95 * m_count)) - 1, 0, m_count - 1);
    return sorted[static_cast<size_t>(index)];
}

double LeadEstimator::Lead(double intervalTicks) const {
    // No samples yet: start right after the previous Present (as Smooth does) until it knows.
    if (m_count < 8) return intervalTicks;
    return std::clamp(CpuP95() + m_margin, 0.0, std::max(0.0, intervalTicks));
}

GpuQueueEstimator::GpuQueueEstimator(int64_t ticksPerSecond)
    : m_tps(ticksPerSecond > 0 ? static_cast<double>(ticksPerSecond) : 1.0) {}

void GpuQueueEstimator::Reset() {
    m_gpuFrame = 0;
    m_spacingCount = 0;
    m_spacingNext = 0;
    m_delay = 0;
    m_lastDone = 0;
    m_waitBits = 0;
    m_frames = 0;
}

double GpuQueueEstimator::Target() const { return std::max(m_tps * 0.0003, m_gpuFrame * 0.02); }

void GpuQueueEstimator::OnFrame(bool waited, int64_t doneAt, int64_t submittedAt, double waitTicks) {
    m_waitBits = ((m_waitBits << 1) | (waited ? 1u : 0u)) & ((1u << kHistory) - 1u);
    m_frames = std::min(m_frames + 1, kHistory);
    if (!waited) {
        // The GPU was already done when the game presented again: it ran out of
        // work, so the game starts its frames sooner.
        if (m_delay > 0) m_delay = std::max(0.0, m_delay - std::max(Target(), m_delay * 0.15));
        m_lastDone = 0;
        return;
    }
    // Feedback on the wait itself: the game should present each frame just
    // before the GPU finishes the one before, so the DLL waits only a little
    // (Target()). Waited longer: the next frames start later; shorter: sooner.
    // This needs no exact GPU time, so wake-up delays and frames that finish
    // together don't throw it off.
    // Only a wait after a frame the delay applied to says something about it
    // (the previous frame waited too, so its plan was in force).
    if (m_lastDone > 0 && Engaged() && waitTicks >= 0 && waitTicks < m_tps * 0.25)
        m_delay = std::clamp(m_delay + (waitTicks - Target()) * 0.3, 0.0, m_tps * 0.1);
    const int64_t gpuStart = std::max(m_lastDone, submittedAt);
    if (m_lastDone > 0 && doneAt > gpuStart) {
        const double spacing = static_cast<double>(doneAt - gpuStart);
        // A completion a quarter second after the last is a pause, not a frame.
        if (spacing < m_tps * 0.25) {
            // The second shortest of the last 8: the wait ends when this thread
            // wakes up, which a busy CPU can delay by a few ms, so long samples
            // are often wake-up delay, not GPU work. Eight samples follow a
            // heavier scene within eight frames.
            m_spacings[static_cast<size_t>(m_spacingNext)] = spacing;
            m_spacingNext = (m_spacingNext + 1) % kSpacings;
            m_spacingCount = std::min(m_spacingCount + 1, kSpacings);
            double shortest = m_tps, second = m_tps;
            for (int i = 0; i < m_spacingCount; ++i) {
                const double v = m_spacings[static_cast<size_t>(i)];
                if (v < shortest) { second = shortest; shortest = v; }
                else if (v < second) second = v;
            }
            m_gpuFrame = m_spacingCount >= 4 ? second : shortest;
        }
    }
    m_lastDone = doneAt;
}

bool GpuQueueEstimator::Engaged() const {
    if (m_frames < kHistory / 2) return false;
    return std::popcount(m_waitBits) * 2 >= kHistory && m_gpuFrame > 0;
}

GpuCutPlan GpuQueueEstimator::Plan(int64_t doneAt) const {
    GpuCutPlan plan;
    plan.release = doneAt;
    if (!Engaged()) return plan;
    plan.cutting = true;
    const double extra = m_delay;
    plan.release = doneAt + static_cast<int64_t>(std::llround(extra));
    return plan;
}

} // namespace spikebuster::core
