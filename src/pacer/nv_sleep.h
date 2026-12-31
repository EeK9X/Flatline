// FlatlinePacer.dll (1.57): NVIDIA driver low latency
// (core/driver_pacing.h). Talks to the NVIDIA driver through NVAPI (MIT):
// NvAPI_D3D_SetSleepMode turns the driver's low latency mode on with the cap as
// its minimum frame interval, NvAPI_D3D_Sleep lets the driver hold the game at
// the start of each frame. Direct3D 9 to 12.
//
// All calls come from the game's present thread, after Present returns.
#pragma once

#include <windows.h>
#include <d3d9.h>
#include <dxgi.h>

#include <cstdint>

#include "core/driver_pacing.h"

namespace flatline::nvsleep {

// Before Present on the primary DXGI swap chain: notes its Direct3D 10, 11 or 12
// device (cheap when the swap chain is the same as last time).
void NoteSwapChain(IDXGISwapChain* swapChain);
// The same for Direct3D 9. The device is never referenced (the game counts on freeing
// it), so call this before every Present while Active() or asked for.
void NoteDeviceD3D9(IDirect3DDevice9* device);
// A Direct3D 9 device is being reset or is gone.
void ForgetD3D9(IUnknown* device);
// The game presents with another API now: let go of the device (and turn the
// driver's mode off first if Flatline turned it on).
void Forget();

// After Present, once per frame. Turns the driver's mode on, updates its
// interval, or turns it off, as `request` says. With On and a state of Active
// it then calls NvAPI_D3D_Sleep (the driver may wait here) and returns true:
// Flatline's own waits stand aside for this frame. `intervalUs`: the cap
// (Flicker Guard already applied), 0 none. `frameUs`: the time since the frame before.
bool AfterPresent(spikebuster::core::DriverPacingRequest request, uint32_t intervalUs, double frameUs,
                  spikebuster::core::DriverPacingState& state);

// Whether the driver paces now (set by AfterPresent): the wait before Present
// is skipped too.
bool Active();

} // namespace flatline::nvsleep
