#include "driver_pacing.h"

#include <algorithm>
#include <cmath>

#include "core/frame_pacer.h"
#include "core/pacer_protocol.h"

namespace spikebuster::core {

DriverPacingRequest DriverPacingFor(bool settingOn, bool lowLatency, double capFps, ReflexSupport reflex) {
    if (!settingOn || !lowLatency || capFps <= 0) return DriverPacingRequest::Off;
    // Unknown (files still being read) counts as no Reflex: the DLL also asks the
    // driver whether the game sleeps on its own before it turns anything on.
    if (reflex == ReflexSupport::Yes) return DriverPacingRequest::LeaveAlone;
    return DriverPacingRequest::On;
}

bool DriverPacingOffered(const DriverPacingSituation& s) {
    if (!s.lowLatency || !s.nvidia) return false;
    if (s.settingOn) return true;
    const bool directX = s.presentApi == kMotionApiD3D11 || s.presentApi == kMotionApiD3D12;
    // Unknown Reflex counts as none, as in DriverPacingFor.
    return s.flatlinePaces && s.game64 && directX && s.reflex != ReflexSupport::Yes;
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

const wchar_t* DriverPacingText(DriverPacingState state) {
    switch (state) {
    case DriverPacingState::Active: return L"The NVIDIA driver paces this game.";
    case DriverPacingState::NotNvidia: return L"NVIDIA driver pacing needs an NVIDIA graphics card, so Flatline paces.";
    case DriverPacingState::NotSupported: return L"NVIDIA driver pacing needs a 64-bit DirectX 11 or 12 game, so Flatline paces.";
    case DriverPacingState::GameReflex: return L"This game uses NVIDIA Reflex itself, so Flatline leaves the driver alone and paces.";
    case DriverPacingState::Failed: return L"The NVIDIA driver turned down its pacing for this game, so Flatline paces.";
    case DriverPacingState::Off: break;
    }
    return nullptr;
}

} // namespace spikebuster::core
