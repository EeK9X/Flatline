// The motion test pattern's Vulkan, Direct3D 9 and OpenGL drawing (see motion_test_render.h).

#include "motion_test_render.h"

#include <algorithm>
#include <cstring>
#include <type_traits>

#include "../core/pacer_protocol.h"

#include <d3d9.h>

#define VK_NO_PROTOTYPES
#include <vulkan/vulkan_core.h>
#include <vulkan/vulkan_win32.h>

namespace flatline::motiontest {

namespace core = spikebuster::core;

// ---------------------------------------------------------------------------
// Text, for renderers without GDI: a DIB the size of the text area.
// ---------------------------------------------------------------------------

Renderer::~Renderer() {
    if (textDc_) {
        SelectObject(textDc_, textOld_);
        DeleteDC(textDc_);
    }
    if (textBitmap_) DeleteObject(textBitmap_);
}

HDC Renderer::BeginText(const RECT& area) {
    const int w = area.right - area.left, h = area.bottom - area.top;
    if (w <= 0 || h <= 0) return nullptr;
    if (!textDc_ || w != textW_ || h != textH_) {
        if (textDc_) { SelectObject(textDc_, textOld_); DeleteDC(textDc_); textDc_ = nullptr; }
        if (textBitmap_) { DeleteObject(textBitmap_); textBitmap_ = nullptr; }
        BITMAPINFO info{};
        info.bmiHeader.biSize = sizeof(info.bmiHeader);
        info.bmiHeader.biWidth = w;
        info.bmiHeader.biHeight = -h;   // Top-down.
        info.bmiHeader.biPlanes = 1;
        info.bmiHeader.biBitCount = 32;
        info.bmiHeader.biCompression = BI_RGB;
        textBitmap_ = CreateDIBSection(nullptr, &info, DIB_RGB_COLORS, &textBits_, nullptr, 0);
        if (!textBitmap_) return nullptr;
        textDc_ = CreateCompatibleDC(nullptr);
        textOld_ = SelectObject(textDc_, textBitmap_);
        textW_ = w;
        textH_ = h;
    }
    textArea_ = area;
    // The pattern's background, so the strip blends in.
    RECT all{0, 0, w, h};
    HBRUSH brush = CreateSolidBrush(RGB(static_cast<int>(kBackground.r * 255 + 0.5f), static_cast<int>(kBackground.g * 255 + 0.5f), static_cast<int>(kBackground.b * 255 + 0.5f)));
    FillRect(textDc_, &all, brush);
    DeleteObject(brush);
    // DrawText takes window coordinates: move the origin to the area's corner.
    SetViewportOrgEx(textDc_, -area.left, -area.top, nullptr);
    return textDc_;
}

void Renderer::EndText() {
    if (!textDc_) return;
    GdiFlush();
    SetViewportOrgEx(textDc_, 0, 0, nullptr);
    PutText(static_cast<const uint8_t*>(textBits_), textArea_.left, textArea_.top, textW_, textH_);
}

namespace {

// ---------------------------------------------------------------------------
// Vulkan
// ---------------------------------------------------------------------------

#define FLATLINE_TEST_VK_INSTANCE(X) \
    X(vkDestroyInstance) X(vkEnumeratePhysicalDevices) X(vkGetPhysicalDeviceQueueFamilyProperties) X(vkGetPhysicalDeviceMemoryProperties) \
    X(vkCreateDevice) X(vkGetDeviceProcAddr) X(vkCreateWin32SurfaceKHR) X(vkDestroySurfaceKHR) X(vkGetPhysicalDeviceSurfaceSupportKHR) \
    X(vkGetPhysicalDeviceSurfaceCapabilitiesKHR) X(vkGetPhysicalDeviceSurfaceFormatsKHR) X(vkGetPhysicalDeviceSurfacePresentModesKHR)
#define FLATLINE_TEST_VK_DEVICE(X) \
    X(vkDestroyDevice) X(vkGetDeviceQueue) X(vkDeviceWaitIdle) X(vkCreateSwapchainKHR) X(vkDestroySwapchainKHR) X(vkGetSwapchainImagesKHR) \
    X(vkAcquireNextImageKHR) X(vkQueuePresentKHR) X(vkQueueSubmit) X(vkCreateCommandPool) X(vkDestroyCommandPool) X(vkAllocateCommandBuffers) \
    X(vkResetCommandBuffer) X(vkBeginCommandBuffer) X(vkEndCommandBuffer) X(vkCreateFence) X(vkDestroyFence) X(vkWaitForFences) X(vkResetFences) \
    X(vkCreateSemaphore) X(vkDestroySemaphore) X(vkCreateImageView) X(vkDestroyImageView) X(vkCreateRenderPass) X(vkDestroyRenderPass) \
    X(vkCreateFramebuffer) X(vkDestroyFramebuffer) X(vkCmdBeginRenderPass) X(vkCmdEndRenderPass) X(vkCmdClearAttachments) \
    X(vkCmdPipelineBarrier) X(vkCmdCopyBufferToImage) X(vkCreateBuffer) X(vkDestroyBuffer) X(vkGetBufferMemoryRequirements) \
    X(vkAllocateMemory) X(vkFreeMemory) X(vkBindBufferMemory) X(vkMapMemory) X(vkUnmapMemory)

class RendererVk final : public Renderer {
public:
    std::wstring Details() override {
        // Whether FlatlinePacer.dll's hook is on the present function this renderer calls
        // (MinHook starts a hooked function with a jump).
        const auto* code = reinterpret_cast<const uint8_t*>(reinterpret_cast<void*>(vkQueuePresentKHR));
        const bool hooked = code && (code[0] == 0xE9 || (code[0] == 0xFF && code[1] == 0x25));
        HMODULE loader = GetModuleHandleW(L"vulkan-1.dll");
        const auto* exported = loader ? reinterpret_cast<const uint8_t*>(reinterpret_cast<void*>(GetProcAddress(loader, "vkQueuePresentKHR"))) : nullptr;
        HMODULE owner = nullptr;
        GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, reinterpret_cast<LPCWSTR>(code), &owner);
        wchar_t module[MAX_PATH]{};
        if (owner) GetModuleFileNameW(owner, module, MAX_PATH);
        const wchar_t* file = wcsrchr(module, L'\\');
        return L"vkPresentHooked=" + std::to_wstring(hooked ? 1 : 0) + L"\nvkPresentFirstByte=" + std::to_wstring(code ? code[0] : 0) +
               L"\nvkPresentModule=" + std::wstring(file ? file + 1 : module) + L"\nvkExportHooked=" +
               std::to_wstring(exported && (exported[0] == 0xE9 || (exported[0] == 0xFF && exported[1] == 0x25)) ? 1 : 0) +
               L"\nvkPresents=" + std::to_wstring(presents_) + L"\nvkAcquireFailures=" + std::to_wstring(acquireFailures_) +
               L"\nvkLastAcquire=" + std::to_wstring(lastAcquire_) + L"\nvkLastPresentError=" + std::to_wstring(lastPresentError_);
    }
    bool Init(HWND window, int width, int height, VkGame game) {
        game_ = game;
        width_ = width;
        height_ = height;
        motionApi = core::kMotionApiVulkan;
        name = L"Vulkan";
        HMODULE loader = LoadSystemDll(L"vulkan-1.dll");
        auto getInstanceProc = loader ? reinterpret_cast<PFN_vkGetInstanceProcAddr>(GetProcAddress(loader, "vkGetInstanceProcAddr")) : nullptr;
        if (!getInstanceProc) return Fail(L"Vulkan isn't installed (vulkan-1.dll is missing).");
        auto createInstance = reinterpret_cast<PFN_vkCreateInstance>(getInstanceProc(nullptr, "vkCreateInstance"));
        if (!createInstance) return Fail(L"Vulkan isn't installed.");
        VkApplicationInfo app{VK_STRUCTURE_TYPE_APPLICATION_INFO};
        app.pApplicationName = "Flatline motion test";
        app.apiVersion = game_ == VkGame::TearingNamed ? VK_API_VERSION_1_1 : VK_API_VERSION_1_0;
        const bool named = game_ == VkGame::TearingNamed;
        const char* extensions[]{VK_KHR_SURFACE_EXTENSION_NAME, VK_KHR_WIN32_SURFACE_EXTENSION_NAME, VK_KHR_GET_SURFACE_CAPABILITIES_2_EXTENSION_NAME, VK_EXT_SURFACE_MAINTENANCE_1_EXTENSION_NAME};
        VkInstanceCreateInfo instanceInfo{VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO};
        instanceInfo.pApplicationInfo = &app;
        instanceInfo.enabledExtensionCount = named ? 4 : 2;
        instanceInfo.ppEnabledExtensionNames = extensions;
        if (createInstance(&instanceInfo, nullptr, &instance_) != VK_SUCCESS) return Fail(L"Couldn't start Vulkan.");
#define FLATLINE_LOAD(fn) fn = reinterpret_cast<PFN_##fn>(getInstanceProc(instance_, #fn)); if (!fn) return Fail(L"Vulkan is incomplete (" #fn ").");
        FLATLINE_TEST_VK_INSTANCE(FLATLINE_LOAD)
#undef FLATLINE_LOAD
        VkWin32SurfaceCreateInfoKHR surfaceInfo{VK_STRUCTURE_TYPE_WIN32_SURFACE_CREATE_INFO_KHR};
        surfaceInfo.hinstance = GetModuleHandleW(nullptr);
        surfaceInfo.hwnd = window;
        if (vkCreateWin32SurfaceKHR(instance_, &surfaceInfo, nullptr, &surface_) != VK_SUCCESS) return Fail(L"Couldn't make a Vulkan surface.");
        // The first GPU with a queue that draws and presents to the window.
        uint32_t count = 0;
        vkEnumeratePhysicalDevices(instance_, &count, nullptr);
        std::vector<VkPhysicalDevice> devices(count);
        if (count) vkEnumeratePhysicalDevices(instance_, &count, devices.data());
        for (VkPhysicalDevice device : devices) {
            uint32_t families = 0;
            vkGetPhysicalDeviceQueueFamilyProperties(device, &families, nullptr);
            std::vector<VkQueueFamilyProperties> props(families);
            if (families) vkGetPhysicalDeviceQueueFamilyProperties(device, &families, props.data());
            for (uint32_t i = 0; i < families; ++i) {
                VkBool32 present = VK_FALSE;
                vkGetPhysicalDeviceSurfaceSupportKHR(device, i, surface_, &present);
                if ((props[i].queueFlags & VK_QUEUE_GRAPHICS_BIT) && present) { physical_ = device; family_ = i; break; }
            }
            if (physical_) break;
        }
        if (!physical_) return Fail(L"No Vulkan GPU can show this window.");
        const float priority = 1.0f;
        VkDeviceQueueCreateInfo queueInfo{VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO};
        queueInfo.queueFamilyIndex = family_;
        queueInfo.queueCount = 1;
        queueInfo.pQueuePriorities = &priority;
        const char* deviceExtensions[]{VK_KHR_SWAPCHAIN_EXTENSION_NAME, VK_EXT_SWAPCHAIN_MAINTENANCE_1_EXTENSION_NAME};
        VkPhysicalDeviceSwapchainMaintenance1FeaturesEXT maintenance{};
        maintenance.sType = VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SWAPCHAIN_MAINTENANCE_1_FEATURES_EXT;
        maintenance.swapchainMaintenance1 = VK_TRUE;
        VkDeviceCreateInfo deviceInfo{VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO};
        deviceInfo.queueCreateInfoCount = 1;
        deviceInfo.pQueueCreateInfos = &queueInfo;
        if (named) deviceInfo.pNext = &maintenance;
        deviceInfo.enabledExtensionCount = named ? 2 : 1;
        deviceInfo.ppEnabledExtensionNames = deviceExtensions;
        if (vkCreateDevice(physical_, &deviceInfo, nullptr, &device_) != VK_SUCCESS) return Fail(L"Couldn't start the Vulkan device.");
#define FLATLINE_LOAD(fn) fn = reinterpret_cast<PFN_##fn>(vkGetDeviceProcAddr(device_, #fn)); if (!fn) return Fail(L"Vulkan is incomplete (" #fn ").");
        FLATLINE_TEST_VK_DEVICE(FLATLINE_LOAD)
#undef FLATLINE_LOAD
        vkGetDeviceQueue(device_, family_, 0, &queue_);
        vkGetPhysicalDeviceMemoryProperties(physical_, &memory_);

        // Swap chain: 8-bit BGRA (or what the surface offers), V-SYNC, three images.
        uint32_t formats = 0;
        vkGetPhysicalDeviceSurfaceFormatsKHR(physical_, surface_, &formats, nullptr);
        std::vector<VkSurfaceFormatKHR> list(formats);
        if (formats) vkGetPhysicalDeviceSurfaceFormatsKHR(physical_, surface_, &formats, list.data());
        if (list.empty()) return Fail(L"The Vulkan surface has no formats.");
        VkSurfaceFormatKHR chosen = list[0];
        for (const auto& f : list)
            if ((f.format == VK_FORMAT_B8G8R8A8_UNORM || f.format == VK_FORMAT_R8G8B8A8_UNORM) && f.colorSpace == VK_COLOR_SPACE_SRGB_NONLINEAR_KHR) { chosen = f; break; }
        format_ = chosen.format;
        colorSpace_ = chosen.colorSpace;
        if (game_ != VkGame::VSync) {
            uint32_t modes = 0;
            vkGetPhysicalDeviceSurfacePresentModesKHR(physical_, surface_, &modes, nullptr);
            std::vector<VkPresentModeKHR> offered(modes);
            if (modes) vkGetPhysicalDeviceSurfacePresentModesKHR(physical_, surface_, &modes, offered.data());
            if (std::find(offered.begin(), offered.end(), VK_PRESENT_MODE_IMMEDIATE_KHR) == offered.end()) return Fail(L"This Vulkan driver always waits for the refresh.");
        }

        VkAttachmentDescription attachment{};
        attachment.format = format_;
        attachment.samples = VK_SAMPLE_COUNT_1_BIT;
        attachment.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
        attachment.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
        attachment.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
        attachment.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
        attachment.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        attachment.finalLayout = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
        VkAttachmentReference reference{0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
        VkSubpassDescription subpass{};
        subpass.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
        subpass.colorAttachmentCount = 1;
        subpass.pColorAttachments = &reference;
        VkSubpassDependency dependency{};
        dependency.srcSubpass = VK_SUBPASS_EXTERNAL;
        dependency.dstSubpass = 0;
        dependency.srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
        dependency.dstStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
        dependency.dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
        VkRenderPassCreateInfo pass{VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO};
        pass.attachmentCount = 1;
        pass.pAttachments = &attachment;
        pass.subpassCount = 1;
        pass.pSubpasses = &subpass;
        pass.dependencyCount = 1;
        pass.pDependencies = &dependency;
        if (vkCreateRenderPass(device_, &pass, nullptr, &renderPass_) != VK_SUCCESS) return Fail(L"Couldn't set up Vulkan drawing.");
        if (!MakeChain()) return false;
        VkSemaphoreCreateInfo semaphore{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
        VkCommandPoolCreateInfo poolInfo{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
        poolInfo.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
        poolInfo.queueFamilyIndex = family_;
        if (vkCreateCommandPool(device_, &poolInfo, nullptr, &pool_) != VK_SUCCESS) return Fail(L"Couldn't set up Vulkan drawing.");
        VkCommandBufferAllocateInfo allocate{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
        allocate.commandPool = pool_;
        allocate.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
        allocate.commandBufferCount = kFrames;
        VkCommandBuffer buffers[kFrames]{};
        if (vkAllocateCommandBuffers(device_, &allocate, buffers) != VK_SUCCESS) return Fail(L"Couldn't set up Vulkan drawing.");
        VkFenceCreateInfo fence{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
        fence.flags = VK_FENCE_CREATE_SIGNALED_BIT;
        for (int i = 0; i < kFrames; ++i) {
            frames_[i].cmd = buffers[i];
            if (vkCreateFence(device_, &fence, nullptr, &frames_[i].fence) != VK_SUCCESS ||
                vkCreateSemaphore(device_, &semaphore, nullptr, &frames_[i].acquired) != VK_SUCCESS) return Fail(L"Couldn't set up Vulkan drawing.");
        }
        return true;
    }

    // The swap chain and what draws on its images; `old`: in place of this one.
    bool MakeChain(VkSwapchainKHR old = VK_NULL_HANDLE) {
        VkSurfaceCapabilitiesKHR caps{};
        vkGetPhysicalDeviceSurfaceCapabilitiesKHR(physical_, surface_, &caps);
        extent_ = caps.currentExtent.width != UINT32_MAX ? caps.currentExtent : VkExtent2D{static_cast<uint32_t>(width_), static_cast<uint32_t>(height_)};
        uint32_t images = std::max<uint32_t>(caps.minImageCount, 3);
        if (caps.maxImageCount) images = std::min(images, caps.maxImageCount);
        VkSwapchainCreateInfoKHR swapInfo{VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR};
        swapInfo.surface = surface_;
        swapInfo.minImageCount = images;
        swapInfo.imageFormat = format_;
        swapInfo.imageColorSpace = colorSpace_;
        swapInfo.imageExtent = extent_;
        swapInfo.imageArrayLayers = 1;
        // As most games ask: render target only. FlatlinePacer.dll adds what it needs.
        swapInfo.imageUsage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | (caps.supportedUsageFlags & VK_IMAGE_USAGE_TRANSFER_DST_BIT);
        swapInfo.imageSharingMode = VK_SHARING_MODE_EXCLUSIVE;
        swapInfo.preTransform = (caps.supportedTransforms & VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR) ? VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR : caps.currentTransform;
        swapInfo.compositeAlpha = VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR;
        swapInfo.presentMode = game_ != VkGame::VSync ? VK_PRESENT_MODE_IMMEDIATE_KHR : VK_PRESENT_MODE_FIFO_KHR;
        swapInfo.clipped = VK_TRUE;
        swapInfo.oldSwapchain = old;
        const VkPresentModeKHR both[]{VK_PRESENT_MODE_IMMEDIATE_KHR, VK_PRESENT_MODE_FIFO_KHR};
        VkSwapchainPresentModesCreateInfoEXT list{};
        list.sType = VK_STRUCTURE_TYPE_SWAPCHAIN_PRESENT_MODES_CREATE_INFO_EXT;
        list.presentModeCount = 2;
        list.pPresentModes = both;
        if (game_ == VkGame::TearingNamed) swapInfo.pNext = &list;
        canText_ = (caps.supportedUsageFlags & VK_IMAGE_USAGE_TRANSFER_DST_BIT) != 0;
        if (vkCreateSwapchainKHR(device_, &swapInfo, nullptr, &swapchain_) != VK_SUCCESS) return Fail(L"Couldn't make the Vulkan swap chain.");
        uint32_t imageCount = 0;
        vkGetSwapchainImagesKHR(device_, swapchain_, &imageCount, nullptr);
        images_.resize(imageCount);
        vkGetSwapchainImagesKHR(device_, swapchain_, &imageCount, images_.data());
        views_.resize(images_.size());
        framebuffers_.resize(images_.size());
        rendered_.resize(images_.size());
        VkSemaphoreCreateInfo semaphore{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
        for (size_t i = 0; i < images_.size(); ++i) {
            VkImageViewCreateInfo view{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
            view.image = images_[i];
            view.viewType = VK_IMAGE_VIEW_TYPE_2D;
            view.format = format_;
            view.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
            if (vkCreateImageView(device_, &view, nullptr, &views_[i]) != VK_SUCCESS) return Fail(L"Couldn't set up Vulkan drawing.");
            VkFramebufferCreateInfo framebuffer{VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO};
            framebuffer.renderPass = renderPass_;
            framebuffer.attachmentCount = 1;
            framebuffer.pAttachments = &views_[i];
            framebuffer.width = extent_.width;
            framebuffer.height = extent_.height;
            framebuffer.layers = 1;
            if (vkCreateFramebuffer(device_, &framebuffer, nullptr, &framebuffers_[i]) != VK_SUCCESS) return Fail(L"Couldn't set up Vulkan drawing.");
            if (vkCreateSemaphore(device_, &semaphore, nullptr, &rendered_[i]) != VK_SUCCESS) return Fail(L"Couldn't set up Vulkan drawing.");
        }
        return true;
    }

    void FreeChain() {
        for (auto s : rendered_) if (s) vkDestroySemaphore(device_, s, nullptr);
        for (auto f : framebuffers_) if (f) vkDestroyFramebuffer(device_, f, nullptr);
        for (auto v : views_) if (v) vkDestroyImageView(device_, v, nullptr);
        rendered_.clear();
        framebuffers_.clear();
        views_.clear();
    }

    ~RendererVk() override {
        if (device_ && vkDeviceWaitIdle) vkDeviceWaitIdle(device_);
        if (device_) {
            if (textBuffer_) vkDestroyBuffer(device_, textBuffer_, nullptr);
            if (textMemory_) vkFreeMemory(device_, textMemory_, nullptr);
            for (auto& f : frames_) {
                if (f.fence) vkDestroyFence(device_, f.fence, nullptr);
                if (f.acquired) vkDestroySemaphore(device_, f.acquired, nullptr);
            }
            if (pool_) vkDestroyCommandPool(device_, pool_, nullptr);
            FreeChain();
            if (renderPass_) vkDestroyRenderPass(device_, renderPass_, nullptr);
            if (swapchain_) vkDestroySwapchainKHR(device_, swapchain_, nullptr);
            vkDestroyDevice(device_, nullptr);
        }
        if (surface_ && vkDestroySurfaceKHR) vkDestroySurfaceKHR(instance_, surface_, nullptr);
        if (instance_ && vkDestroyInstance) vkDestroyInstance(instance_, nullptr);
    }

    bool Draw(const std::vector<Layer>& layers) override {
        if (&layers != &last_) { last_ = layers; text_ = {}; }
        Frame& f = frames_[frame_ % kFrames];
        vkWaitForFences(device_, 1, &f.fence, VK_TRUE, 2'000'000'000ull);
        const VkResult acquired = vkAcquireNextImageKHR(device_, swapchain_, 2'000'000'000ull, f.acquired, VK_NULL_HANDLE, &image_);
        if (acquired < 0) { ++acquireFailures_; lastAcquire_ = acquired; return false; }
        vkResetFences(device_, 1, &f.fence);
        vkResetCommandBuffer(f.cmd, 0);
        VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
        begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
        vkBeginCommandBuffer(f.cmd, &begin);
        VkClearValue background{};
        background.color.float32[0] = kBackground.r;
        background.color.float32[1] = kBackground.g;
        background.color.float32[2] = kBackground.b;
        background.color.float32[3] = 1.0f;
        VkRenderPassBeginInfo pass{VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};
        pass.renderPass = renderPass_;
        pass.framebuffer = framebuffers_[image_];
        pass.renderArea = {{0, 0}, extent_};
        pass.clearValueCount = 1;
        pass.pClearValues = &background;
        vkCmdBeginRenderPass(f.cmd, &pass, VK_SUBPASS_CONTENTS_INLINE);
        std::vector<VkClearRect> rects;
        for (const auto& layer : layers) {
            rects.clear();
            for (const RECT& r : layer.rects) {
                const LONG left = std::clamp<LONG>(r.left, 0, static_cast<LONG>(extent_.width)), right = std::clamp<LONG>(r.right, 0, static_cast<LONG>(extent_.width));
                const LONG top = std::clamp<LONG>(r.top, 0, static_cast<LONG>(extent_.height)), bottom = std::clamp<LONG>(r.bottom, 0, static_cast<LONG>(extent_.height));
                if (right > left && bottom > top)
                    rects.push_back({{{left, top}, {static_cast<uint32_t>(right - left), static_cast<uint32_t>(bottom - top)}}, 0, 1});
            }
            if (rects.empty()) continue;
            VkClearAttachment clear{};
            clear.aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
            clear.colorAttachment = 0;
            clear.clearValue.color.float32[0] = layer.color.r;
            clear.clearValue.color.float32[1] = layer.color.g;
            clear.clearValue.color.float32[2] = layer.color.b;
            clear.clearValue.color.float32[3] = 1.0f;
            vkCmdClearAttachments(f.cmd, 1, &clear, static_cast<uint32_t>(rects.size()), rects.data());
        }
        vkCmdEndRenderPass(f.cmd);
        recording_ = true;
        return true;
    }

    long Present(int interval) override {
        if (!recording_) return VK_NOT_READY;
        recording_ = false;
        Frame& f = frames_[frame_ % kFrames];
        ++frame_;
        vkEndCommandBuffer(f.cmd);
        const VkPipelineStageFlags stage = VK_PIPELINE_STAGE_ALL_COMMANDS_BIT;
        VkSubmitInfo submit{VK_STRUCTURE_TYPE_SUBMIT_INFO};
        submit.waitSemaphoreCount = 1;
        submit.pWaitSemaphores = &f.acquired;
        submit.pWaitDstStageMask = &stage;
        submit.commandBufferCount = 1;
        submit.pCommandBuffers = &f.cmd;
        submit.signalSemaphoreCount = 1;
        submit.pSignalSemaphores = &rendered_[image_];
        VkResult r = vkQueueSubmit(queue_, 1, &submit, f.fence);
        if (r != VK_SUCCESS) return r;
        VkPresentInfoKHR present{VK_STRUCTURE_TYPE_PRESENT_INFO_KHR};
        present.waitSemaphoreCount = 1;
        present.pWaitSemaphores = &rendered_[image_];
        present.swapchainCount = 1;
        present.pSwapchains = &swapchain_;
        present.pImageIndices = &image_;
        const VkPresentModeKHR atOnce = VK_PRESENT_MODE_IMMEDIATE_KHR;
        VkSwapchainPresentModeInfoEXT named{};
        named.sType = VK_STRUCTURE_TYPE_SWAPCHAIN_PRESENT_MODE_INFO_EXT;
        named.swapchainCount = 1;
        named.pPresentModes = &atOnce;
        if (game_ == VkGame::TearingNamed) present.pNext = &named;
        r = vkQueuePresentKHR(queue_, &present);
        ++presents_;
        if (r < 0) lastPresentError_ = r;
        // Off: show each frame for two refreshes, as the other renderers do.
        if (interval > 1 && r >= 0) RepeatFrame();
        if (r == VK_SUBOPTIMAL_KHR && game_ == VkGame::Tearing) {   // As games do.
            vkDeviceWaitIdle(device_);
            FreeChain();
            const VkSwapchainKHR old = swapchain_;
            if (!MakeChain(old)) return VK_ERROR_INITIALIZATION_FAILED;
            vkDestroySwapchainKHR(device_, old, nullptr);
            ++remade;
        }
        return r == VK_SUBOPTIMAL_KHR ? 0 : r;
    }

protected:
    void PutText(const uint8_t* bgra, int x, int y, int w, int h) override {
        if (!recording_ || !canText_) return;
        text_ = {bgra, x, y, w, h};
        x = std::clamp(x, 0, static_cast<int>(extent_.width));
        y = std::clamp(y, 0, static_cast<int>(extent_.height));
        w = std::min(w, static_cast<int>(extent_.width) - x);
        h = std::min(h, static_cast<int>(extent_.height) - y);
        if (w <= 0 || h <= 0 || !EnsureTextBuffer(static_cast<VkDeviceSize>(w) * h * 4)) return;
        void* data = nullptr;
        if (vkMapMemory(device_, textMemory_, 0, VK_WHOLE_SIZE, 0, &data) != VK_SUCCESS) return;
        // RGBA swap chains take the bytes the other way round.
        auto* out = static_cast<uint8_t*>(data);
        const size_t bytes = static_cast<size_t>(w) * h * 4;
        std::memcpy(out, bgra, bytes);
        if (format_ == VK_FORMAT_R8G8B8A8_UNORM || format_ == VK_FORMAT_R8G8B8A8_SRGB)
            for (size_t i = 0; i < bytes; i += 4) std::swap(out[i], out[i + 2]);
        for (size_t i = 3; i < bytes; i += 4) out[i] = 255;
        vkUnmapMemory(device_, textMemory_);
        Frame& f = frames_[frame_ % kFrames];
        VkImageMemoryBarrier toCopy{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
        toCopy.srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
        toCopy.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        toCopy.oldLayout = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
        toCopy.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
        toCopy.srcQueueFamilyIndex = toCopy.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        toCopy.image = images_[image_];
        toCopy.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        vkCmdPipelineBarrier(f.cmd, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr, 1, &toCopy);
        VkBufferImageCopy region{};
        region.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
        region.imageOffset = {x, y, 0};
        region.imageExtent = {static_cast<uint32_t>(w), static_cast<uint32_t>(h), 1};
        vkCmdCopyBufferToImage(f.cmd, textBuffer_, images_[image_], VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);
        VkImageMemoryBarrier toPresent = toCopy;
        toPresent.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        toPresent.dstAccessMask = 0;
        toPresent.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
        toPresent.newLayout = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
        vkCmdPipelineBarrier(f.cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, 0, 0, nullptr, 0, nullptr, 1, &toPresent);
    }

private:
    static constexpr int kFrames = 3;
    struct Frame { VkCommandBuffer cmd = VK_NULL_HANDLE; VkFence fence = VK_NULL_HANDLE; VkSemaphore acquired = VK_NULL_HANDLE; };

    bool Fail(const wchar_t* text) { error = text; return false; }

    // Vulkan has no "every second refresh": present the same picture once more.
    void RepeatFrame() {
        if (!Draw(last_)) return;
        if (text_.bgra) PutText(text_.bgra, text_.x, text_.y, text_.w, text_.h);
        Present(1);
    }

    bool EnsureTextBuffer(VkDeviceSize size) {
        if (textBuffer_ && textSize_ >= size) return true;
        vkDeviceWaitIdle(device_);
        if (textBuffer_) { vkDestroyBuffer(device_, textBuffer_, nullptr); textBuffer_ = VK_NULL_HANDLE; }
        if (textMemory_) { vkFreeMemory(device_, textMemory_, nullptr); textMemory_ = VK_NULL_HANDLE; }
        VkBufferCreateInfo buffer{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
        buffer.size = size;
        buffer.usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT;
        buffer.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
        if (vkCreateBuffer(device_, &buffer, nullptr, &textBuffer_) != VK_SUCCESS) { textBuffer_ = VK_NULL_HANDLE; return false; }
        VkMemoryRequirements needs{};
        vkGetBufferMemoryRequirements(device_, textBuffer_, &needs);
        uint32_t type = UINT32_MAX;
        const VkMemoryPropertyFlags wanted = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
        for (uint32_t i = 0; i < memory_.memoryTypeCount; ++i)
            if ((needs.memoryTypeBits & (1u << i)) && (memory_.memoryTypes[i].propertyFlags & wanted) == wanted) { type = i; break; }
        VkMemoryAllocateInfo allocate{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
        allocate.allocationSize = needs.size;
        allocate.memoryTypeIndex = type;
        if (type == UINT32_MAX || vkAllocateMemory(device_, &allocate, nullptr, &textMemory_) != VK_SUCCESS ||
            vkBindBufferMemory(device_, textBuffer_, textMemory_, 0) != VK_SUCCESS) {
            vkDestroyBuffer(device_, textBuffer_, nullptr);
            textBuffer_ = VK_NULL_HANDLE;
            if (textMemory_) vkFreeMemory(device_, textMemory_, nullptr);
            textMemory_ = VK_NULL_HANDLE;
            return false;
        }
        textSize_ = size;
        return true;
    }

#define FLATLINE_MEMBER(fn) PFN_##fn fn = nullptr;
    FLATLINE_TEST_VK_INSTANCE(FLATLINE_MEMBER)
    FLATLINE_TEST_VK_DEVICE(FLATLINE_MEMBER)
#undef FLATLINE_MEMBER
    VkInstance instance_ = VK_NULL_HANDLE;
    VkSurfaceKHR surface_ = VK_NULL_HANDLE;
    VkPhysicalDevice physical_ = VK_NULL_HANDLE;
    uint32_t family_ = 0;
    VkDevice device_ = VK_NULL_HANDLE;
    VkQueue queue_ = VK_NULL_HANDLE;
    VkPhysicalDeviceMemoryProperties memory_{};
    VkFormat format_ = VK_FORMAT_UNDEFINED;
    VkColorSpaceKHR colorSpace_ = VK_COLOR_SPACE_SRGB_NONLINEAR_KHR;
    VkGame game_ = VkGame::VSync;
    int width_ = 0, height_ = 0;
    VkExtent2D extent_{};
    VkSwapchainKHR swapchain_ = VK_NULL_HANDLE;
    std::vector<VkImage> images_;
    std::vector<VkImageView> views_;
    std::vector<VkFramebuffer> framebuffers_;
    std::vector<VkSemaphore> rendered_;
    VkRenderPass renderPass_ = VK_NULL_HANDLE;
    VkCommandPool pool_ = VK_NULL_HANDLE;
    Frame frames_[kFrames];
    unsigned frame_ = 0;
    uint32_t image_ = 0;
    bool recording_ = false;
    int presents_ = 0, acquireFailures_ = 0;
    int lastAcquire_ = 0, lastPresentError_ = 0;
    bool canText_ = false;
    std::vector<Layer> last_;
    struct Text { const uint8_t* bgra = nullptr; int x = 0, y = 0, w = 0, h = 0; } text_;
    VkBuffer textBuffer_ = VK_NULL_HANDLE;
    VkDeviceMemory textMemory_ = VK_NULL_HANDLE;
    VkDeviceSize textSize_ = 0;
};

// ---------------------------------------------------------------------------
// Direct3D 9 (and 9Ex)
// ---------------------------------------------------------------------------

long g_lastDeviceRelease = -1;

class RendererD3D9 final : public Renderer {
public:
    bool Init(HWND window, int width, int height, bool ex, bool vsync, bool fullscreen) {
        motionApi = core::kMotionApiD3D9;
        name = ex ? L"Direct3D 9Ex" : L"Direct3D 9";
        HMODULE module = LoadSystemDll(L"d3d9.dll");
        if (!module) return Fail(L"Direct3D 9 is missing.");
        D3DPRESENT_PARAMETERS pp{};
        pp.BackBufferWidth = static_cast<UINT>(width);
        pp.BackBufferHeight = static_cast<UINT>(height);
        pp.BackBufferFormat = D3DFMT_X8R8G8B8;
        pp.BackBufferCount = 2;
        pp.SwapEffect = D3DSWAPEFFECT_DISCARD;
        pp.hDeviceWindow = window;
        pp.Windowed = !fullscreen;
        // Like a game with V-SYNC off when asked: motion clarity turns it on.
        pp.PresentationInterval = vsync ? D3DPRESENT_INTERVAL_ONE : D3DPRESENT_INTERVAL_IMMEDIATE;
        const DWORD behavior = D3DCREATE_HARDWARE_VERTEXPROCESSING | D3DCREATE_FPU_PRESERVE;
        HRESULT hr = E_FAIL;
        if (ex) {
            using CreateExFn = HRESULT(WINAPI*)(UINT, IDirect3D9Ex**);
            auto create = reinterpret_cast<CreateExFn>(GetProcAddress(module, "Direct3DCreate9Ex"));
            IDirect3D9Ex* d3d = nullptr;
            if (!create || FAILED(create(D3D_SDK_VERSION, &d3d)) || !d3d) return Fail(L"Direct3D 9Ex is missing.");
            d3d_ = d3d;
            IDirect3DDevice9Ex* device = nullptr;
            D3DDISPLAYMODEEX mode{sizeof(mode), static_cast<UINT>(width), static_cast<UINT>(height), 0, pp.BackBufferFormat, D3DSCANLINEORDERING_PROGRESSIVE};
            D3DDISPLAYMODEEX* const shown = fullscreen ? &mode : nullptr;
            hr = d3d->CreateDeviceEx(D3DADAPTER_DEFAULT, D3DDEVTYPE_HAL, window, behavior, &pp, shown, &device);
            if (FAILED(hr)) hr = d3d->CreateDeviceEx(D3DADAPTER_DEFAULT, D3DDEVTYPE_HAL, window, (behavior & ~D3DCREATE_HARDWARE_VERTEXPROCESSING) | D3DCREATE_SOFTWARE_VERTEXPROCESSING, &pp, shown, &device);
            device_ = device;
        } else {
            using CreateFn = IDirect3D9*(WINAPI*)(UINT);
            auto create = reinterpret_cast<CreateFn>(GetProcAddress(module, "Direct3DCreate9"));
            d3d_ = create ? create(D3D_SDK_VERSION) : nullptr;
            if (!d3d_) return Fail(L"Direct3D 9 is missing.");
            hr = d3d_->CreateDevice(D3DADAPTER_DEFAULT, D3DDEVTYPE_HAL, window, behavior, &pp, &device_);
            if (FAILED(hr)) hr = d3d_->CreateDevice(D3DADAPTER_DEFAULT, D3DDEVTYPE_HAL, window, (behavior & ~D3DCREATE_HARDWARE_VERTEXPROCESSING) | D3DCREATE_SOFTWARE_VERTEXPROCESSING, &pp, &device_);
        }
        if (FAILED(hr) || !device_) return Fail(L"Couldn't start the Direct3D 9 device.");
        pp_ = pp;
        width_ = width;
        height_ = height;
        return true;
    }

    ~RendererD3D9() override {
        if (text_) text_->Release();
        if (device_) g_lastDeviceRelease = static_cast<long>(device_->Release());
        if (d3d_) d3d_->Release();
    }

    long ResetDevice() override {
        // Video memory of the default pool must be released first: this test has
        // none, so a failure means something else (Flatline) held some.
        if (text_) { text_->Release(); text_ = nullptr; }
        D3DPRESENT_PARAMETERS pp = pp_;
        const HRESULT hr = device_->Reset(&pp);
        if (SUCCEEDED(hr) && pp.PresentationInterval != pp_.PresentationInterval) return E_UNEXPECTED;   // The game's own words came back changed.
        return hr;
    }

    bool WaitsForRefresh() override {
        IDirect3DSwapChain9* chain = nullptr;
        D3DPRESENT_PARAMETERS now{};
        if (FAILED(device_->GetSwapChain(0, &chain)) || !chain) return false;
        const bool known = SUCCEEDED(chain->GetPresentParameters(&now));
        chain->Release();
        return known && now.PresentationInterval != D3DPRESENT_INTERVAL_IMMEDIATE;
    }

    bool Draw(const std::vector<Layer>& layers) override {
        if (&layers != &last_) { last_ = layers; textSaved_ = {}; }
        const auto color = [](const Color& c) { return D3DCOLOR_XRGB(static_cast<int>(c.r * 255 + 0.5f), static_cast<int>(c.g * 255 + 0.5f), static_cast<int>(c.b * 255 + 0.5f)); };
        device_->Clear(0, nullptr, D3DCLEAR_TARGET, color(kBackground), 1.0f, 0);
        for (const auto& layer : layers) {
            if (layer.rects.empty()) continue;
            // D3DRECT and RECT have the same layout.
            device_->Clear(static_cast<DWORD>(layer.rects.size()), reinterpret_cast<const D3DRECT*>(layer.rects.data()), D3DCLEAR_TARGET, color(layer.color), 1.0f, 0);
        }
        return true;
    }

    long Present(int interval) override {
        HRESULT hr = device_->Present(nullptr, nullptr, nullptr, nullptr);
        // Off: show each frame for two refreshes, as the other renderers do.
        if (interval > 1 && SUCCEEDED(hr)) {
            Draw(last_);
            if (textSaved_.bgra) PutText(textSaved_.bgra, textSaved_.x, textSaved_.y, textSaved_.w, textSaved_.h);
            hr = device_->Present(nullptr, nullptr, nullptr, nullptr);
        }
        return SUCCEEDED(hr) ? 0 : hr;
    }

protected:
    void PutText(const uint8_t* bgra, int x, int y, int w, int h) override {
        textSaved_ = {bgra, x, y, w, h};
        x = std::clamp(x, 0, width_);
        y = std::clamp(y, 0, height_);
        w = std::min(w, width_ - x);
        h = std::min(h, height_ - y);
        if (w <= 0 || h <= 0) return;
        if (text_ && (textW_ != w || textH_ != h)) { text_->Release(); text_ = nullptr; }
        if (!text_) {
            if (FAILED(device_->CreateOffscreenPlainSurface(static_cast<UINT>(w), static_cast<UINT>(h), D3DFMT_X8R8G8B8, D3DPOOL_SYSTEMMEM, &text_, nullptr))) { text_ = nullptr; return; }
            textW_ = w;
            textH_ = h;
        }
        D3DLOCKED_RECT locked{};
        if (FAILED(text_->LockRect(&locked, nullptr, 0))) return;
        for (int row = 0; row < h; ++row)
            std::memcpy(static_cast<uint8_t*>(locked.pBits) + static_cast<size_t>(row) * locked.Pitch, bgra + static_cast<size_t>(row) * textSaved_.w * 4, static_cast<size_t>(w) * 4);
        text_->UnlockRect();
        IDirect3DSurface9* back = nullptr;
        if (SUCCEEDED(device_->GetBackBuffer(0, 0, D3DBACKBUFFER_TYPE_MONO, &back)) && back) {
            const POINT at{x, y};
            device_->UpdateSurface(text_, nullptr, back, &at);
            back->Release();
        }
    }

private:
    bool Fail(const wchar_t* text) { error = text; return false; }
    IDirect3D9* d3d_ = nullptr;
    IDirect3DDevice9* device_ = nullptr;
    IDirect3DSurface9* text_ = nullptr;
    D3DPRESENT_PARAMETERS pp_{};
    int width_ = 0, height_ = 0, textW_ = 0, textH_ = 0;
    std::vector<Layer> last_;
    struct Text { const uint8_t* bgra = nullptr; int x = 0, y = 0, w = 0, h = 0; } textSaved_;
};


// ---------------------------------------------------------------------------
// OpenGL (1.1 with GL_BGRA): scissored clears, text with glDrawPixels.
// ---------------------------------------------------------------------------

class RendererGl final : public Renderer {
public:
    bool Init(HWND window, int width, int height) {
        motionApi = core::kMotionApiOpenGl;
        name = L"OpenGL";
        window_ = window;
        width_ = width;
        height_ = height;
        module_ = LoadSystemDll(L"opengl32.dll");
        if (!module_) return Fail(L"OpenGL is missing.");
        bool ok = true;
        const auto load = [&](auto& fn, const char* proc) {
            fn = reinterpret_cast<std::remove_reference_t<decltype(fn)>>(reinterpret_cast<void*>(GetProcAddress(module_, proc)));
            ok = ok && fn;
        };
        load(createContext_, "wglCreateContext");
        load(deleteContext_, "wglDeleteContext");
        load(makeCurrent_, "wglMakeCurrent");
        load(getProc_, "wglGetProcAddress");
        load(swap_, "wglSwapBuffers");
        load(clearColor_, "glClearColor");
        load(clear_, "glClear");
        load(scissor_, "glScissor");
        load(enable_, "glEnable");
        load(disable_, "glDisable");
        load(viewport_, "glViewport");
        load(rasterPos_, "glRasterPos2f");
        load(drawPixels_, "glDrawPixels");
        load(pixelStore_, "glPixelStorei");
        load(blendFunc_, "glBlendFunc");
        load(color_, "glColor4f");
        load(rect_, "glRectf");
        if (!ok) return Fail(L"OpenGL is missing.");
        dc_ = GetDC(window);
        PIXELFORMATDESCRIPTOR pfd{};
        pfd.nSize = sizeof(pfd);
        pfd.nVersion = 1;
        pfd.dwFlags = PFD_DRAW_TO_WINDOW | PFD_SUPPORT_OPENGL | PFD_DOUBLEBUFFER;
        pfd.iPixelType = PFD_TYPE_RGBA;
        pfd.cColorBits = 24;
        pfd.cAlphaBits = 8;
        pfd.iLayerType = PFD_MAIN_PLANE;
        const int format = ChoosePixelFormat(dc_, &pfd);
        if (!format || !SetPixelFormat(dc_, format, &pfd)) return Fail(L"Couldn't set an OpenGL pixel format.");
        context_ = createContext_(dc_);
        if (!context_ || !makeCurrent_(dc_, context_)) return Fail(L"Couldn't start OpenGL.");
        using SwapIntervalFn = BOOL(WINAPI*)(int);
        if (auto interval = reinterpret_cast<SwapIntervalFn>(reinterpret_cast<void*>(getProc_("wglSwapIntervalEXT")))) interval(1);
        viewport_(0, 0, width, height);
        using GetStringFn = const unsigned char*(WINAPI*)(unsigned);
        auto getString = reinterpret_cast<GetStringFn>(reinterpret_cast<void*>(GetProcAddress(module_, "glGetString")));
        const char* version = getString ? reinterpret_cast<const char*>(getString(0x1F02)) : nullptr;   // GL_VERSION: "major.minor ...".
        shaders = version && version[0] >= '2' && version[0] <= '9';
        return true;
    }

    ~RendererGl() override {
        if (context_) {
            makeCurrent_(nullptr, nullptr);
            deleteContext_(context_);
        }
        if (dc_) ReleaseDC(window_, dc_);
    }

    bool Draw(const std::vector<Layer>& layers) override {
        if (&layers != &last_) { last_ = layers; textSaved_ = {}; }
        disable_(kScissorTest);
        clearColor_(kBackground.r, kBackground.g, kBackground.b, 1.0f);
        clear_(kColorBufferBit);
        if (blend) {
            enable_(kBlend);
            blendFunc_(kSrcAlpha, kOneMinusSrcAlpha);
            for (const auto& layer : layers) {
                color_(layer.color.r, layer.color.g, layer.color.b, 0.5f);
                for (const RECT& r : layer.rects)
                    rect_(-1.0f + 2.0f * static_cast<float>(r.left) / static_cast<float>(width_), 1.0f - 2.0f * static_cast<float>(r.bottom) / static_cast<float>(height_),
                          -1.0f + 2.0f * static_cast<float>(r.right) / static_cast<float>(width_), 1.0f - 2.0f * static_cast<float>(r.top) / static_cast<float>(height_));
            }
            disable_(kBlend);
            return true;
        }
        enable_(kScissorTest);
        for (const auto& layer : layers) {
            clearColor_(layer.color.r, layer.color.g, layer.color.b, 1.0f);
            for (const RECT& r : layer.rects) {
                // OpenGL counts rows from the bottom.
                scissor_(r.left, height_ - r.bottom, r.right - r.left, r.bottom - r.top);
                clear_(kColorBufferBit);
            }
        }
        disable_(kScissorTest);
        return true;
    }

    long Present(int interval) override {
        if (!swap_(dc_)) return static_cast<long>(GetLastError() ? GetLastError() : 1);
        // Off: show each frame for two refreshes, as the other renderers do.
        if (interval > 1) {
            Draw(last_);
            if (textSaved_.bgra) PutText(textSaved_.bgra, textSaved_.x, textSaved_.y, textSaved_.w, textSaved_.h);
            if (!swap_(dc_)) return static_cast<long>(GetLastError() ? GetLastError() : 1);
        }
        return 0;
    }

protected:
    void PutText(const uint8_t* bgra, int x, int y, int w, int h) override {
        textSaved_ = {bgra, x, y, w, h};
        const int fullW = w;
        x = std::clamp(x, 0, width_);
        y = std::clamp(y, 0, height_);
        w = std::min(w, width_ - x);
        h = std::min(h, height_ - y);
        if (w <= 0 || h <= 0) return;
        // Bottom-up rows for glDrawPixels.
        flipped_.resize(static_cast<size_t>(w) * h * 4);
        for (int row = 0; row < h; ++row)
            std::memcpy(flipped_.data() + static_cast<size_t>(h - 1 - row) * w * 4, bgra + static_cast<size_t>(row) * fullW * 4, static_cast<size_t>(w) * 4);
        // The raster position is the text's bottom-left corner (a quarter pixel in, so it rounds to that pixel).
        rasterPos_(-1.0f + 2.0f * (static_cast<float>(x) + 0.25f) / static_cast<float>(width_),
                   -1.0f + 2.0f * (static_cast<float>(height_ - y - h) + 0.25f) / static_cast<float>(height_));
        pixelStore_(kUnpackAlignment, 4);
        drawPixels_(w, h, kBgra, kUnsignedByte, flipped_.data());
    }

private:
    static constexpr unsigned kColorBufferBit = 0x4000, kScissorTest = 0x0C11, kUnpackAlignment = 0x0CF5, kBgra = 0x80E1, kUnsignedByte = 0x1401,
                              kBlend = 0x0BE2, kSrcAlpha = 0x0302, kOneMinusSrcAlpha = 0x0303;
    bool Fail(const wchar_t* text) { error = text; return false; }
    HMODULE module_ = nullptr;
    HWND window_ = nullptr;
    HDC dc_ = nullptr;
    HGLRC context_ = nullptr;
    int width_ = 0, height_ = 0;
    HGLRC(WINAPI* createContext_)(HDC) = nullptr;
    BOOL(WINAPI* deleteContext_)(HGLRC) = nullptr;
    BOOL(WINAPI* makeCurrent_)(HDC, HGLRC) = nullptr;
    PROC(WINAPI* getProc_)(LPCSTR) = nullptr;
    BOOL(WINAPI* swap_)(HDC) = nullptr;
    void(WINAPI* clearColor_)(float, float, float, float) = nullptr;
    void(WINAPI* clear_)(unsigned) = nullptr;
    void(WINAPI* scissor_)(int, int, int, int) = nullptr;
    void(WINAPI* enable_)(unsigned) = nullptr;
    void(WINAPI* disable_)(unsigned) = nullptr;
    void(WINAPI* viewport_)(int, int, int, int) = nullptr;
    void(WINAPI* rasterPos_)(float, float) = nullptr;
    void(WINAPI* drawPixels_)(int, int, unsigned, unsigned, const void*) = nullptr;
    void(WINAPI* pixelStore_)(unsigned, int) = nullptr;
    void(WINAPI* blendFunc_)(unsigned, unsigned) = nullptr;
    void(WINAPI* color_)(float, float, float, float) = nullptr;
    void(WINAPI* rect_)(float, float, float, float) = nullptr;
    std::vector<Layer> last_;
    std::vector<uint8_t> flipped_;
    struct Text { const uint8_t* bgra = nullptr; int x = 0, y = 0, w = 0, h = 0; } textSaved_;
};

} // namespace

long LastDeviceRelease() { return g_lastDeviceRelease; }

std::unique_ptr<Renderer> MakeVulkan(HWND window, int width, int height, std::wstring& error, VkGame game) {
    auto r = std::make_unique<RendererVk>();
    if (!r->Init(window, width, height, game)) { error = r->error; return nullptr; }
    return r;
}

std::unique_ptr<Renderer> MakeD3D9(HWND window, int width, int height, bool ex, bool vsync, std::wstring& error, bool fullscreen) {
    auto r = std::make_unique<RendererD3D9>();
    if (!r->Init(window, width, height, ex, vsync, fullscreen)) { error = r->error; return nullptr; }
    return r;
}

std::unique_ptr<Renderer> MakeOpenGl(HWND window, int width, int height, std::wstring& error) {
    auto r = std::make_unique<RendererGl>();
    if (!r->Init(window, width, height)) { error = r->error; return nullptr; }
    return r;
}

} // namespace flatline::motiontest
