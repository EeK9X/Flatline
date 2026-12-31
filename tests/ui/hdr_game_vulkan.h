// The Vulkan game for the SDR to HDR test (2.21), as hdr_game.h: half of its window is mid gray (128), the rest dark gray
// (64). It makes a new swap chain when Vulkan says that the old one no longer fits, and shows how many it made.
#pragma once

#define VK_NO_PROTOTYPES
#include <windows.h>
#include <vulkan/vulkan.h>
#include <vulkan/vulkan_win32.h>

#include <algorithm>
#include <string>
#include <vector>

// 30: this PC has no Vulkan.
inline int RunVulkanHdrGame(HWND window) {
    const HMODULE loader = LoadLibraryW(L"vulkan-1.dll");
    const auto instanceProc = loader ? reinterpret_cast<PFN_vkGetInstanceProcAddr>(reinterpret_cast<void*>(GetProcAddress(loader, "vkGetInstanceProcAddr"))) : nullptr;
    if (!instanceProc) return 30;
    VkInstance instance = VK_NULL_HANDLE;
    const char* extensions[]{VK_KHR_SURFACE_EXTENSION_NAME, VK_KHR_WIN32_SURFACE_EXTENSION_NAME};
    const VkApplicationInfo app{VK_STRUCTURE_TYPE_APPLICATION_INFO, nullptr, "test game", 1, nullptr, 0, VK_API_VERSION_1_0};
    const VkInstanceCreateInfo instanceInfo{VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO, nullptr, 0, &app, 0, nullptr, 2, extensions};
    if (reinterpret_cast<PFN_vkCreateInstance>(instanceProc(nullptr, "vkCreateInstance"))(&instanceInfo, nullptr, &instance) != VK_SUCCESS) return 30;
#define GAME_VK(name) const auto name = reinterpret_cast<PFN_##name>(instanceProc(instance, #name)); if (!name) return 31;
    GAME_VK(vkEnumeratePhysicalDevices) GAME_VK(vkCreateWin32SurfaceKHR) GAME_VK(vkCreateDevice) GAME_VK(vkGetDeviceProcAddr)
    GAME_VK(vkGetPhysicalDeviceSurfaceSupportKHR) GAME_VK(vkGetPhysicalDeviceSurfaceFormatsKHR) GAME_VK(vkGetPhysicalDeviceSurfaceCapabilitiesKHR)
    GAME_VK(vkGetPhysicalDeviceSurfacePresentModesKHR)
#undef GAME_VK
    uint32_t count = 1;
    VkPhysicalDevice physical = VK_NULL_HANDLE;
    vkEnumeratePhysicalDevices(instance, &count, &physical);
    VkSurfaceKHR surface = VK_NULL_HANDLE;
    const VkWin32SurfaceCreateInfoKHR surfaceInfo{VK_STRUCTURE_TYPE_WIN32_SURFACE_CREATE_INFO_KHR, nullptr, 0, GetModuleHandleW(nullptr), window};
    if (!physical) return 30;
    VkBool32 presents = VK_FALSE;
    if (vkCreateWin32SurfaceKHR(instance, &surfaceInfo, nullptr, &surface) != VK_SUCCESS || vkGetPhysicalDeviceSurfaceSupportKHR(physical, 0, surface, &presents) != VK_SUCCESS || !presents) return 32;
    // Without V-SYNC where it can: Mesa under Wine sometimes never hears that a V-SYNC frame was shown, and waits forever.
    vkGetPhysicalDeviceSurfacePresentModesKHR(physical, surface, &count, nullptr);
    std::vector<VkPresentModeKHR> modes(count);
    vkGetPhysicalDeviceSurfacePresentModesKHR(physical, surface, &count, modes.data());
    const VkPresentModeKHR mode = std::count(modes.begin(), modes.end(), VK_PRESENT_MODE_IMMEDIATE_KHR) ? VK_PRESENT_MODE_IMMEDIATE_KHR : VK_PRESENT_MODE_FIFO_KHR;
    // What the game may choose from: formats it never asked Vulkan for would confuse it.
    vkGetPhysicalDeviceSurfaceFormatsKHR(physical, surface, &count, nullptr);
    std::vector<VkSurfaceFormatKHR> formats(count);
    vkGetPhysicalDeviceSurfaceFormatsKHR(physical, surface, &count, formats.data());
    bool sdrOnly = count > 0;
    for (const auto& f : formats) sdrOnly = sdrOnly && f.colorSpace == VK_COLOR_SPACE_SRGB_NONLINEAR_KHR;
    const float priority = 1;
    const VkDeviceQueueCreateInfo queueInfo{VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO, nullptr, 0, 0, 1, &priority};
    const char* swapchainName = VK_KHR_SWAPCHAIN_EXTENSION_NAME;
    const VkDeviceCreateInfo deviceInfo{VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO, nullptr, 0, 1, &queueInfo, 0, nullptr, 1, &swapchainName, nullptr};
    VkDevice device = VK_NULL_HANDLE;
    if (vkCreateDevice(physical, &deviceInfo, nullptr, &device) != VK_SUCCESS) return 33;
#define GAME_VK(name) const auto name = reinterpret_cast<PFN_##name>(vkGetDeviceProcAddr(device, #name)); if (!name) return 34;
    GAME_VK(vkGetDeviceQueue) GAME_VK(vkCreateSwapchainKHR) GAME_VK(vkDestroySwapchainKHR) GAME_VK(vkGetSwapchainImagesKHR) GAME_VK(vkAcquireNextImageKHR)
    GAME_VK(vkQueueSubmit) GAME_VK(vkQueuePresentKHR) GAME_VK(vkDeviceWaitIdle) GAME_VK(vkCreateCommandPool) GAME_VK(vkAllocateCommandBuffers)
    GAME_VK(vkBeginCommandBuffer) GAME_VK(vkEndCommandBuffer) GAME_VK(vkCreateSemaphore) GAME_VK(vkCreateRenderPass) GAME_VK(vkCreateImageView)
    GAME_VK(vkDestroyImageView) GAME_VK(vkCreateFramebuffer) GAME_VK(vkDestroyFramebuffer) GAME_VK(vkCmdBeginRenderPass) GAME_VK(vkCmdEndRenderPass) GAME_VK(vkCmdClearAttachments)
#undef GAME_VK
    VkQueue queue = VK_NULL_HANDLE;
    vkGetDeviceQueue(device, 0, 0, &queue);
    VkCommandPool pool = VK_NULL_HANDLE;
    const VkCommandPoolCreateInfo poolInfo{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO, nullptr, VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT, 0};
    vkCreateCommandPool(device, &poolInfo, nullptr, &pool);
    VkCommandBuffer commands = VK_NULL_HANDLE;
    const VkCommandBufferAllocateInfo allocate{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO, nullptr, pool, VK_COMMAND_BUFFER_LEVEL_PRIMARY, 1};
    vkAllocateCommandBuffers(device, &allocate, &commands);
    VkSemaphore acquired = VK_NULL_HANDLE, rendered = VK_NULL_HANDLE;
    const VkSemaphoreCreateInfo semaphore{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO, nullptr, 0};
    vkCreateSemaphore(device, &semaphore, nullptr, &acquired);
    vkCreateSemaphore(device, &semaphore, nullptr, &rendered);
    constexpr VkFormat kFormat = VK_FORMAT_B8G8R8A8_UNORM;
    VkAttachmentDescription attachment{};
    attachment.format = kFormat;
    attachment.samples = VK_SAMPLE_COUNT_1_BIT;
    attachment.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
    attachment.finalLayout = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
    const VkAttachmentReference color{0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
    VkSubpassDescription subpass{};
    subpass.colorAttachmentCount = 1;
    subpass.pColorAttachments = &color;
    const VkRenderPassCreateInfo passInfo{VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO, nullptr, 0, 1, &attachment, 1, &subpass, 0, nullptr};
    VkRenderPass pass = VK_NULL_HANDLE;
    if (vkCreateRenderPass(device, &passInfo, nullptr, &pass) != VK_SUCCESS) return 35;

    VkSwapchainKHR chain = VK_NULL_HANDLE;
    VkExtent2D extent{};
    std::vector<VkImageView> views;
    std::vector<VkFramebuffer> framebuffers;
    const auto make = [&] {
        vkDeviceWaitIdle(device);
        for (auto f : framebuffers) vkDestroyFramebuffer(device, f, nullptr);
        for (auto v : views) vkDestroyImageView(device, v, nullptr);
        VkSurfaceCapabilitiesKHR caps{};
        vkGetPhysicalDeviceSurfaceCapabilitiesKHR(physical, surface, &caps);
        extent = caps.currentExtent;
        VkSwapchainCreateInfoKHR info{VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR};
        info.surface = surface;
        info.minImageCount = caps.maxImageCount ? (std::min)(caps.minImageCount + 1, caps.maxImageCount) : caps.minImageCount + 1;
        info.imageFormat = kFormat;
        info.imageExtent = extent;
        info.imageArrayLayers = 1;
        info.imageUsage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
        info.preTransform = caps.currentTransform;
        info.compositeAlpha = VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR;
        info.presentMode = mode;
        info.clipped = VK_TRUE;
        info.oldSwapchain = chain;
        const VkResult r = vkCreateSwapchainKHR(device, &info, nullptr, &chain);
        if (info.oldSwapchain) vkDestroySwapchainKHR(device, info.oldSwapchain, nullptr);
        if (r != VK_SUCCESS) return false;
        uint32_t n = 0;
        vkGetSwapchainImagesKHR(device, chain, &n, nullptr);
        std::vector<VkImage> images(n);
        vkGetSwapchainImagesKHR(device, chain, &n, images.data());
        views.assign(n, VK_NULL_HANDLE);
        framebuffers.assign(n, VK_NULL_HANDLE);
        for (uint32_t i = 0; i < n; ++i) {
            const VkImageViewCreateInfo view{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO, nullptr, 0, images[i], VK_IMAGE_VIEW_TYPE_2D, kFormat, {}, {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1}};
            if (vkCreateImageView(device, &view, nullptr, &views[i]) != VK_SUCCESS) return false;
            const VkFramebufferCreateInfo framebuffer{VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO, nullptr, 0, pass, 1, &views[i], extent.width, extent.height, 1};
            if (vkCreateFramebuffer(device, &framebuffer, nullptr, &framebuffers[i]) != VK_SUCCESS) return false;
        }
        return true;
    };
    if (!make()) return 36;
    SetWindowTextW(window, sdrOnly ? L"typed" : L"other format");
    const ULONGLONG start = GetTickCount64();
    MSG message{};
    while (message.message != WM_QUIT && GetTickCount64() - start < 120000) {
        while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE) && message.message != WM_QUIT) DispatchMessageW(&message);
        uint32_t index = 0;
        VkResult r = vkAcquireNextImageKHR(device, chain, UINT64_MAX, acquired, VK_NULL_HANDLE, &index);
        if (r == VK_ERROR_OUT_OF_DATE_KHR) { if (!make()) return 37; continue; }
        if (r < 0) return 38;
        const VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO, nullptr, VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT, nullptr};
        vkBeginCommandBuffer(commands, &begin);
        VkClearValue half{}, dark{};
        for (int i = 0; i < 4; ++i) { half.color.float32[i] = i < 3 ? 128 / 255.0f : 1; dark.color.float32[i] = i < 3 ? 64 / 255.0f : 1; }
        const VkRenderPassBeginInfo passBegin{VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO, nullptr, pass, framebuffers[index], {{0, 0}, extent}, 1, &half};
        vkCmdBeginRenderPass(commands, &passBegin, VK_SUBPASS_CONTENTS_INLINE);
        const VkClearAttachment clear{VK_IMAGE_ASPECT_COLOR_BIT, 0, dark};
        const int32_t middle = static_cast<int32_t>(extent.width / 2);
        const VkClearRect right{{{middle, 0}, {extent.width - extent.width / 2, extent.height}}, 0, 1};
        vkCmdClearAttachments(commands, 1, &clear, 1, &right);
        vkCmdEndRenderPass(commands);
        vkEndCommandBuffer(commands);
        const VkPipelineStageFlags stage = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
        const VkSubmitInfo submit{VK_STRUCTURE_TYPE_SUBMIT_INFO, nullptr, 1, &acquired, &stage, 1, &commands, 1, &rendered};
        if (vkQueueSubmit(queue, 1, &submit, VK_NULL_HANDLE) != VK_SUCCESS) return 39;
        const VkPresentInfoKHR present{VK_STRUCTURE_TYPE_PRESENT_INFO_KHR, nullptr, 1, &rendered, 1, &chain, &index, nullptr};
        r = vkQueuePresentKHR(queue, &present);
        vkDeviceWaitIdle(device);
        if (r == VK_ERROR_OUT_OF_DATE_KHR || r == VK_SUBOPTIMAL_KHR) { if (!make()) return 40; }
        else if (r != VK_SUCCESS) return 41;
        Sleep(8);
    }
    return 0;
}
