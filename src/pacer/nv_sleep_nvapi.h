// FlatlinePacer.dll: the NVIDIA driver's low latency calls for Direct3D, through NVAPI (MIT). Apart from nv_sleep.cpp
// because NVAPI only builds with MSVC: tools/wine-loadcap.sh leaves this file out.
#pragma once

#include <windows.h>
#include <unknwn.h>

#include <cstdint>

namespace flatline::nvsleep::nvapi {

bool Ready();   // An NVIDIA driver is there.
bool SetMode(IUnknown* device, bool on, uint32_t intervalUs);
bool GameSleeps(IUnknown* device);   // The game already drives the driver's sleep (its own Reflex).
void Sleep(IUnknown* device);        // May wait for up to a frame.

} // namespace flatline::nvsleep::nvapi
