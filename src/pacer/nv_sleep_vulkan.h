// FlatlinePacer.dll (2.22): NVIDIA driver low latency for Vulkan games, with the device extension VK_NV_low_latency2
// (Khronos registry, revision 3). vkSetLatencySleepModeNV turns it on for a swap chain with the cap as its minimum
// interval. vkLatencySleepNV returns at once and signals a timeline semaphore when the game may go on, so Flatline waits
// for that. NVIDIA's NvAPI_Vulkan_* calls do the same and are deprecated since driver 565.
//
// The extension can only be turned on as the game makes its device, so Flatline has to be there by then, with NVIDIA
// pacing picked. motion_vulkan.cpp owns the hooks and calls in here.
#pragma once

#include "pacer/motion_vulkan.h"

#include <cstdint>

#include "core/driver_pacing.h"

namespace flatline::nvsleep::vulkan {

// vkCreateDevice: `create` with the extensions added, where NVIDIA pacing is `wanted` and possible. If that fails, as the
// game asked.
VkResult CreateDevice(HMODULE loader, bool wanted, PFN_vkCreateDevice create, VkPhysicalDevice physical, const VkDeviceCreateInfo* info,
                      const VkAllocationCallbacks* allocator, VkDevice* device);
// Before the device goes.
void ForgetDevice(VkDevice device);

// vkCreateSwapchainKHR: one the driver can pace, where the device can do that, else or if that fails as `info` says. A
// failed try uses up info.oldSwapchain, which is cleared. Before the swap chain goes: nvsleep::ForgetVulkan.
VkResult CreateSwapchain(PFN_vkCreateSwapchainKHR create, VkDevice device, VkSwapchainCreateInfoKHR& info, const VkAllocationCallbacks* allocator,
                         VkSwapchainKHR* swapchain);
void ForgetSwapchain(VkSwapchainKHR swapchain);

// Active: the driver can pace this swap chain. Else why not.
spikebuster::core::DriverPacingState StateOf(VkSwapchainKHR swapchain);
bool SetMode(VkSwapchainKHR swapchain, bool on, uint32_t intervalUs);
// Holds the game until the driver lets it go, at most `timeoutMs`.
spikebuster::core::DriverMode::Hold Sleep(VkSwapchainKHR swapchain, uint32_t timeoutMs);

} // namespace flatline::nvsleep::vulkan
