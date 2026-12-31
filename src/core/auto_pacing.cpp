#include "auto_pacing.h"

#include <algorithm>

#include "core/driver_pacing.h"

namespace spikebuster::core {

AutoPacingReason AutoPacingRuledOut(const AutoPacingFacts& facts) {
    if (!facts.gpuCut) return AutoPacingReason::CutOff;
    if (facts.presentApi != 0 && facts.presentApi != kMotionApiD3D11 && facts.presentApi != kMotionApiD3D12) return AutoPacingReason::NotThisApi;
    if (facts.reflex == ReflexSupport::Yes) return AutoPacingReason::GameReflex;
    if (facts.frameGeneration) return AutoPacingReason::FrameGeneration;
    return AutoPacingReason::GpuKeepsUp;
}

void AutoPacing::Start(bool gpuMaxed) {
    *this = AutoPacing{};
    m_gpuMaxed = gpuMaxed;
    if (gpuMaxed) m_phase = Phase::LowLatency;
}

int AutoPacing::Pacing() const {
    return m_known && m_ruledOut == AutoPacingReason::GpuKeepsUp && m_phase != Phase::Watching ? kPacingLowLatency : kPacingSmooth;
}

void AutoPacing::Tick(const AutoPacingFacts& facts, const AutoPacingSample& sample) {
    m_ruledOut = AutoPacingRuledOut(facts);
    m_known = facts.presentApi != 0 && facts.reflex != ReflexSupport::Unknown;
    if (!m_known || m_ruledOut != AutoPacingReason::GpuKeepsUp) return;
    if (m_retryIn > 0) --m_retryIn;
    if (sample.fps <= 0 || sample.capFps <= 0) return;
    const bool below = sample.fps < sample.capFps * 0.95;
    switch (m_phase) {
    case Phase::Watching:
        m_below = std::max(0, m_below + (below ? 1 : -1));
        if (m_below < kBelowSeconds || m_retryIn > 0) break;
        m_phase = Phase::Trial;
        m_trial = m_trialCuts = 0;
        break;
    case Phase::Trial:
        if (sample.cutting) ++m_trialCuts;
        if (++m_trial < kTrialSeconds) break;
        m_below = m_atCap = 0;
        if (m_trialCuts * 2 >= kTrialSeconds) {
            m_phase = Phase::LowLatency;
            m_gpuMaxed = true;
        } else {
            m_phase = Phase::Watching;   // Something else holds the game back, such as the CPU.
            m_retryIn = kRetrySeconds;
        }
        break;
    case Phase::LowLatency:
        m_atCap = sample.cutting ? std::max(0, m_atCap - 10) : std::min(m_atCap + 1, static_cast<int>(kForgetSeconds));
        m_below = sample.cutting ? std::min(m_below + 1, static_cast<int>(kBelowSeconds)) : 0;
        if (m_atCap >= kForgetSeconds) m_gpuMaxed = false;
        else if (m_below >= kBelowSeconds) m_gpuMaxed = true;
        break;
    }
}

const wchar_t* AutoPacingText(AutoPacingReason reason, bool running) {
    if (!running) return L"Uses Smooth, or Low latency in games that max out the graphics card.";
    switch (reason) {
    case AutoPacingReason::GpuKeepsUp: return L"Uses Smooth now. Switches to Low latency if this game maxes out the graphics card.";
    case AutoPacingReason::GpuMaxedOut: return L"Uses Low latency, because this game maxes out the graphics card.";
    case AutoPacingReason::GameReflex: return L"Uses Smooth, because this game has NVIDIA Reflex of its own.";
    case AutoPacingReason::FrameGeneration: return L"Uses Smooth, because this game has frame generation.";
    case AutoPacingReason::NotThisApi: return L"Uses Smooth. Switching to Low latency by itself needs a DirectX 11 or 12 game.";
    case AutoPacingReason::CutOff: return L"Uses Smooth, because Cut GPU lag is off in Settings.";
    }
    return L"";
}

} // namespace spikebuster::core
