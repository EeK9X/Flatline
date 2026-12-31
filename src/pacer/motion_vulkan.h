// FlatlinePacer.dll: motion clarity for Vulkan games (1.25).
//
// Vulkan hands out nothing about a swap chain after it is made (no format, no
// size, no queue family), so the DLL has to see the game set up: it hooks the
// loader's vkCreateDevice and vkCreateWin32SurfaceKHR, and through each new
// device the swap chain functions. A swap chain made while a motion mode is on
// waits for V-SYNC (FIFO) and can be copied and cleared; the refreshes are then
// drawn with Flatline's own command buffers on the game's present queue, into
// images Flatline acquires from the game's swap chain (Vulkan games always ask
// which image is next, so taking turns with the game is safe).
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

// Hooks the Vulkan loader (vulkan-1.dll, loaded). Safe to call more than once.
bool Install(HMODULE loader, HookFn hook, HookPresentFn hookPresent);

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
