// Flatline core (1.57): NVIDIA driver low latency.
//
// With "Let the NVIDIA driver pace Low latency" on (Overview, under Pacing; 1.91),
// Low latency pacing hands the cap to the NVIDIA driver instead of Flatline's
// own timer, as RTSS's "NVIDIA Reflex" limiter mode does: FlatlinePacer.dll
// calls NvAPI_D3D_SetSleepMode (low latency mode on, minimum frame interval =
// the cap) and NvAPI_D3D_Sleep once per frame, right after the game's Present
// (the start of its next frame). The driver then holds the game just long
// enough that its frames don't wait in line for the GPU, and caps the rate.
//
// Direct3D 11 and 12 on NVIDIA only, 64-bit games only (NVIDIA's own limits).
// Games with NVIDIA Reflex of their own are left alone: their Reflex is better
// (it knows where the game reads input). Nothing is stored: the driver forgets
// the setting when the game closes, and turning it off resets it at once.
//
// No Windows headers: unit tested on any platform.
#pragma once

#include <cstdint>

#include "core/reflex.h"

namespace spikebuster::core {

// What the app asks the DLL to do (PacerBlock::driverPacing).
enum class DriverPacingRequest : int32_t {
    Off = 0,         // Flatline paces; if the DLL turned the driver's mode on, it turns it off again.
    On = 1,          // The driver paces (Low latency with a cap).
    LeaveAlone = 2,  // The game has its own Reflex: don't touch the driver's mode at all.
};

// What the DLL is doing (PacerBlock::driverPacingState).
enum class DriverPacingState : int32_t {
    Off = 0,           // Not asked, or not Low latency.
    Active = 1,        // The NVIDIA driver paces this game.
    NotNvidia = 2,     // No NVIDIA driver (NvAPI didn't start).
    NotSupported = 3,  // Not Direct3D 11 or 12, or a 32-bit game: Flatline paces.
    GameReflex = 4,    // The game uses NVIDIA Reflex itself: left alone, Flatline paces.
    Failed = 5,        // The driver refused the setting: Flatline paces.
};

// The request for the current game. `settingOn`: the setting (off by default);
// `lowLatency`: Low latency pacing; `capFps`: the live cap (0: no cap).
DriverPacingRequest DriverPacingFor(bool settingOn, bool lowLatency, double capFps, ReflexSupport reflex);

// 1.91: whether the Overview offers the setting, under Pacing: only where it can work. While it is
// on, Low latency on an NVIDIA PC is enough, so it can be turned off without starting a game.
struct DriverPacingSituation {
    bool settingOn = false;
    bool flatlinePaces = false;    // A cap is on and Flatline's own limiter applies it.
    bool lowLatency = false;       // Low latency pacing.
    bool nvidia = false;           // An NVIDIA driver answered.
    bool game64 = false;           // The game is a 64-bit program.
    uint32_t presentApi = 0;       // PacerBlock::presentApi (0: not known yet, or no game running).
    ReflexSupport reflex = ReflexSupport::Unknown;
};
bool DriverPacingOffered(const DriverPacingSituation& s);

// The driver's minimum frame interval for a cap in 1/1000 fps, in whole
// microseconds rounded to nearest (0: no cap).
uint32_t DriverIntervalUs(int32_t targetMilliFps);

// Flicker Guard for the driver's cap: moves the interval sent to the driver
// toward the target by at most FramePacer::RampStep() per frame, as Flatline's
// own timer does, so an OLED's brightness drifts instead of jumping.
class DriverIntervalRamp {
public:
    // One call per frame. Returns the interval to send (the target at once
    // without `ramp`, on the first call, or when the target is 0).
    uint32_t Step(uint32_t targetUs, bool ramp);
    uint32_t Current() const { return m_current; }
    void Reset() { m_current = 0; }

private:
    uint32_t m_current = 0;
};

// One line for the limiter tooltip and the report, or nullptr for Off.
const wchar_t* DriverPacingText(DriverPacingState state);

} // namespace spikebuster::core
