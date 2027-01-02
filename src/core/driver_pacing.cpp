#include "driver_pacing.h"

#include <algorithm>
#include <cmath>

#include "core/frame_pacer.h"

namespace spikebuster::core {

DriverPacingRequest DriverPacingFor(int pacing, ReflexSupport reflex) {
    if (pacing != kPacingNvidia) return DriverPacingRequest::Off;
    // Unknown (files still being read) counts as no Reflex: the DLL also asks the
    // driver whether the game sleeps on its own before it turns anything on.
    if (reflex == ReflexSupport::Yes) return DriverPacingRequest::LeaveAlone;
    return DriverPacingRequest::On;
}

bool DriverPacingPossible(const DriverPacingSituation& s) {
    return s.presentApi != kMotionApiOpenGl && s.reflex != ReflexSupport::Yes;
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

bool DriverMode::OnFrame(Driver& driver, DriverPacingRequest request, uint32_t intervalUs, double frameUs, DriverPacingState& state) {
    if (request != DriverPacingRequest::On || intervalUs == 0) {
        // With a Reflex of its own the game sets its mode again when it changes it: only Flatline's is turned off.
        TurnOff(&driver);
        state = request == DriverPacingRequest::LeaveAlone ? DriverPacingState::GameReflex : DriverPacingState::Off;
        return false;
    }
    if (m_gameSleeps || (!m_on && driver.GameSleeps())) {
        m_gameSleeps = true;
        state = DriverPacingState::GameReflex;
        return false;
    }
    if (!m_failed && (!m_on || intervalUs != m_appliedUs)) {
        if (driver.SetMode(true, intervalUs)) {
            m_on = true;
            m_appliedUs = intervalUs;
        } else if (!m_on) {
            m_failed = true;
        }
    }
    if (m_on && !m_check.OnFrame(frameUs, intervalUs)) GiveUp(driver);
    state = m_on ? DriverPacingState::Active : DriverPacingState::Failed;
    return m_on;
}

void DriverMode::TurnOff(Driver* driver) {
    if (m_on && driver) driver->SetMode(false, 0);
    m_check.Reset();
    m_on = false;
    m_late = 0;
    m_appliedUs = 0;
}

void DriverMode::Held(Driver& driver, Hold hold) {
    m_late = hold == Hold::Late ? m_late + 1 : 0;
    if (hold == Hold::Refused || m_late >= kLateInARow) GiveUp(driver);
}

void DriverMode::GiveUp(Driver& driver) {
    TurnOff(&driver);
    m_failed = true;
}

void DriverMode::Forget(Driver* driver) {
    TurnOff(driver);
    m_gameSleeps = m_failed = false;
}

VulkanPacingPlan PlanVulkanPacing(const std::vector<std::string_view>& game, const std::vector<std::string_view>& offered, bool nvidiaCard) {
    const auto in = [](const std::vector<std::string_view>& list, std::string_view name) { return std::find(list.begin(), list.end(), name) != list.end(); };
    VulkanPacingPlan plan;
    if (!in(game, "VK_KHR_swapchain")) return plan;   // Nothing it shows comes from this device.
    if (in(game, "VK_NV_low_latency2") || in(game, "VK_NV_low_latency")) {
        plan.state = DriverPacingState::GameReflex;
        return plan;
    }
    if (!nvidiaCard) {
        plan.state = DriverPacingState::NotNvidia;
        return plan;
    }
    // The extension needs timeline semaphores and either form of present ids.
    std::vector<const char*> needed{"VK_NV_low_latency2", "VK_KHR_timeline_semaphore"};
    if (!in(game, "VK_KHR_present_id2")) needed.push_back("VK_KHR_present_id");
    for (const char* name : needed) {
        if (in(game, name)) continue;
        if (!in(offered, name)) return {};
        plan.add.push_back(name);
    }
    plan.state = DriverPacingState::Active;
    return plan;
}

const wchar_t* DriverPacingText(DriverPacingState state) {
    switch (state) {
    case DriverPacingState::Active: return L"The NVIDIA driver paces this game.";
    case DriverPacingState::NotNvidia: return L"Needs an NVIDIA graphics card, so Flatline paces.";
    case DriverPacingState::NotSupported: return L"NVIDIA can't pace this game, so Flatline does.";
    case DriverPacingState::GameReflex: return L"This game has NVIDIA Reflex, so Flatline paces.";
    case DriverPacingState::Failed: return L"The NVIDIA driver can't pace this game, so Flatline does.";
    case DriverPacingState::LateLoad: return L"Restart the game once so the NVIDIA driver can pace it.";
    case DriverPacingState::Off: break;
    }
    return nullptr;
}

} // namespace spikebuster::core
