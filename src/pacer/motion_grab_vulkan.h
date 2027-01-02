// FlatlinePacer.dll: a Vulkan game's frames for motion clarity's presenter (2.25).
//
// The presenter's images are Direct3D 11 textures. The game's device opens them by handle, where it was made with the
// extensions for that: Flatline adds them as the game makes its device, so motion clarity has to be on when the game starts.
// A device without them, or a driver that refuses, gets the slower way: each frame is read into the PC's memory, and goes
// back to the graphics card from there, one frame later.
//
// The copy is one command buffer on the queue the game presents on. It waits for what the game's present would have waited
// for, and the present waits for the copy.
#pragma once

#include <functional>
#include <vector>

#include "pacer/vulkan_device.h"

namespace flatline::motion::vulkan {

struct Sharing { bool images = false, fence = false; };   // What the device was made with.

// Makes the game's device, with the extensions above where the card has them. `create`: vkCreateDevice with that list.
VkResult CreateSharingDevice(HMODULE loader, VkPhysicalDevice physical, const VkDeviceCreateInfo& info,
                             const std::function<VkResult(const VkDeviceCreateInfo&)>& create, Sharing& sharing);

struct GameDevice {
    HMODULE loader = nullptr;
    PFN_vkGetDeviceProcAddr getProc = nullptr;
    VkDevice device = VK_NULL_HANDLE;
    VkPhysicalDevice physical = VK_NULL_HANDLE;
    Sharing sharing;
    VkQueue queue = VK_NULL_HANDLE;   // The one it presents on.
    uint32_t family = 0;
    VkQueueFlags flags = 0;
};

struct GameChain {
    VkSwapchainKHR handle = VK_NULL_HANDLE;
    HWND window = nullptr;
    VkFormat format = VK_FORMAT_UNDEFINED;
    VkColorSpaceKHR colorSpace = VK_COLOR_SPACE_SRGB_NONLINEAR_KHR;
    VkExtent2D extent{};
    std::vector<VkImage> images;
    bool exclusive = false;   // The game takes the whole display for itself.
};

// Before the device goes, once its swap chains are forgotten.
void ForgetDevice(VkDevice device);

// The game's present. False: not running (the block's state says why), and nothing was done.
bool ShowFrame(const GameDevice& device, const GameChain& chain, const VkPresentInfoKHR& info, PFN_vkQueuePresentKHR present, VkResult& result);

} // namespace flatline::motion::vulkan
