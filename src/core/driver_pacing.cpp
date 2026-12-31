#include "driver_pacing.h"

#include <algorithm>
#include <cmath>

#include "core/frame_pacer.h"

namespace spikebuster::core {

DriverPacingRequest DriverPacingFor(int pacing, double capFps, ReflexSupport reflex) {
    if (pacing != kPacingNvidia || capFps <= 0) return DriverPacingRequest::Off;
    // Unknown (files still being read) counts as no Reflex: the DLL also asks the
    // driver whether the game sleeps on its own before it turns anything on.
    if (reflex == ReflexSupport::Yes) return DriverPacingRequest::LeaveAlone;
    return DriverPacingRequest::On;
}

bool DriverPacingPossible(const DriverPacingSituation& s) {
    return s.presentApi != kMotionApiVulkan && s.presentApi != kMotionApiOpenGl && s.reflex != ReflexSupport::Yes;
}

int NextPacing(int pacing, bool nvidiaPossible) {
    if (pacing == kPacingAuto) return kPacingSmooth;
    if (pacing == kPacingSmooth) return kPacingLowLatency;
    return pacing == kPacingLowLatency && nvidiaPossible ? kPacingNvidia : kPacingAuto;
}

uint32_t DriverIntervalUs(int32_t targetMilliFps) {
    if (targetMilliFps <= 0) return 0;
    return static_cast<uint32_t>(std::llround(1e9 / static_cast<double>(targetMilliFps)));
}

uint32_t DriverIntervalRamp::Step(uint32_t targetUs, bool ramp) {
    if (!ramp || targetUs == 0 || m_current == 0) {
        m_current = targetUs;
        return m_current;
    }
    const double step = std::max(1.0, m_current * FramePacer::RampStep());
    const double diff = static_cast<double>(targetUs) - static_cast<double>(m_current);
    if (std::abs(diff) <= step) m_current = targetUs;
    else m_current = static_cast<uint32_t>(std::llround(m_current + (diff > 0 ? step : -step)));
    return m_current;
}

bool DriverCapCheck::OnFrame(double frameUs, uint32_t intervalUs) {
    if (intervalUs == 0 || frameUs <= 0) return true;
    m_sumUs += frameUs;
    m_sumWantedUs += intervalUs;
    if (++m_frames < kFrames) return true;
    const bool holds = m_sumUs >= m_sumWantedUs * 0.9;
    Reset();
    return holds;
}

const wchar_t* DriverPacingText(DriverPacingState state) {
    switch (state) {
    case DriverPacingState::Active: return L"The NVIDIA driver paces this game.";
    case DriverPacingState::NotNvidia: return L"Needs an NVIDIA graphics card, so Flatline paces.";
    case DriverPacingState::NotSupported: return L"Needs a DirectX game, so Flatline paces.";
    case DriverPacingState::GameReflex: return L"This game has NVIDIA Reflex, so Flatline paces.";
    case DriverPacingState::Failed: return L"The NVIDIA driver can't pace this game, so Flatline does.";
    case DriverPacingState::Off: break;
    }
    return nullptr;
}

} // namespace spikebuster::core
