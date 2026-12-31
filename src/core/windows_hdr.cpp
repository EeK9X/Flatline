#include "core/windows_hdr.h"

namespace spikebuster::core {

HdrStep HdrKeeper::Next(const HdrKeepFacts& f) {
    if (!f.known) return HdrStep::None;
    if (m_ours && !f.on) return f.nowMs < m_settledMs ? HdrStep::None : HdrStep::Release;
    if (f.game) {
        m_goneMs = -1;
        // On by a click in Flatline while this game ran: as if it had been turned on for the game.
        if (f.on && m_clickedFor == f.game) { m_ours = true; m_clickedFor = 0; }
        if (m_asked == f.game) return HdrStep::None;
        if (f.on) { m_asked = f.game; return HdrStep::None; }
        if (!f.ready || !f.supported) return HdrStep::None;
        m_turningOnFor = f.game;
        m_settledMs = f.nowMs + kSettleMs;
        return HdrStep::TurnOn;
    }
    if (!m_ours) return HdrStep::None;
    if (m_goneMs < 0) m_goneMs = f.nowMs;
    return f.nowMs - m_goneMs >= kCloseMs ? HdrStep::TurnOff : HdrStep::None;
}

void HdrKeeper::Done(HdrStep step, bool ok) {
    switch (step) {
    case HdrStep::TurnOn: m_ours = ok; m_asked = m_turningOnFor; break;
    case HdrStep::TurnOff: m_ours = !ok; m_asked = 0; m_goneMs = -1; break;   // Refused: again in a while.
    case HdrStep::Release: m_ours = false; m_goneMs = -1; break;
    case HdrStep::None: break;
    }
}

void HdrKeeper::Clicked(bool on, uint32_t running) {
    m_clickedFor = on ? running : 0;
    m_asked = running;   // Whatever the user picked stands for this game.
    if (!on) { m_ours = false; m_goneMs = -1; }
}

} // namespace spikebuster::core
