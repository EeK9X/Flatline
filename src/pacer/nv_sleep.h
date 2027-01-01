// FlatlinePacer.dll (1.57): NVIDIA driver low latency
// (core/driver_pacing.h). Turns the driver's low latency mode on with the cap as
// its minimum frame interval, and lets the driver hold the game at the start of
// each frame: in Direct3D 9 to 12 through NVAPI (nv_sleep_nvapi.h), in Vulkan
// with a device extension (nv_sleep_vulkan.h).
//
// All calls come from the game's present thread, after Present returns.
#pragma once

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <d3d9.h>
#include <dxgi.h>
#define VK_NO_PROTOTYPES
#include <vulkan/vulkan_core.h>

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
// The same for Vulkan: the swap chain the game is about to present.
void NoteVulkan(VkSwapchainKHR swapchain);
// Before a Vulkan swap chain goes.
void ForgetVulkan(VkSwapchainKHR swapchain);
// The game presents with another API now: let go of the device (and turn the
// driver's mode off first if Flatline turned it on).
void Forget();

// After Present, once per frame. Turns the driver's mode on, updates its
// interval, or turns it off, as `request` says. With On and a state of Active
// it then asks the driver to hold the game (it may wait here) and returns true:
// Flatline's own waits stand aside for this frame. `intervalUs`: the cap
// (Flicker Guard already applied), 0 none. `frameUs`: the time since the frame before.
bool AfterPresent(spikebuster::core::DriverPacingRequest request, uint32_t intervalUs, double frameUs,
                  spikebuster::core::DriverPacingState& state);

// Whether the driver paces now (set by AfterPresent): the wait before Present
// is skipped too.
bool Active();

} // namespace flatline::nvsleep
