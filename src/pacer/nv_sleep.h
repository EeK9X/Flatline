// FlatlinePacer.dll (1.57, Experimental): NVIDIA driver low latency
// (core/driver_pacing.h). Talks to the NVIDIA driver through NVAPI (MIT):
// NvAPI_D3D_SetSleepMode turns the driver's low latency mode on with the cap as
// its minimum frame interval, NvAPI_D3D_Sleep lets the driver hold the game at
// the start of each frame. Direct3D 11 and 12, 64-bit only; the 32-bit DLL
// reports NotSupported.
//
// All calls come from the game's present thread, after Present returns.
#pragma once

#include <windows.h>
#include <dxgi.h>

#include <cstdint>

#include "core/driver_pacing.h"

namespace flatline::nvsleep {

// Before Present on the primary DXGI swap chain: notes its Direct3D 11 or 12
// device (cheap when the swap chain is the same as last time).
void NoteSwapChain(IDXGISwapChain* swapChain);
// The game presents with another API now: let go of the device (and turn the
// driver's mode off first if Flatline turned it on).
void Forget();

// After Present, once per frame. Turns the driver's mode on, updates its
// interval, or turns it off, as `request` says. With On and a state of Active
// it then calls NvAPI_D3D_Sleep (the driver may wait here) and returns true:
// Flatline's own waits stand aside for this frame. `intervalUs`: the cap
// (Flicker Guard already applied), 0 none.
bool AfterPresent(spikebuster::core::DriverPacingRequest request, uint32_t intervalUs,
                  spikebuster::core::DriverPacingState& state);

// Whether the driver paces now (set by AfterPresent): the wait before Present
// is skipped too.
bool Active();

} // namespace flatline::nvsleep
