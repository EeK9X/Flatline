// Flatline core (1.57): NVIDIA driver low latency.
//
// With NVIDIA picked in a game's Pacing row (Overview; 2.11, a check box for every
// game before), Low latency pacing hands the cap to the NVIDIA driver instead of
// Flatline's own timer: FlatlinePacer.dll
// calls NvAPI_D3D_SetSleepMode (low latency mode on, minimum frame interval =
// the cap) and NvAPI_D3D_Sleep once per frame, right after the game's Present
// (the start of its next frame). The driver then holds the game just long
// enough that its frames don't wait in line for the GPU, and caps the rate.
//
// Direct3D 9 to 12 on NVIDIA only. NVIDIA names Direct3D 11 and 12; in 9 and 10 the driver may refuse,
// or accept and hold nothing (DriverCapCheck), and then Flatline paces. NVIDIA has a separate interface
// for Vulkan, which Flatline doesn't use yet, and none for OpenGL.
// Games with NVIDIA Reflex of their own are left alone: their Reflex is better
// (it knows where the game reads input). Nothing is stored: the driver forgets
// the setting when the game closes, and turning it off resets it at once.
//
// No Windows headers: unit tested on any platform.
#pragma once

#include <cstdint>

#include "core/pacer_protocol.h"
#include "core/reflex.h"

namespace spikebuster::core {

// The Pacing row's choices, as saved in GameRule::pacing. NVIDIA is
// Low latency (PacingPoint::LowLatency) with the driver's cap on top.
inline constexpr int kPacingSmooth = 0, kPacingLowLatency = 1, kPacingNvidia = 2;
// No choice of the game's own: Flatline picks (core/auto_pacing.h).
inline constexpr int kPacingAuto = -1;
constexpr PacingPoint PointOf(int pacing) { return pacing == kPacingSmooth ? PacingPoint::Smooth : PacingPoint::LowLatency; }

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
    NotSupported = 3,  // Not Direct3D 9 to 12: Flatline paces.
    GameReflex = 4,    // The game uses NVIDIA Reflex itself: left alone, Flatline paces.
    Failed = 5,        // The driver refused the setting or doesn't hold the cap: Flatline paces.
};

// The request for the current game with this pacing. `capFps`: the live cap (0: no cap).
DriverPacingRequest DriverPacingFor(int pacing, double capFps, ReflexSupport reflex);

// Whether NVIDIA can be picked for the game (2.11). What isn't known yet (no game running, files
// still being read) counts as fine: Flatline paces itself wherever the driver turns out not to.
struct DriverPacingSituation {
    uint32_t presentApi = 0;       // PacerBlock::presentApi (0: not known yet, or no game running).
    ReflexSupport reflex = ReflexSupport::Unknown;
};
bool DriverPacingPossible(const DriverPacingSituation& s);

// The choice after the in-game shortcut: Auto, Smooth, Low latency, NVIDIA (where it can be picked), Auto.
int NextPacing(int pacing, bool nvidiaPossible);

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

// Does the driver hold the cap it accepted? Without this, a game whose driver mode does nothing would
// run with no cap at all, because Flatline's own waits stand aside.
class DriverCapCheck {
public:
    // One call per frame while the driver paces, with the time since the last frame. False once
    // kFrames in a row were on average more than a tenth shorter than the driver was asked for.
    bool OnFrame(double frameUs, uint32_t intervalUs);
    void Reset() { m_frames = 0; m_sumUs = m_sumWantedUs = 0; }
    static constexpr int kFrames = 120;

private:
    int m_frames = 0;
    double m_sumUs = 0, m_sumWantedUs = 0;
};

// One line for the limiter tooltip and the report, or nullptr for Off.
const wchar_t* DriverPacingText(DriverPacingState state);

} // namespace spikebuster::core
