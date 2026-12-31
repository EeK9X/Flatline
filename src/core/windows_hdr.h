// Windows HDR for a game that Flatline makes HDR (2.19): on while such a game runs, off again when it closes. Only HDR
// that Flatline turned on goes off: a display that was in HDR before the game stays in HDR.
#pragma once

#include <cstdint>

namespace spikebuster::core {

enum class HdrStep { None, TurnOn, TurnOff, Release };   // Release: someone else turned it off; Flatline forgets it.

struct HdrKeepFacts {
    uint32_t game = 0;         // The running game with "Make this game HDR" on (its process), 0: none.
    bool ready = false;        // Its picture is made for HDR: turning HDR on shows it.
    bool known = false;        // The display was read.
    bool supported = false;
    bool on = false;
    int64_t nowMs = 0;
};

class HdrKeeper {
public:
    // Call about once a second, and as such a game starts.
    HdrStep Next(const HdrKeepFacts& facts);
    // Windows did what Next asked, or refused.
    void Done(HdrStep step, bool ok);
    // Flatline closes while HDR is its own. One that was asked for just now can still come on.
    HdrStep Closing(bool known, bool on, int64_t nowMs) const { return known && !on && nowMs >= m_settledMs ? HdrStep::Release : HdrStep::TurnOff; }
    // The user turned Windows HDR on or off with Flatline's own switch while `running` (a process, 0: none) was the game.
    void Clicked(bool on, uint32_t running);
    // Flatline turned HDR on and hasn't turned it off yet. Saved, so a crash doesn't leave HDR on for good.
    bool Ours() const { return m_ours; }
    void Restore(bool ours) { m_ours = ours; }

private:
    static constexpr int64_t kCloseMs = 3000;   // A game that restarts itself doesn't switch the display twice.
    static constexpr int64_t kSettleMs = 10000;  // A display can take seconds to change.
    bool m_ours = false;
    int64_t m_settledMs = 0;
    uint32_t m_turningOnFor = 0;
    uint32_t m_asked = 0;      // The game HDR was turned on, or left alone, for: once for each start, so the user's own change stands.
    uint32_t m_clickedFor = 0;
    int64_t m_goneMs = -1;     // Since when no such game runs.
};

} // namespace spikebuster::core
