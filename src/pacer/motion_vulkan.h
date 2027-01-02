// FlatlinePacer.dll: motion clarity for Vulkan games (1.25).
//
// Vulkan hands out nothing about a swap chain after it is made (no format, no
// size, no queue family), so the DLL has to see the game set up: it hooks the
// loader's vkCreateDevice and vkCreateWin32SurfaceKHR, and through each new
// device the swap chain functions. Since 2.24 the finished frames go to motion
// clarity's presenter (motion_grab_vulkan.h); the fixes for HDR games are drawn
// into the game's own frame here.
//
// When Flatline joins a game that already set up Vulkan, motion clarity says
// "restart the game"; Flatline loads into games with a motion mode as they
// start (main.cpp), so the next start works.
#pragma once

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#define VK_NO_PROTOTYPES
#include <vulkan/vulkan_core.h>

namespace flatline::motion::vulkan {

// Creates and turns on one hook (MinHook). True when hooked (or already hooked).
using HookFn = bool (*)(void* target, void* detour, void** original);
// Hooks a device's vkQueuePresentKHR into the limiter's present hook.
using HookPresentFn = bool (*)(void* target);
// 2.26: a swap chain is over (destroyed, or replaced by a new one): the next one is paced from its first frame.
using ChainOverFn = void (*)(VkSwapchainKHR chain);

// Hooks the Vulkan loader (vulkan-1.dll, loaded). Safe to call more than once.
bool Install(HMODULE loader, HookFn hook, HookPresentFn hookPresent, ChainOverFn chainOver);

// What the app and the presenter tell a swap chain by.
inline void* SwapchainKey(VkSwapchainKHR swapchain) { return reinterpret_cast<void*>(static_cast<uintptr_t>((uint64_t)(swapchain))); }

// Motion clarity (2.24): the frame goes to the presenter. False: not running; present it as usual.
bool ShowMotion(VkQueue queue, const VkPresentInfoKHR* info, PFN_vkQueuePresentKHR present, VkResult& result);

// From the vkQueuePresentKHR hook. False: not handled; call `present` as usual.
bool Present(VkQueue queue, const VkPresentInfoKHR* info, PFN_vkQueuePresentKHR present, VkResult& result);

// A queue of a device Flatline saw the game make, for the GPU's markers (gpu_fence.h, 1.95).
struct QueueInfo {
    VkDevice device = VK_NULL_HANDLE;
    uint32_t family = 0;
    VkQueueFlags flags = 0;   // What the queue's family can do.
    PFN_vkQueueSubmit queueSubmit = nullptr;
    PFN_vkCreateFence createFence = nullptr;
    PFN_vkDestroyFence destroyFence = nullptr;
    PFN_vkResetFences resetFences = nullptr;
    PFN_vkWaitForFences waitForFences = nullptr;
};
// False: the device was made before Flatline came.
bool FindQueue(VkQueue queue, QueueInfo& info);

} // namespace flatline::motion::vulkan
