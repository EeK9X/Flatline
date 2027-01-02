// FlatlinePacer.dll (2.26): whole frames for Hide tearing in Vulkan and Direct3D 9 (core/tear_hide.h).
//
// Direct3D 10 to 12 and OpenGL take "wait for the refresh" with each frame. These two take it when the game sets up:
//   Vulkan: with a swap chain (present_mode.h). Flatline asks a game it has been in from the start for a new one.
//   Direct3D 9: with the device, and again with each Reset (going back to an exclusive fullscreen game is one). Only in
//   exclusive fullscreen: in a window the game's frames go to Windows' compositor, which shows whole ones only.
// Until then the tear line hides tearing (Can::FromTheStart), and Flatline joins the game at its next start.
#pragma once

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <d3d9.h>

#include "pacer/present_mode.h"

namespace flatline::whole {

using Can = presentmode::Chains::Can;

// What the limiter says with each frame, once (DXVK presents from another thread meanwhile). Undecided: no word about the display yet.
enum class Now { Undecided, InUse, LeftAlone };
void Say(Now now);
bool InUse();
// The user wants whole frames in this game (PacerBlock::tearHide) and nothing speaks against them. What the game sets up
// from now on gets them.
bool Wanted();

// Direct3D 9. What the game asked for, or `copy` with the refresh waited for. `group`: a device for several displays.
D3DPRESENT_PARAMETERS* D3D9Parameters(D3DPRESENT_PARAMETERS* game, bool group, D3DPRESENT_PARAMETERS& copy);
void D3D9Refused();   // The device wouldn't be made that way.
// One of the two is set. A Direct3D 9 that draws through Vulkan (DXVK) is asked there.
Can D3D9(IDirect3DDevice9* device, IDirect3DSwapChain9* chain);

// Vulkan, for the hooks in motion_vulkan.cpp and pacer_dll.cpp.
presentmode::Chains& VulkanChains();
// After a present. `direct3D`: a runtime's, under the Direct3D game that Flatline paces.
VkResult AfterVulkanPresent(const VkPresentInfoKHR* info, VkResult result, bool direct3D);

} // namespace flatline::whole
