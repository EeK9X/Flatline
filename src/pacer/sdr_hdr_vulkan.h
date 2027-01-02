// FlatlinePacer.dll: SDR to HDR for Vulkan games (2.21), as sdr_hdr.h does it for Direct3D 11 and 12: the game's SDR swap
// chain is made 16-bit float (scRGB), and the game gets images in its own format instead, the stand-ins. Every present
// draws the stand-in into the real image. motion_vulkan.cpp owns the hooks on the device and calls in here.
//
// Vulkan only offers scRGB with an instance extension most games don't turn on, so Flatline has to be there before the
// game makes its instance. A game whose swap chain came before Windows HDR is asked for a new one.
#pragma once

#include "pacer/motion_vulkan.h"

#include <vector>

namespace flatline::sdrhdr::vulkan {

using HookFn = bool (*)(void* target, void* detour, void** original);

// The loader is there: hooks the instance and what the game asks about its surface, so it goes on without HDR formats
// it didn't ask for. Once; also from the DLL load notification, so it may not load a DLL.
void HoldGame(HMODULE loader, HookFn hookNow);
// The device hooks are in, or can't be: the game goes on.
void LetGameGo();

struct DeviceInfo {
    VkDevice device = VK_NULL_HANDLE;
    VkPhysicalDevice physical = VK_NULL_HANDLE;
    PFN_vkGetDeviceProcAddr getProc = nullptr;
};

// vkCreateSwapchainKHR. False: not made HDR, and nothing was made; `spent`: the game's old swap chain can't be passed on.
// `copies`: its images can also be copied from, for motion clarity (0: not on this display).
bool CreateSwapchain(const DeviceInfo& device, HWND window, PFN_vkCreateSwapchainKHR create, const VkSwapchainCreateInfoKHR& info,
                     VkImageUsageFlags copies, const VkAllocationCallbacks* allocator, VkSwapchainKHR* swapchain, bool& spent);
// The images of one just made, which its picture is drawn into; `info` is changed to what they are.
std::vector<VkImage> RealImages(VkSwapchainKHR swapchain, VkSwapchainCreateInfoKHR& info, VkImageUsageFlags copies);
// A swap chain that stays the game's own was made: what it looks like, for the state.
void NoteSwapchain(const DeviceInfo& device, HWND window, VkSwapchainKHR swapchain, const VkSwapchainCreateInfoKHR& info);
// The stand-ins of a swap chain made HDR. False: not one of those.
bool Images(VkSwapchainKHR swapchain, uint32_t* count, VkImage* images, VkResult& result);
// Before the swap chain goes: another thread may get the same handle for a new one right after. Before the device goes.
void ForgetSwapchain(VkSwapchainKHR swapchain);
void ForgetDevice(VkDevice device);

// The game's present. True: it shows a swap chain made HDR, so it was drawn and presented here with `present`. `primary`:
// the swap chain the app reports on. `motion`: it goes to motion clarity, where that runs.
bool Present(VkQueue queue, const VkPresentInfoKHR* info, PFN_vkQueuePresentKHR present, bool primary, bool motion, VkResult& result);
// Something in this game presents with Vulkan.
bool Presents();
// After a primary one: asks the game for a new swap chain when Windows HDR came on since it was made.
VkResult AfterPresent(const VkPresentInfoKHR* info, VkResult result);

} // namespace flatline::sdrhdr::vulkan
