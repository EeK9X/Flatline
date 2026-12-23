// A small "game" for layer_test.sh: presents frames through Vulkan, on Linux to a surface without a window, and as a
// Windows program (under Wine) to a window.
// Usage: test_game <frames> <shortest ms> <longest ms> [stall]
// Each frame takes a different time between the two. With `stall`, every 100th takes 40 ms.
// Prints the time between frames as the game sees it: average fps, and 1st and 99th percentile in ms.
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <random>
#include <thread>
#include <vector>

#ifdef _WIN32
#include <windows.h>
#define VK_USE_PLATFORM_WIN32_KHR
#endif
#include <vulkan/vulkan.h>

#define OK(call) do { const VkResult r = (call); if (r != VK_SUCCESS) { std::fprintf(stderr, "%s: %d\n", #call, r); std::exit(3); } } while (0)

int main(int argc, char** argv) {
    if (argc < 4) return 2;
    const int frames = std::atoi(argv[1]);
    std::mt19937 random(20261223);
    std::uniform_real_distribution<double> work(std::atof(argv[2]), std::atof(argv[3]));
    const bool stall = argc > 4 && !std::strcmp(argv[4], "stall");

#ifdef _WIN32
    const char* instanceExtensions[]{"VK_KHR_surface", "VK_KHR_win32_surface"};
#else
    const char* instanceExtensions[]{"VK_KHR_surface", "VK_EXT_headless_surface"};
#endif
    VkApplicationInfo app{VK_STRUCTURE_TYPE_APPLICATION_INFO};
    app.apiVersion = VK_API_VERSION_1_1;
    VkInstanceCreateInfo instanceInfo{VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO};
    instanceInfo.pApplicationInfo = &app;
    instanceInfo.enabledExtensionCount = 2;
    instanceInfo.ppEnabledExtensionNames = instanceExtensions;
    VkInstance instance{};
    OK(vkCreateInstance(&instanceInfo, nullptr, &instance));
    uint32_t count = 1;
    VkPhysicalDevice gpu{};
    if (vkEnumeratePhysicalDevices(instance, &count, &gpu) < 0 || count == 0) { std::fprintf(stderr, "no Vulkan driver\n"); return 3; }

    VkSurfaceKHR surface{};
#ifdef _WIN32
    const HWND window = CreateWindowExA(0, "STATIC", "test game", WS_POPUP | WS_VISIBLE, 0, 0, 64, 64, nullptr, nullptr, nullptr, nullptr);
    VkWin32SurfaceCreateInfoKHR surfaceInfo{VK_STRUCTURE_TYPE_WIN32_SURFACE_CREATE_INFO_KHR};
    surfaceInfo.hinstance = GetModuleHandleA(nullptr);
    surfaceInfo.hwnd = window;
    OK(vkCreateWin32SurfaceKHR(instance, &surfaceInfo, nullptr, &surface));
#else
    const auto createSurface = reinterpret_cast<PFN_vkCreateHeadlessSurfaceEXT>(vkGetInstanceProcAddr(instance, "vkCreateHeadlessSurfaceEXT"));
    VkHeadlessSurfaceCreateInfoEXT surfaceInfo{VK_STRUCTURE_TYPE_HEADLESS_SURFACE_CREATE_INFO_EXT};
    OK(createSurface(instance, &surfaceInfo, nullptr, &surface));
#endif

    const float priority = 1;
    VkDeviceQueueCreateInfo queueInfo{VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO};
    queueInfo.queueCount = 1;
    queueInfo.pQueuePriorities = &priority;
    const char* deviceExtensions[]{"VK_KHR_swapchain"};
    VkDeviceCreateInfo deviceInfo{VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO};
    deviceInfo.queueCreateInfoCount = 1;
    deviceInfo.pQueueCreateInfos = &queueInfo;
    deviceInfo.enabledExtensionCount = 1;
    deviceInfo.ppEnabledExtensionNames = deviceExtensions;
    VkDevice device{};
    OK(vkCreateDevice(gpu, &deviceInfo, nullptr, &device));
    VkQueue queue{};
    vkGetDeviceQueue(device, 0, 0, &queue);
    VkBool32 canPresent = VK_FALSE;
    OK(vkGetPhysicalDeviceSurfaceSupportKHR(gpu, 0, surface, &canPresent));

    VkSurfaceCapabilitiesKHR can{};
    OK(vkGetPhysicalDeviceSurfaceCapabilitiesKHR(gpu, surface, &can));
    std::vector<VkSurfaceFormatKHR> formats(16);
    count = 16;
    if (vkGetPhysicalDeviceSurfaceFormatsKHR(gpu, surface, &count, formats.data()) < 0) return 3;
    std::vector<VkPresentModeKHR> modes(16);
    count = 16;
    if (vkGetPhysicalDeviceSurfacePresentModesKHR(gpu, surface, &count, modes.data()) < 0) return 3;
    modes.resize(count);
    VkSwapchainCreateInfoKHR chainInfo{VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR};
    chainInfo.surface = surface;
    chainInfo.minImageCount = std::max(3u, can.minImageCount);
    chainInfo.imageFormat = formats[0].format;
    chainInfo.imageColorSpace = formats[0].colorSpace;
    chainInfo.imageExtent = {64, 64};
    chainInfo.imageArrayLayers = 1;
    chainInfo.imageUsage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
    chainInfo.preTransform = can.currentTransform;
    chainInfo.compositeAlpha = VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR;
    chainInfo.presentMode = std::find(modes.begin(), modes.end(), VK_PRESENT_MODE_IMMEDIATE_KHR) != modes.end() ? VK_PRESENT_MODE_IMMEDIATE_KHR : VK_PRESENT_MODE_FIFO_KHR;
    VkSwapchainKHR chain{};
    OK(vkCreateSwapchainKHR(device, &chainInfo, nullptr, &chain));
    std::vector<VkImage> images(16);
    count = 16;
    OK(vkGetSwapchainImagesKHR(device, chain, &count, images.data()));

    VkCommandPoolCreateInfo poolInfo{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
    poolInfo.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
    VkCommandPool pool{};
    OK(vkCreateCommandPool(device, &poolInfo, nullptr, &pool));
    VkCommandBufferAllocateInfo bufferInfo{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
    bufferInfo.commandPool = pool;
    bufferInfo.commandBufferCount = 1;
    VkCommandBuffer buffer{};
    OK(vkAllocateCommandBuffers(device, &bufferInfo, &buffer));
    VkFenceCreateInfo fenceInfo{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
    VkFence fence{};
    OK(vkCreateFence(device, &fenceInfo, nullptr, &fence));

    std::vector<double> gaps;
    auto last = std::chrono::steady_clock::now();
    for (int i = 0; i < frames; ++i) {
        uint32_t image = 0;
        OK(vkAcquireNextImageKHR(device, chain, UINT64_MAX, VK_NULL_HANDLE, fence, &image));
        OK(vkWaitForFences(device, 1, &fence, VK_TRUE, UINT64_MAX));
        OK(vkResetFences(device, 1, &fence));
        std::this_thread::sleep_for(std::chrono::duration<double, std::milli>(stall && i % 100 == 99 ? 40 : work(random)));

        VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
        begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
        OK(vkBeginCommandBuffer(buffer, &begin));
        VkImageMemoryBarrier barrier{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
        barrier.newLayout = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
        barrier.srcQueueFamilyIndex = barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        barrier.image = images[image];
        barrier.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        vkCmdPipelineBarrier(buffer, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, 0, 0, nullptr, 0, nullptr, 1, &barrier);
        OK(vkEndCommandBuffer(buffer));
        VkSubmitInfo submit{VK_STRUCTURE_TYPE_SUBMIT_INFO};
        submit.commandBufferCount = 1;
        submit.pCommandBuffers = &buffer;
        OK(vkQueueSubmit(queue, 1, &submit, fence));
        OK(vkWaitForFences(device, 1, &fence, VK_TRUE, UINT64_MAX));
        OK(vkResetFences(device, 1, &fence));

        VkPresentInfoKHR present{VK_STRUCTURE_TYPE_PRESENT_INFO_KHR};
        present.swapchainCount = 1;
        present.pSwapchains = &chain;
        present.pImageIndices = &image;
        OK(vkQueuePresentKHR(queue, &present));
        const auto now = std::chrono::steady_clock::now();
        if (i >= 60) gaps.push_back(std::chrono::duration<double, std::milli>(now - last).count());
        last = now;
    }
    double sum = 0;
    for (const double gap : gaps) sum += gap;
    std::sort(gaps.begin(), gaps.end());
    std::printf("%.2f %.3f %.3f\n", 1000.0 * static_cast<double>(gaps.size()) / sum, gaps[gaps.size() / 100], gaps[gaps.size() * 99 / 100]);

    vkDeviceWaitIdle(device);
    vkDestroyFence(device, fence, nullptr);
    vkDestroyCommandPool(device, pool, nullptr);
    vkDestroySwapchainKHR(device, chain, nullptr);
    vkDestroyDevice(device, nullptr);
    vkDestroySurfaceKHR(instance, surface, nullptr);
    vkDestroyInstance(instance, nullptr);
}
