// FlatlinePacer.dll: motion clarity for Vulkan (see motion_vulkan.h).
//
// Per refresh, Flatline records one command buffer on the game's present queue:
//   refresh 0 (the game's image): wait for the game's render-finished
//     semaphores, copy the image into the ring (shader modes), draw over it;
//   refresh 1 and on: acquire the next image from the game's swap chain, then
//     clear it (black frames) or draw it (CRT beam, brightness, split screen).
// Each submit signals a semaphore that belongs to the image (one per swap chain
// image, as Vulkan advises), and the image is presented waiting on it. Plain
// black frames leave the game's own image and present untouched.
//
// Everything Flatline makes is its own (command pool, images, pipeline) and is
// destroyed before the game's swap chain or device goes.

#include "pacer/motion_vulkan.h"

#include <algorithm>
#include <cstring>
#include <iterator>
#include <memory>
#include <vector>

#include "core/motion.h"
#include "pacer/gpu_fence.h"
#include "pacer/motion_grab_vulkan.h"
#include "pacer/motion_loop.h"
#include "pacer/motion_presenter.h"
#include "pacer/motion_spirv.h"
#include "pacer/nv_sleep.h"
#include "pacer/nv_sleep_vulkan.h"
#include "pacer/sdr_hdr.h"
#include "pacer/sdr_hdr_vulkan.h"
#include "pacer/whole_frames.h"

#include <vulkan/vulkan_win32.h>   // vkCreateWin32SurfaceKHR (the header only needs windows.h).

namespace flatline::motion::vulkan {
namespace {

namespace core = spikebuster::core;

HMODULE g_loader = nullptr;
HookFn g_hook = nullptr;
HookPresentFn g_hookPresent = nullptr;
ChainOverFn g_chainOver = nullptr;
SRWLOCK g_lock = SRWLOCK_INIT;

struct Lock {
    Lock() { AcquireSRWLockExclusive(&g_lock); }
    ~Lock() { ReleaseSRWLockExclusive(&g_lock); }
    Lock(const Lock&) = delete;
    Lock& operator=(const Lock&) = delete;
};

// Loader functions that dispatch through a physical device or instance.
PFN_vkGetDeviceProcAddr g_getDeviceProcAddr = nullptr;

// Setup steps seen, for the self-test's report (PacerBlock::motionSetup).
constexpr uint32_t kVkStepInstall = 1, kVkStepCreateDeviceHooked = 2, kVkStepCreateDevice = 4, kVkStepDeviceComplete = 8,
                   kVkStepPresentHooked = 16, kVkStepPresentHookFailed = 32;
void Step(uint32_t bit) {
    if (auto* block = HostInfo().block) block->motionSetup |= bit;
}
PFN_vkGetPhysicalDeviceMemoryProperties g_memoryProperties = nullptr;
PFN_vkGetPhysicalDeviceQueueFamilyProperties g_queueFamilies = nullptr;
PFN_vkGetPhysicalDeviceFormatProperties g_formatProperties = nullptr;
PFN_vkGetPhysicalDeviceSurfaceCapabilitiesKHR g_surfaceCapabilities = nullptr;

// Originals of the loader hooks.
PFN_vkCreateDevice g_createDevice = nullptr;
PFN_vkCreateWin32SurfaceKHR g_createSurface = nullptr;
PFN_vkDestroySurfaceKHR g_destroySurface = nullptr;

// The device functions Flatline calls itself.
#define FLATLINE_VK_DEVICE_FUNCTIONS(X) \
    X(vkGetDeviceQueue) X(vkDeviceWaitIdle) X(vkQueueSubmit) X(vkGetSwapchainImagesKHR) X(vkAcquireNextImageKHR) \
    X(vkCreateCommandPool) X(vkDestroyCommandPool) X(vkAllocateCommandBuffers) X(vkResetCommandBuffer) \
    X(vkBeginCommandBuffer) X(vkEndCommandBuffer) X(vkCreateFence) X(vkDestroyFence) X(vkWaitForFences) X(vkResetFences) \
    X(vkCreateSemaphore) X(vkDestroySemaphore) X(vkCreateImage) X(vkDestroyImage) X(vkGetImageMemoryRequirements) \
    X(vkAllocateMemory) X(vkFreeMemory) X(vkBindImageMemory) X(vkCreateImageView) X(vkDestroyImageView) \
    X(vkCreateBuffer) X(vkDestroyBuffer) X(vkGetBufferMemoryRequirements) X(vkBindBufferMemory) X(vkMapMemory) X(vkUnmapMemory) \
    X(vkCreateSampler) X(vkDestroySampler) X(vkCreateDescriptorSetLayout) X(vkDestroyDescriptorSetLayout) \
    X(vkCreateDescriptorPool) X(vkDestroyDescriptorPool) X(vkAllocateDescriptorSets) X(vkUpdateDescriptorSets) \
    X(vkCreatePipelineLayout) X(vkDestroyPipelineLayout) X(vkCreateShaderModule) X(vkDestroyShaderModule) \
    X(vkCreateGraphicsPipelines) X(vkDestroyPipeline) X(vkCreateRenderPass) X(vkDestroyRenderPass) \
    X(vkCreateFramebuffer) X(vkDestroyFramebuffer) X(vkCmdPipelineBarrier) X(vkCmdCopyImage) X(vkCmdCopyImageToBuffer) \
    X(vkCmdClearColorImage) X(vkCmdBeginRenderPass) X(vkCmdEndRenderPass) X(vkCmdBindPipeline) X(vkCmdBindDescriptorSets) \
    X(vkCmdPushConstants) X(vkCmdDraw) X(vkCmdSetViewport) X(vkCmdSetScissor)

struct Device {
    VkDevice device = VK_NULL_HANDLE;
    VkPhysicalDevice physical = VK_NULL_HANDLE;
    std::vector<std::pair<VkQueue, uint32_t>> queues;   // Queue and its family.
    std::vector<VkQueueFamilyProperties> families;
    VkPhysicalDeviceMemoryProperties memory{};
#define FLATLINE_VK_MEMBER(name) PFN_##name name = nullptr;
    FLATLINE_VK_DEVICE_FUNCTIONS(FLATLINE_VK_MEMBER)
#undef FLATLINE_VK_MEMBER
    bool complete = false;
    Sharing sharing;
};

struct Swapchain {
    VkSwapchainKHR handle = VK_NULL_HANDLE;
    Device* device = nullptr;
    VkSurfaceKHR surface = VK_NULL_HANDLE;
    HWND window = nullptr;
    VkFormat format = VK_FORMAT_UNDEFINED;
    VkColorSpaceKHR colorSpace = VK_COLOR_SPACE_SRGB_NONLINEAR_KHR;
    VkExtent2D extent{};
    VkPresentModeKHR presentMode = VK_PRESENT_MODE_FIFO_KHR;
    VkImageUsageFlags usage = 0;
    std::vector<VkImage> images;
    bool exclusive = false;   // The game has taken the whole display for itself.
};

std::vector<std::unique_ptr<Device>> g_devices;
std::vector<Swapchain> g_swapchains;
std::vector<std::pair<VkSurfaceKHR, HWND>> g_surfaces;

Device* FindDevice(VkDevice device) {
    for (auto& d : g_devices) if (d->device == device) return d.get();
    return nullptr;
}

Swapchain* FindSwapchain(VkSwapchainKHR handle) {
    for (auto& s : g_swapchains) if (s.handle == handle) return &s;
    return nullptr;
}

// ---------------------------------------------------------------------------
// Formats
// ---------------------------------------------------------------------------

// The ring's format (raw values: sRGB swap chains are read as UNORM) and the
// bytes per pixel; false when Flatline doesn't handle the format.
bool RingFormat(VkFormat format, VkFormat& ring) {
    switch (format) {
    case VK_FORMAT_B8G8R8A8_UNORM: case VK_FORMAT_B8G8R8A8_SRGB: ring = VK_FORMAT_B8G8R8A8_UNORM; return true;
    case VK_FORMAT_R8G8B8A8_UNORM: case VK_FORMAT_R8G8B8A8_SRGB: ring = VK_FORMAT_R8G8B8A8_UNORM; return true;
    case VK_FORMAT_A8B8G8R8_UNORM_PACK32: case VK_FORMAT_A8B8G8R8_SRGB_PACK32: ring = VK_FORMAT_A8B8G8R8_UNORM_PACK32; return true;
    case VK_FORMAT_A2B10G10R10_UNORM_PACK32: case VK_FORMAT_A2R10G10B10_UNORM_PACK32:
    case VK_FORMAT_R16G16B16A16_SFLOAT: ring = format; return true;
    default: return false;
    }
}

bool IsSrgb(VkFormat format) {
    return format == VK_FORMAT_B8G8R8A8_SRGB || format == VK_FORMAT_R8G8B8A8_SRGB || format == VK_FORMAT_A8B8G8R8_SRGB_PACK32;
}

uint32_t MemoryType(const VkPhysicalDeviceMemoryProperties& memory, uint32_t bits, VkMemoryPropertyFlags wanted) {
    for (uint32_t i = 0; i < memory.memoryTypeCount; ++i)
        if ((bits & (1u << i)) && (memory.memoryTypes[i].propertyFlags & wanted) == wanted) return i;
    return UINT32_MAX;
}

VkImageMemoryBarrier Barrier(VkImage image, VkImageLayout from, VkImageLayout to, VkAccessFlags srcAccess, VkAccessFlags dstAccess) {
    VkImageMemoryBarrier b{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
    b.srcAccessMask = srcAccess;
    b.dstAccessMask = dstAccess;
    b.oldLayout = from;
    b.newLayout = to;
    b.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    b.image = image;
    b.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    return b;
}

// ---------------------------------------------------------------------------
// The engine: a motion Target on one Vulkan swap chain.
// ---------------------------------------------------------------------------

class Engine final : public Target {
public:
    Engine(Device& device, const Swapchain& swapchain) : d_(device), sc_(swapchain) {}
    ~Engine() override { Destroy(); }

    // The swap chain's images, the command buffers, and the shader modes' ring and pipeline.
    bool Init(VkQueue queue) {
        api = core::kMotionApiVulkan;
        format = static_cast<uint32_t>(sc_.format);
        width = sc_.extent.width;
        height = sc_.extent.height;
        window = sc_.window;
        srgbView = IsSrgb(sc_.format);
        if (sc_.presentMode != VK_PRESENT_MODE_FIFO_KHR && sc_.presentMode != VK_PRESENT_MODE_FIFO_RELAXED_KHR) return Unsupported(core::kMotionErrorNoVsync);
        if (!(sc_.usage & VK_IMAGE_USAGE_TRANSFER_DST_BIT)) return Unsupported(core::kMotionErrorSwapUsage);
        uint32_t family = UINT32_MAX;
        for (const auto& q : d_.queues) if (q.first == queue) family = q.second;
        if (family == UINT32_MAX || family >= d_.families.size()) return Unsupported(core::kMotionErrorQueue);
        const VkQueueFlags flags = d_.families[family].queueFlags;
        if (!(flags & (VK_QUEUE_GRAPHICS_BIT | VK_QUEUE_COMPUTE_BIT))) return Unsupported(core::kMotionErrorQueue);
        graphics_ = (flags & VK_QUEUE_GRAPHICS_BIT) != 0;
        queue_ = queue;

        uint32_t count = 0;
        if (Check(d_.vkGetSwapchainImagesKHR(d_.device, sc_.handle, &count, nullptr)) && count) {
            images_.resize(count);
            Check(d_.vkGetSwapchainImagesKHR(d_.device, sc_.handle, &count, images_.data()));
            images_.resize(count);
        }
        if (images_.empty()) return false;
        VkSemaphoreCreateInfo semaphore{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
        renderDone_.assign(images_.size(), VK_NULL_HANDLE);
        for (auto& s : renderDone_) if (!Check(d_.vkCreateSemaphore(d_.device, &semaphore, nullptr, &s))) return false;

        VkCommandPoolCreateInfo pool{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
        pool.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
        pool.queueFamilyIndex = family;
        if (!Check(d_.vkCreateCommandPool(d_.device, &pool, nullptr, &pool_))) return false;
        VkCommandBuffer buffers[kContexts]{};
        VkCommandBufferAllocateInfo allocate{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
        allocate.commandPool = pool_;
        allocate.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
        allocate.commandBufferCount = kContexts;
        if (!Check(d_.vkAllocateCommandBuffers(d_.device, &allocate, buffers))) return false;
        VkFenceCreateInfo fence{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
        for (int i = 0; i < kContexts; ++i) {
            // Command buffers from the pool are the device's dispatchable objects
            // already (the loader set them up in vkAllocateCommandBuffers).
            ctx_[i].cmd = buffers[i];
            if (!Check(d_.vkCreateFence(d_.device, &fence, nullptr, &ctx_[i].fence)) ||
                !Check(d_.vkCreateSemaphore(d_.device, &semaphore, nullptr, &ctx_[i].acquired))) return false;
        }

        // HDR: how the swap chain encodes light, and the display's peak.
        if (sc_.colorSpace == VK_COLOR_SPACE_HDR10_ST2084_EXT) encoding = 2;
        else if (sc_.colorSpace == VK_COLOR_SPACE_EXTENDED_SRGB_LINEAR_EXT && sc_.format == VK_FORMAT_R16G16B16A16_SFLOAT) encoding = 1;
        if (encoding) peakNits = window ? PeakNitsForWindow(window, nullptr, &fullFrameNits) : 0;
        if (encoding && peakNits <= 0) peakNits = 800.0;

        // The shader modes need to draw into the swap chain and copy from it.
        canDraw_ = graphics_ && (sc_.usage & VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT) && (sc_.usage & VK_IMAGE_USAGE_TRANSFER_SRC_BIT) &&
                   RingFormat(sc_.format, ringFormat_) && InitDraw();
        canCapture_ = (sc_.usage & VK_IMAGE_USAGE_TRANSFER_SRC_BIT) &&
                      (sc_.format == VK_FORMAT_B8G8R8A8_UNORM || sc_.format == VK_FORMAT_B8G8R8A8_SRGB ||
                       sc_.format == VK_FORMAT_R8G8B8A8_UNORM || sc_.format == VK_FORMAT_R8G8B8A8_SRGB);
        return true;
    }

    // The game's present call this frame.
    void SetCall(const VkPresentInfoKHR* info, PFN_vkQueuePresentKHR present) { info_ = info; present_ = present; }
    VkResult result = VK_SUCCESS;

    bool CanDraw() override {
        if (!canDraw_) error = core::kMotionErrorSwapUsage;
        return canDraw_;
    }

    bool Begin(int index) override {
        rec_ = nullptr;
        capture_ = nullptr;
        if (index == 0) {
            current_ = info_->pImageIndices[0];
            layout_ = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
            game_ = true;
            return current_ < images_.size();
        }
        // The next image of the game's swap chain. Its acquire semaphore is
        // waited on by this refresh's submit, which the context's fence guards.
        Context& c = Next();
        uint32_t image = 0;
        const VkResult r = d_.vkAcquireNextImageKHR(d_.device, sc_.handle, 1'000'000'000ull, c.acquired, VK_NULL_HANDLE, &image);
        if ((r != VK_SUCCESS && r != VK_SUBOPTIMAL_KHR) || image >= images_.size()) return false;
        current_ = image;
        layout_ = VK_IMAGE_LAYOUT_UNDEFINED;   // Every pixel is drawn or cleared.
        game_ = false;
        StartRecording(c);
        c.waitAcquired = true;
        return true;
    }

    void CopyFrame(int slot) override {
        VkCommandBuffer cmd = Record();
        if (!cmd || !canDraw_) return;
        VkImageMemoryBarrier before[2]{
            Barrier(images_[current_], layout_, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, 0, VK_ACCESS_TRANSFER_READ_BIT),
            Barrier(ring_[slot].image, ring_[slot].ready ? VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL : VK_IMAGE_LAYOUT_UNDEFINED,
                    VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 0, VK_ACCESS_TRANSFER_WRITE_BIT)};
        d_.vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr, 2, before);
        VkImageCopy region{};
        region.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
        region.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
        region.extent = {width, height, 1};
        d_.vkCmdCopyImage(cmd, images_[current_], VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, ring_[slot].image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);
        VkImageMemoryBarrier after = Barrier(ring_[slot].image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL,
                                             VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT);
        d_.vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0, 0, nullptr, 0, nullptr, 1, &after);
        ring_[slot].ready = true;
        layout_ = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
    }

    void Draw(const Params& params, const int slots[3]) override {
        VkCommandBuffer cmd = Record();
        if (!cmd || !canDraw_) return;
        VkImageMemoryBarrier toTarget = Barrier(images_[current_], layout_, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL,
                                                VK_ACCESS_TRANSFER_READ_BIT, VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT);
        d_.vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, 0, 0, nullptr, 0, nullptr, 1, &toTarget);
        VkRenderPassBeginInfo begin{VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};
        begin.renderPass = renderPass_;
        begin.framebuffer = framebuffers_[current_];
        begin.renderArea = {{0, 0}, {width, height}};
        d_.vkCmdBeginRenderPass(cmd, &begin, VK_SUBPASS_CONTENTS_INLINE);
        VkViewport viewport{0, 0, static_cast<float>(width), static_cast<float>(height), 0, 1};
        VkRect2D scissor{{0, 0}, {width, height}};
        d_.vkCmdSetViewport(cmd, 0, 1, &viewport);
        d_.vkCmdSetScissor(cmd, 0, 1, &scissor);
        d_.vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline_);
        // Set k binds the ring as (k, k+1, k+2): slots are always in that order.
        d_.vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipelineLayout_, 0, 1, &sets_[slots[0]], 0, nullptr);
        d_.vkCmdPushConstants(cmd, pipelineLayout_, VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(Params), &params);
        d_.vkCmdDraw(cmd, 3, 1, 0, 0);
        d_.vkCmdEndRenderPass(cmd);
        layout_ = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    }

    void Clear() override {
        VkCommandBuffer cmd = Record();
        if (!cmd) return;
        VkImageMemoryBarrier toClear = Barrier(images_[current_], layout_, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 0, VK_ACCESS_TRANSFER_WRITE_BIT);
        d_.vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr, 1, &toClear);
        VkClearColorValue black{};
        black.float32[3] = 1.0f;
        VkImageSubresourceRange range{VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        d_.vkCmdClearColorImage(cmd, images_[current_], VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &black, 1, &range);
        layout_ = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    }

    // Bright-scene guard (1.34 in Vulkan, as in D3D11/12): the measure shader draws
    // the frame's light histogram into a 16 x 1 image, copied into a small host
    // buffer. Each frame reads the copy from two frames earlier once the GPU has
    // finished it, so the game never waits for it.
    bool Measure(const Params& params, int slot, float* bins) override {
        if (!canDraw_ || slot < 0 || slot > 2 || !EnsureMeasure()) return false;
        VkCommandBuffer cmd = Record();
        if (!cmd) return false;
        const unsigned n = measureNext_ % kMeasureReads;
        VkRenderPassBeginInfo begin{VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};
        begin.renderPass = measurePass_;
        begin.framebuffer = measureFramebuffer_;
        begin.renderArea = {{0, 0}, {static_cast<uint32_t>(core::kAblBins), 1}};
        d_.vkCmdBeginRenderPass(cmd, &begin, VK_SUBPASS_CONTENTS_INLINE);
        VkViewport viewport{0, 0, static_cast<float>(core::kAblBins), 1, 0, 1};
        VkRect2D scissor{{0, 0}, {static_cast<uint32_t>(core::kAblBins), 1}};
        d_.vkCmdSetViewport(cmd, 0, 1, &viewport);
        d_.vkCmdSetScissor(cmd, 0, 1, &scissor);
        d_.vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, measurePipeline_);
        d_.vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, pipelineLayout_, 0, 1, &sets_[slot], 0, nullptr);
        d_.vkCmdPushConstants(cmd, pipelineLayout_, VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(Params), &params);
        d_.vkCmdDraw(cmd, 3, 1, 0, 0);
        d_.vkCmdEndRenderPass(cmd);   // Leaves the image ready to copy (see EnsureMeasure).
        VkBufferImageCopy region{};
        region.bufferOffset = static_cast<VkDeviceSize>(n) * kMeasureBytes;
        region.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
        region.imageExtent = {static_cast<uint32_t>(core::kAblBins), 1, 1};
        d_.vkCmdCopyImageToBuffer(cmd, measureImage_, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, measureBuffer_, 1, &region);
        VkMemoryBarrier toHost{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
        toHost.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        toHost.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
        d_.vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT, 0, 1, &toHost, 0, nullptr, 0, nullptr);
        measureSerial_[n] = rec_->serial;
        ++measureNext_;
        // The oldest copy: ready once its submission is known to have finished.
        const unsigned oldest = measureNext_ % kMeasureReads;
        const uint64_t serial = measureSerial_[oldest];
        if (!serial) return false;
        // Submissions on one queue finish in order, so a later finished one counts.
        bool done = finished_ >= serial;
        for (auto& c : ctx_)
            if (!done && c.submitted && c.serial >= serial && d_.vkWaitForFences(d_.device, 1, &c.fence, VK_TRUE, 0) == VK_SUCCESS) {
                done = true;
                if (c.serial > finished_) finished_ = c.serial;
            }
        if (!done) return false;
        measureSerial_[oldest] = 0;
        memcpy(bins, static_cast<const uint8_t*>(measureData_) + static_cast<size_t>(oldest) * kMeasureBytes, kMeasureBytes);
        return true;
    }

    void CaptureRefresh(const wchar_t* path) override { if (canCapture_) capture_ = path; }

    bool Present(int index) override {
        if (capture_ && !EnsureReadback()) capture_ = nullptr;
        if (capture_) {
            VkCommandBuffer cmd = Record();
            if (cmd) {
                VkImageMemoryBarrier toCopy = Barrier(images_[current_], layout_, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL,
                                                      VK_ACCESS_TRANSFER_WRITE_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, VK_ACCESS_TRANSFER_READ_BIT);
                d_.vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr, 1, &toCopy);
                VkBufferImageCopy region{};
                region.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
                region.imageExtent = {width, height, 1};
                d_.vkCmdCopyImageToBuffer(cmd, images_[current_], VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, readback_.buffer, 1, &region);
                layout_ = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
            }
        }
        VkPresentInfoKHR present{VK_STRUCTURE_TYPE_PRESENT_INFO_KHR};
        present.swapchainCount = 1;
        present.pSwapchains = &sc_.handle;
        present.pImageIndices = &current_;
        if (index == 0) { present.pNext = info_->pNext; present.pResults = info_->pResults; }
        Context* submitted = rec_;
        if (rec_) {
            // Hand the image back for presenting, then submit.
            VkImageMemoryBarrier toPresent = Barrier(images_[current_], layout_, VK_IMAGE_LAYOUT_PRESENT_SRC_KHR,
                                                     VK_ACCESS_TRANSFER_WRITE_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, 0);
            d_.vkCmdPipelineBarrier(rec_->cmd, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, 0, 0, nullptr, 0, nullptr, 1, &toPresent);
            layout_ = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
            d_.vkEndCommandBuffer(rec_->cmd);
            std::vector<VkSemaphore> waits;
            std::vector<VkPipelineStageFlags> stages;
            if (index == 0 && game_) waits.assign(info_->pWaitSemaphores, info_->pWaitSemaphores + info_->waitSemaphoreCount);
            if (rec_->waitAcquired) waits.push_back(rec_->acquired);
            stages.assign(waits.size(), VK_PIPELINE_STAGE_ALL_COMMANDS_BIT);
            VkSubmitInfo submit{VK_STRUCTURE_TYPE_SUBMIT_INFO};
            submit.waitSemaphoreCount = static_cast<uint32_t>(waits.size());
            submit.pWaitSemaphores = waits.data();
            submit.pWaitDstStageMask = stages.data();
            submit.commandBufferCount = 1;
            submit.pCommandBuffers = &rec_->cmd;
            submit.signalSemaphoreCount = 1;
            submit.pSignalSemaphores = &renderDone_[current_];
            const VkResult r = d_.vkQueueSubmit(queue_, 1, &submit, rec_->fence);
            rec_->submitted = r == VK_SUCCESS;
            rec_->waitAcquired = false;
            rec_ = nullptr;
            if (r != VK_SUCCESS) { if (index == 0) result = r; return false; }
            present.waitSemaphoreCount = 1;
            present.pWaitSemaphores = &renderDone_[current_];
        } else {
            // Plain black frames: the game's own image, as the game presents it.
            present.waitSemaphoreCount = info_->waitSemaphoreCount;
            present.pWaitSemaphores = info_->pWaitSemaphores;
        }
        const VkResult r = present_(queue_, &present);
        if (index == 0) result = r;
        if (capture_ && submitted) {
            if (d_.vkWaitForFences(d_.device, 1, &submitted->fence, VK_TRUE, 2'000'000'000ull) == VK_SUCCESS) {
                void* data = nullptr;
                if (d_.vkMapMemory(d_.device, readback_.memory, 0, VK_WHOLE_SIZE, 0, &data) == VK_SUCCESS && data) {
                    WriteBmp(capture_, static_cast<const uint8_t*>(data), width * 4, width, height,
                             sc_.format == VK_FORMAT_B8G8R8A8_UNORM || sc_.format == VK_FORMAT_B8G8R8A8_SRGB);
                    d_.vkUnmapMemory(d_.device, readback_.memory);
                }
            }
        }
        capture_ = nullptr;
        return r == VK_SUCCESS || r == VK_SUBOPTIMAL_KHR;
    }

    void EndFrame() override {
        // A refresh that was acquired but not presented (it can't happen with the
        // loop's order, but never leave a signaled semaphore behind).
        if (rec_) {
            d_.vkEndCommandBuffer(rec_->cmd);
            if (rec_->waitAcquired) {
                VkPipelineStageFlags stage = VK_PIPELINE_STAGE_ALL_COMMANDS_BIT;
                VkSubmitInfo submit{VK_STRUCTURE_TYPE_SUBMIT_INFO};
                submit.waitSemaphoreCount = 1;
                submit.pWaitSemaphores = &rec_->acquired;
                submit.pWaitDstStageMask = &stage;
                rec_->submitted = d_.vkQueueSubmit(queue_, 1, &submit, rec_->fence) == VK_SUCCESS;
                rec_->waitAcquired = false;
            }
            rec_ = nullptr;
        }
        capture_ = nullptr;
    }

    void PassThrough() override { result = present_(queue_, info_); }
    bool GradePresentsItself() const override { return true; }

    // Waits for Flatline's own work on the GPU (before anything is destroyed).
    void WaitIdle() {
        for (auto& c : ctx_)
            if (c.submitted && c.fence) d_.vkWaitForFences(d_.device, 1, &c.fence, VK_TRUE, 2'000'000'000ull);
    }

    VkSwapchainKHR Handle() const { return sc_.handle; }
    VkDevice DeviceHandle() const { return d_.device; }

private:
    static constexpr int kContexts = 8;
    struct Context {
        VkCommandBuffer cmd = VK_NULL_HANDLE;
        VkFence fence = VK_NULL_HANDLE;
        VkSemaphore acquired = VK_NULL_HANDLE;
        bool submitted = false;
        bool waitAcquired = false;
        uint64_t serial = 0;   // Which recording this is (counts up).
    };
    struct RingImage { VkImage image = VK_NULL_HANDLE; VkDeviceMemory memory = VK_NULL_HANDLE; VkImageView view = VK_NULL_HANDLE; bool ready = false; };
    struct Readback { VkBuffer buffer = VK_NULL_HANDLE; VkDeviceMemory memory = VK_NULL_HANDLE; };

    bool Check(VkResult r) {
        if (r == VK_SUCCESS) return true;
        error = static_cast<int32_t>(r);
        errorUnsupported = false;
        return false;
    }

    bool Unsupported(int32_t code) {
        error = code;
        errorUnsupported = true;
        return false;
    }

    Context& Next() {
        Context& c = ctx_[next_++ % kContexts];
        if (c.submitted) {
            if (d_.vkWaitForFences(d_.device, 1, &c.fence, VK_TRUE, 2'000'000'000ull) == VK_SUCCESS && c.serial > finished_) finished_ = c.serial;
            c.submitted = false;
        }
        d_.vkResetFences(d_.device, 1, &c.fence);
        c.serial = ++serial_;
        return c;
    }

    void StartRecording(Context& c) {
        d_.vkResetCommandBuffer(c.cmd, 0);
        VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
        begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
        d_.vkBeginCommandBuffer(c.cmd, &begin);
        rec_ = &c;
    }

    // This refresh's command buffer, started on first use.
    VkCommandBuffer Record() {
        if (!rec_) StartRecording(Next());
        return rec_->cmd;
    }

    bool InitDraw() {
        VkFormatProperties properties{};
        g_formatProperties(d_.physical, ringFormat_, &properties);
        if (!(properties.optimalTilingFeatures & VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT)) return false;
        // Ring: three copies of the game's last frames, read by the shader.
        for (auto& r : ring_) {
            VkImageCreateInfo image{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
            image.imageType = VK_IMAGE_TYPE_2D;
            image.format = ringFormat_;
            image.extent = {width, height, 1};
            image.mipLevels = 1;
            image.arrayLayers = 1;
            image.samples = VK_SAMPLE_COUNT_1_BIT;
            image.tiling = VK_IMAGE_TILING_OPTIMAL;
            image.usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
            image.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
            image.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
            if (!Check(d_.vkCreateImage(d_.device, &image, nullptr, &r.image))) return false;
            VkMemoryRequirements needs{};
            d_.vkGetImageMemoryRequirements(d_.device, r.image, &needs);
            VkMemoryAllocateInfo allocate{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
            allocate.allocationSize = needs.size;
            allocate.memoryTypeIndex = MemoryType(d_.memory, needs.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
            if (allocate.memoryTypeIndex == UINT32_MAX) allocate.memoryTypeIndex = MemoryType(d_.memory, needs.memoryTypeBits, 0);
            if (allocate.memoryTypeIndex == UINT32_MAX || !Check(d_.vkAllocateMemory(d_.device, &allocate, nullptr, &r.memory)) ||
                !Check(d_.vkBindImageMemory(d_.device, r.image, r.memory, 0))) return false;
            VkImageViewCreateInfo view{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
            view.image = r.image;
            view.viewType = VK_IMAGE_VIEW_TYPE_2D;
            view.format = ringFormat_;
            view.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
            if (!Check(d_.vkCreateImageView(d_.device, &view, nullptr, &r.view))) return false;
        }
        // The swap chain's images as render targets (their own format: an sRGB
        // swap chain encodes what the shader writes).
        views_.assign(images_.size(), VK_NULL_HANDLE);
        framebuffers_.assign(images_.size(), VK_NULL_HANDLE);
        VkAttachmentDescription attachment{};
        attachment.format = sc_.format;
        attachment.samples = VK_SAMPLE_COUNT_1_BIT;
        attachment.loadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
        attachment.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
        attachment.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
        attachment.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
        attachment.initialLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
        attachment.finalLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
        VkAttachmentReference reference{0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
        VkSubpassDescription subpass{};
        subpass.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
        subpass.colorAttachmentCount = 1;
        subpass.pColorAttachments = &reference;
        VkRenderPassCreateInfo pass{VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO};
        pass.attachmentCount = 1;
        pass.pAttachments = &attachment;
        pass.subpassCount = 1;
        pass.pSubpasses = &subpass;
        if (!Check(d_.vkCreateRenderPass(d_.device, &pass, nullptr, &renderPass_))) return false;
        for (size_t i = 0; i < images_.size(); ++i) {
            VkImageViewCreateInfo view{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
            view.image = images_[i];
            view.viewType = VK_IMAGE_VIEW_TYPE_2D;
            view.format = sc_.format;
            view.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
            if (!Check(d_.vkCreateImageView(d_.device, &view, nullptr, &views_[i]))) return false;
            VkFramebufferCreateInfo framebuffer{VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO};
            framebuffer.renderPass = renderPass_;
            framebuffer.attachmentCount = 1;
            framebuffer.pAttachments = &views_[i];
            framebuffer.width = width;
            framebuffer.height = height;
            framebuffer.layers = 1;
            if (!Check(d_.vkCreateFramebuffer(d_.device, &framebuffer, nullptr, &framebuffers_[i]))) return false;
        }
        // Shader resources: three ring images (as samplers), 12 floats of constants.
        VkSamplerCreateInfo sampler{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
        sampler.magFilter = VK_FILTER_NEAREST;
        sampler.minFilter = VK_FILTER_NEAREST;
        sampler.mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST;
        sampler.addressModeU = sampler.addressModeV = sampler.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        sampler.maxLod = 0.0f;
        if (!Check(d_.vkCreateSampler(d_.device, &sampler, nullptr, &sampler_))) return false;
        VkDescriptorSetLayoutBinding bindings[3]{};
        for (uint32_t i = 0; i < 3; ++i) {
            bindings[i].binding = i;
            bindings[i].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
            bindings[i].descriptorCount = 1;
            bindings[i].stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;
        }
        VkDescriptorSetLayoutCreateInfo setLayout{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
        setLayout.bindingCount = 3;
        setLayout.pBindings = bindings;
        if (!Check(d_.vkCreateDescriptorSetLayout(d_.device, &setLayout, nullptr, &setLayout_))) return false;
        VkPushConstantRange constants{VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(Params)};
        VkPipelineLayoutCreateInfo layout{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
        layout.setLayoutCount = 1;
        layout.pSetLayouts = &setLayout_;
        layout.pushConstantRangeCount = 1;
        layout.pPushConstantRanges = &constants;
        if (!Check(d_.vkCreatePipelineLayout(d_.device, &layout, nullptr, &pipelineLayout_))) return false;
        VkDescriptorPoolSize size{VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 9};
        VkDescriptorPoolCreateInfo descriptorPool{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
        descriptorPool.maxSets = 3;
        descriptorPool.poolSizeCount = 1;
        descriptorPool.pPoolSizes = &size;
        if (!Check(d_.vkCreateDescriptorPool(d_.device, &descriptorPool, nullptr, &descriptorPool_))) return false;
        VkDescriptorSetLayout layouts[3]{setLayout_, setLayout_, setLayout_};
        VkDescriptorSetAllocateInfo allocateSets{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
        allocateSets.descriptorPool = descriptorPool_;
        allocateSets.descriptorSetCount = 3;
        allocateSets.pSetLayouts = layouts;
        if (!Check(d_.vkAllocateDescriptorSets(d_.device, &allocateSets, sets_))) return false;
        VkDescriptorImageInfo infos[9]{};
        VkWriteDescriptorSet writes[9]{};
        for (int set = 0; set < 3; ++set) {
            for (int i = 0; i < 3; ++i) {
                const int n = set * 3 + i;
                infos[n] = {sampler_, ring_[(set + i) % 3].view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
                writes[n] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
                writes[n].dstSet = sets_[set];
                writes[n].dstBinding = static_cast<uint32_t>(i);
                writes[n].descriptorCount = 1;
                writes[n].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
                writes[n].pImageInfo = &infos[n];
            }
        }
        d_.vkUpdateDescriptorSets(d_.device, 9, writes, 0, nullptr);
        // Pipeline: a triangle that covers the screen, the shader does the rest.
        return MakePipeline(kMotionFragSpirv, sizeof(kMotionFragSpirv), renderPass_, pipeline_);
    }

    // A full-screen triangle pipeline with this fragment shader, for this render pass.
    bool MakePipeline(const uint32_t* fragmentCode, size_t fragmentSize, VkRenderPass renderPass, VkPipeline& out) {
        VkShaderModule vertex = VK_NULL_HANDLE, fragment = VK_NULL_HANDLE;
        VkShaderModuleCreateInfo module{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
        module.codeSize = sizeof(kMotionVertSpirv);
        module.pCode = kMotionVertSpirv;
        if (!Check(d_.vkCreateShaderModule(d_.device, &module, nullptr, &vertex))) return false;
        module.codeSize = fragmentSize;
        module.pCode = fragmentCode;
        if (!Check(d_.vkCreateShaderModule(d_.device, &module, nullptr, &fragment))) { d_.vkDestroyShaderModule(d_.device, vertex, nullptr); return false; }
        VkPipelineShaderStageCreateInfo stages[2]{};
        stages[0] = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO};
        stages[0].stage = VK_SHADER_STAGE_VERTEX_BIT;
        stages[0].module = vertex;
        stages[0].pName = "main";
        stages[1] = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO};
        stages[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT;
        stages[1].module = fragment;
        stages[1].pName = "main";
        VkPipelineVertexInputStateCreateInfo input{VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
        VkPipelineInputAssemblyStateCreateInfo assembly{VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO};
        assembly.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
        VkPipelineViewportStateCreateInfo viewport{VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO};
        viewport.viewportCount = 1;
        viewport.scissorCount = 1;
        VkPipelineRasterizationStateCreateInfo raster{VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO};
        raster.polygonMode = VK_POLYGON_MODE_FILL;
        raster.cullMode = VK_CULL_MODE_NONE;
        raster.frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE;
        raster.lineWidth = 1.0f;
        VkPipelineMultisampleStateCreateInfo multisample{VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO};
        multisample.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
        VkPipelineColorBlendAttachmentState blendAttachment{};
        blendAttachment.colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT | VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;
        VkPipelineColorBlendStateCreateInfo blend{VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO};
        blend.attachmentCount = 1;
        blend.pAttachments = &blendAttachment;
        VkDynamicState dynamicStates[2]{VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
        VkPipelineDynamicStateCreateInfo dynamic{VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO};
        dynamic.dynamicStateCount = 2;
        dynamic.pDynamicStates = dynamicStates;
        VkGraphicsPipelineCreateInfo pipeline{VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO};
        pipeline.stageCount = 2;
        pipeline.pStages = stages;
        pipeline.pVertexInputState = &input;
        pipeline.pInputAssemblyState = &assembly;
        pipeline.pViewportState = &viewport;
        pipeline.pRasterizationState = &raster;
        pipeline.pMultisampleState = &multisample;
        pipeline.pColorBlendState = &blend;
        pipeline.pDynamicState = &dynamic;
        pipeline.layout = pipelineLayout_;
        pipeline.renderPass = renderPass;
        const bool made = Check(d_.vkCreateGraphicsPipelines(d_.device, VK_NULL_HANDLE, 1, &pipeline, nullptr, &out));
        d_.vkDestroyShaderModule(d_.device, vertex, nullptr);
        d_.vkDestroyShaderModule(d_.device, fragment, nullptr);
        return made;
    }

    bool EnsureMeasure() {
        if (measurePipeline_) return true;
        if (measureFailed_) return false;
        measureFailed_ = true;   // Until everything below is made.
        const VkFormat format = VK_FORMAT_R32G32_SFLOAT;
        VkFormatProperties properties{};
        g_formatProperties(d_.physical, format, &properties);
        if (!(properties.optimalTilingFeatures & VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BIT)) return false;
        VkImageCreateInfo image{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
        image.imageType = VK_IMAGE_TYPE_2D;
        image.format = format;
        image.extent = {static_cast<uint32_t>(core::kAblBins), 1, 1};
        image.mipLevels = 1;
        image.arrayLayers = 1;
        image.samples = VK_SAMPLE_COUNT_1_BIT;
        image.tiling = VK_IMAGE_TILING_OPTIMAL;
        image.usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
        image.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
        image.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        if (d_.vkCreateImage(d_.device, &image, nullptr, &measureImage_) != VK_SUCCESS) { measureImage_ = VK_NULL_HANDLE; return false; }
        VkMemoryRequirements needs{};
        d_.vkGetImageMemoryRequirements(d_.device, measureImage_, &needs);
        VkMemoryAllocateInfo allocate{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
        allocate.allocationSize = needs.size;
        allocate.memoryTypeIndex = MemoryType(d_.memory, needs.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
        if (allocate.memoryTypeIndex == UINT32_MAX) allocate.memoryTypeIndex = MemoryType(d_.memory, needs.memoryTypeBits, 0);
        if (allocate.memoryTypeIndex == UINT32_MAX || d_.vkAllocateMemory(d_.device, &allocate, nullptr, &measureImageMemory_) != VK_SUCCESS) {
            measureImageMemory_ = VK_NULL_HANDLE;
            return false;
        }
        if (d_.vkBindImageMemory(d_.device, measureImage_, measureImageMemory_, 0) != VK_SUCCESS) return false;
        VkImageViewCreateInfo view{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
        view.image = measureImage_;
        view.viewType = VK_IMAGE_VIEW_TYPE_2D;
        view.format = format;
        view.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        if (d_.vkCreateImageView(d_.device, &view, nullptr, &measureView_) != VK_SUCCESS) { measureView_ = VK_NULL_HANDLE; return false; }
        // Every pixel is drawn, so the old content doesn't matter; the pass ends
        // ready for the copy, after the last frame's copy has read it.
        VkAttachmentDescription attachment{};
        attachment.format = format;
        attachment.samples = VK_SAMPLE_COUNT_1_BIT;
        attachment.loadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
        attachment.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
        attachment.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
        attachment.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
        attachment.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        attachment.finalLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
        VkAttachmentReference reference{0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
        VkSubpassDescription subpass{};
        subpass.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
        subpass.colorAttachmentCount = 1;
        subpass.pColorAttachments = &reference;
        VkSubpassDependency dependencies[2]{};
        dependencies[0].srcSubpass = VK_SUBPASS_EXTERNAL;
        dependencies[0].dstSubpass = 0;
        dependencies[0].srcStageMask = VK_PIPELINE_STAGE_TRANSFER_BIT;
        dependencies[0].dstStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
        dependencies[0].srcAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
        dependencies[0].dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
        dependencies[1].srcSubpass = 0;
        dependencies[1].dstSubpass = VK_SUBPASS_EXTERNAL;
        dependencies[1].srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
        dependencies[1].dstStageMask = VK_PIPELINE_STAGE_TRANSFER_BIT;
        dependencies[1].srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
        dependencies[1].dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
        VkRenderPassCreateInfo pass{VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO};
        pass.attachmentCount = 1;
        pass.pAttachments = &attachment;
        pass.subpassCount = 1;
        pass.pSubpasses = &subpass;
        pass.dependencyCount = 2;
        pass.pDependencies = dependencies;
        if (d_.vkCreateRenderPass(d_.device, &pass, nullptr, &measurePass_) != VK_SUCCESS) { measurePass_ = VK_NULL_HANDLE; return false; }
        VkFramebufferCreateInfo framebuffer{VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO};
        framebuffer.renderPass = measurePass_;
        framebuffer.attachmentCount = 1;
        framebuffer.pAttachments = &measureView_;
        framebuffer.width = static_cast<uint32_t>(core::kAblBins);
        framebuffer.height = 1;
        framebuffer.layers = 1;
        if (d_.vkCreateFramebuffer(d_.device, &framebuffer, nullptr, &measureFramebuffer_) != VK_SUCCESS) { measureFramebuffer_ = VK_NULL_HANDLE; return false; }
        // Three copies' room in one host-visible buffer, mapped for good.
        VkBufferCreateInfo buffer{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
        buffer.size = static_cast<VkDeviceSize>(kMeasureBytes) * kMeasureReads;
        buffer.usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT;
        buffer.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
        if (d_.vkCreateBuffer(d_.device, &buffer, nullptr, &measureBuffer_) != VK_SUCCESS) { measureBuffer_ = VK_NULL_HANDLE; return false; }
        d_.vkGetBufferMemoryRequirements(d_.device, measureBuffer_, &needs);
        allocate.allocationSize = needs.size;
        allocate.memoryTypeIndex = MemoryType(d_.memory, needs.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
        if (allocate.memoryTypeIndex == UINT32_MAX || d_.vkAllocateMemory(d_.device, &allocate, nullptr, &measureBufferMemory_) != VK_SUCCESS) {
            measureBufferMemory_ = VK_NULL_HANDLE;
            return false;
        }
        if (d_.vkBindBufferMemory(d_.device, measureBuffer_, measureBufferMemory_, 0) != VK_SUCCESS ||
            d_.vkMapMemory(d_.device, measureBufferMemory_, 0, VK_WHOLE_SIZE, 0, &measureData_) != VK_SUCCESS || !measureData_) {
            measureData_ = nullptr;
            return false;
        }
        // MakePipeline reports a failure as the engine's error; the guard is optional, so keep it quiet.
        const int32_t keepError = error;
        const bool keepUnsupported = errorUnsupported;
        const bool made = MakePipeline(kMotionMeasureSpirv, sizeof(kMotionMeasureSpirv), measurePass_, measurePipeline_);
        error = keepError;
        errorUnsupported = keepUnsupported;
        if (!made) { measurePipeline_ = VK_NULL_HANDLE; return false; }
        measureFailed_ = false;
        return true;
    }

    bool EnsureReadback() {
        if (readback_.buffer) return true;
        VkBufferCreateInfo buffer{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
        buffer.size = static_cast<VkDeviceSize>(width) * height * 4;
        buffer.usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT;
        buffer.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
        if (d_.vkCreateBuffer(d_.device, &buffer, nullptr, &readback_.buffer) != VK_SUCCESS) { readback_.buffer = VK_NULL_HANDLE; return false; }
        VkMemoryRequirements needs{};
        d_.vkGetBufferMemoryRequirements(d_.device, readback_.buffer, &needs);
        VkMemoryAllocateInfo allocate{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
        allocate.allocationSize = needs.size;
        allocate.memoryTypeIndex = MemoryType(d_.memory, needs.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
        if (allocate.memoryTypeIndex == UINT32_MAX || d_.vkAllocateMemory(d_.device, &allocate, nullptr, &readback_.memory) != VK_SUCCESS ||
            d_.vkBindBufferMemory(d_.device, readback_.buffer, readback_.memory, 0) != VK_SUCCESS) {
            d_.vkDestroyBuffer(d_.device, readback_.buffer, nullptr);
            if (readback_.memory) d_.vkFreeMemory(d_.device, readback_.memory, nullptr);
            readback_ = {};
            return false;
        }
        return true;
    }

    void Destroy() {
        VkDevice dev = d_.device;
        if (!dev) return;
        WaitIdle();
        if (pipeline_) d_.vkDestroyPipeline(dev, pipeline_, nullptr);
        if (pipelineLayout_) d_.vkDestroyPipelineLayout(dev, pipelineLayout_, nullptr);
        if (descriptorPool_) d_.vkDestroyDescriptorPool(dev, descriptorPool_, nullptr);
        if (setLayout_) d_.vkDestroyDescriptorSetLayout(dev, setLayout_, nullptr);
        if (sampler_) d_.vkDestroySampler(dev, sampler_, nullptr);
        for (auto f : framebuffers_) if (f) d_.vkDestroyFramebuffer(dev, f, nullptr);
        for (auto v : views_) if (v) d_.vkDestroyImageView(dev, v, nullptr);
        if (renderPass_) d_.vkDestroyRenderPass(dev, renderPass_, nullptr);
        for (auto& r : ring_) {
            if (r.view) d_.vkDestroyImageView(dev, r.view, nullptr);
            if (r.image) d_.vkDestroyImage(dev, r.image, nullptr);
            if (r.memory) d_.vkFreeMemory(dev, r.memory, nullptr);
        }
        if (measurePipeline_) d_.vkDestroyPipeline(dev, measurePipeline_, nullptr);
        if (measureFramebuffer_) d_.vkDestroyFramebuffer(dev, measureFramebuffer_, nullptr);
        if (measurePass_) d_.vkDestroyRenderPass(dev, measurePass_, nullptr);
        if (measureView_) d_.vkDestroyImageView(dev, measureView_, nullptr);
        if (measureImage_) d_.vkDestroyImage(dev, measureImage_, nullptr);
        if (measureImageMemory_) d_.vkFreeMemory(dev, measureImageMemory_, nullptr);
        if (measureBuffer_) d_.vkDestroyBuffer(dev, measureBuffer_, nullptr);
        if (measureBufferMemory_) {
            if (measureData_) d_.vkUnmapMemory(dev, measureBufferMemory_);
            d_.vkFreeMemory(dev, measureBufferMemory_, nullptr);
        }
        if (readback_.buffer) d_.vkDestroyBuffer(dev, readback_.buffer, nullptr);
        if (readback_.memory) d_.vkFreeMemory(dev, readback_.memory, nullptr);
        for (auto& c : ctx_) {
            if (c.fence) d_.vkDestroyFence(dev, c.fence, nullptr);
            if (c.acquired) d_.vkDestroySemaphore(dev, c.acquired, nullptr);
        }
        if (pool_) d_.vkDestroyCommandPool(dev, pool_, nullptr);   // Frees the command buffers too.
        for (auto s : renderDone_) if (s) d_.vkDestroySemaphore(dev, s, nullptr);
        renderDone_.clear();
    }

    Device& d_;
    Swapchain sc_;
    VkQueue queue_ = VK_NULL_HANDLE;
    bool graphics_ = false;
    bool canDraw_ = false;
    bool canCapture_ = false;
    std::vector<VkImage> images_;
    std::vector<VkSemaphore> renderDone_;
    VkCommandPool pool_ = VK_NULL_HANDLE;
    Context ctx_[kContexts];
    unsigned next_ = 0;
    VkFormat ringFormat_ = VK_FORMAT_UNDEFINED;
    RingImage ring_[3];
    std::vector<VkImageView> views_;
    std::vector<VkFramebuffer> framebuffers_;
    VkRenderPass renderPass_ = VK_NULL_HANDLE;
    VkSampler sampler_ = VK_NULL_HANDLE;
    VkDescriptorSetLayout setLayout_ = VK_NULL_HANDLE;
    VkPipelineLayout pipelineLayout_ = VK_NULL_HANDLE;
    VkDescriptorPool descriptorPool_ = VK_NULL_HANDLE;
    VkDescriptorSet sets_[3]{};
    VkPipeline pipeline_ = VK_NULL_HANDLE;
    Readback readback_;
    // Bright-scene guard measurement.
    static constexpr unsigned kMeasureReads = 3;
    static constexpr size_t kMeasureBytes = sizeof(float) * 2 * core::kAblBins;
    VkImage measureImage_ = VK_NULL_HANDLE;
    VkDeviceMemory measureImageMemory_ = VK_NULL_HANDLE;
    VkImageView measureView_ = VK_NULL_HANDLE;
    VkRenderPass measurePass_ = VK_NULL_HANDLE;
    VkFramebuffer measureFramebuffer_ = VK_NULL_HANDLE;
    VkPipeline measurePipeline_ = VK_NULL_HANDLE;
    VkBuffer measureBuffer_ = VK_NULL_HANDLE;
    VkDeviceMemory measureBufferMemory_ = VK_NULL_HANDLE;
    void* measureData_ = nullptr;
    bool measureFailed_ = false;
    unsigned measureNext_ = 0;
    uint64_t measureSerial_[kMeasureReads]{};
    uint64_t serial_ = 0;     // Recordings started.
    uint64_t finished_ = 0;   // Highest recording known to have finished on the GPU.
    // This frame.
    const VkPresentInfoKHR* info_ = nullptr;
    PFN_vkQueuePresentKHR present_ = nullptr;
    uint32_t current_ = 0;
    VkImageLayout layout_ = VK_IMAGE_LAYOUT_UNDEFINED;
    bool game_ = true;
    Context* rec_ = nullptr;
    const wchar_t* capture_ = nullptr;
};

Engine* g_engine = nullptr;
VkSwapchainKHR g_engineSwapchain = VK_NULL_HANDLE;
void* g_fixFailed = nullptr;   // The swap chain the fixes for HDR games can't be drawn in, until a setting changes.
uint32_t g_fixFailedSequence = 0;

void DestroyEngine() {
    delete g_engine;
    g_engine = nullptr;
}

// ---------------------------------------------------------------------------
// Hooks
// ---------------------------------------------------------------------------

constexpr int kSlots = 4;
struct Slots { void* target[kSlots]{}; void* original[kSlots]{}; };
Slots g_createSwapchainSlots, g_destroySwapchainSlots, g_destroyDeviceSlots, g_swapchainImagesSlots, g_acquireExclusiveSlots, g_releaseExclusiveSlots;

bool HookSlot(Slots& slots, void* target, void* const* detours) {
    if (!target || !g_hook) return false;
    for (int i = 0; i < kSlots; ++i) if (slots.target[i] == target) return true;
    for (int i = 0; i < kSlots; ++i) {
        if (slots.target[i]) continue;
        if (!g_hook(target, detours[i], &slots.original[i])) return false;
        slots.target[i] = target;
        return true;
    }
    return false;
}

HWND WindowOfSurface(VkSurfaceKHR surface) {
    for (const auto& s : g_surfaces) if (s.first == surface) return s.second;
    return nullptr;
}

// The game's window when the surface was made before Flatline arrived: the
// process's visible top-level window.
struct WindowSearch { DWORD pid; HWND found; };

BOOL CALLBACK FindGameWindow(HWND window, LPARAM param) {
    auto* f = reinterpret_cast<WindowSearch*>(param);
    DWORD pid = 0;
    GetWindowThreadProcessId(window, &pid);
    if (pid == f->pid && IsWindowVisible(window) && !GetWindow(window, GW_OWNER)) { f->found = window; return FALSE; }
    return TRUE;
}

HWND GuessWindow() {
    WindowSearch find{GetCurrentProcessId(), nullptr};
    EnumWindows(&FindGameWindow, reinterpret_cast<LPARAM>(&find));
    return find.found;
}

// For motion clarity. `info`: as the swap chain was made.
void NoteSwapchain(Device& device, HWND window, VkSwapchainKHR handle, const VkSwapchainCreateInfoKHR& info, std::vector<VkImage> images) {
    Swapchain s;
    s.handle = handle;
    s.device = &device;
    s.surface = info.surface;
    s.window = window;
    s.format = info.imageFormat;
    s.colorSpace = info.imageColorSpace;
    s.extent = info.imageExtent;
    s.presentMode = info.presentMode;
    s.usage = info.imageUsage;
    s.images = std::move(images);
    Lock lock;
    if (Swapchain* existing = FindSwapchain(handle)) *existing = std::move(s);
    else g_swapchains.push_back(std::move(s));
}

VkResult MakeSwapchain(PFN_vkCreateSwapchainKHR original, VkDevice device, const VkSwapchainCreateInfoKHR* info,
                       const VkAllocationCallbacks* allocator, VkSwapchainKHR* swapchain) {
    Device* d = nullptr;
    HWND window = nullptr;
    {
        Lock lock;
        d = FindDevice(device);
        if (info) window = WindowOfSurface(info->surface);
    }
    if (!d || !info) return original(device, info, allocator, swapchain);
    // SDR to HDR (2.21) makes its own. The game's swap chain is used up by a try that failed.
    const sdrhdr::vulkan::DeviceInfo made{device, d->physical, g_getDeviceProcAddr};
    bool spent = false;
    VkSurfaceCapabilitiesKHR caps{};
    if (!g_surfaceCapabilities || g_surfaceCapabilities(d->physical, info->surface, &caps) != VK_SUCCESS) caps = {};
    const VkImageUsageFlags copies = caps.supportedUsageFlags & VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
    if (sdrhdr::vulkan::CreateSwapchain(made, window ? window : GuessWindow(), original, *info, copies, allocator, swapchain, spent)) {
        VkSwapchainCreateInfoKHR real = *info;
        auto images = sdrhdr::vulkan::RealImages(*swapchain, real, copies);
        NoteSwapchain(*d, window ? window : GuessWindow(), *swapchain, real, std::move(images));
        return VK_SUCCESS;
    }
    VkSwapchainCreateInfoKHR game = *info;
    if (spent) game.oldSwapchain = VK_NULL_HANDLE;
    info = &game;
    const sdrhdr::OwnCalls own;   // A driver may make a DXGI swap chain in here, which is not the game's.
    // Ask for what motion clarity and the fixes for HDR games need: images that
    // can be copied and drawn on (harmless when they're off).
    VkSwapchainCreateInfoKHR wanted = *info;
    wanted.imageUsage |= caps.supportedUsageFlags & (VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT);
    VkResult r = nvsleep::vulkan::CreateSwapchain(original, device, wanted, allocator, swapchain);   // 2.22: one the NVIDIA driver can pace, where asked for.
    if (r != VK_SUCCESS) {
        game.oldSwapchain = wanted.oldSwapchain;
        wanted = game;
        r = nvsleep::vulkan::CreateSwapchain(original, device, wanted, allocator, swapchain);
    }
    if (r == VK_SUCCESS && swapchain) {
        uint32_t count = 0;
        d->vkGetSwapchainImagesKHR(device, *swapchain, &count, nullptr);
        std::vector<VkImage> images(count);
        if (!count || d->vkGetSwapchainImagesKHR(device, *swapchain, &count, images.data()) != VK_SUCCESS) images.clear();
        NoteSwapchain(*d, window, *swapchain, wanted, std::move(images));
        sdrhdr::vulkan::NoteSwapchain(made, window ? window : GuessWindow(), *swapchain, *info);
    }
    return r;
}

// 2.26: whole frames, where Hide tearing wants them (whole_frames.h). If that fails, the game's own way.
VkResult OnCreateSwapchain(PFN_vkCreateSwapchainKHR original, VkDevice device, const VkSwapchainCreateInfoKHR* info,
                           const VkAllocationCallbacks* allocator, VkSwapchainKHR* swapchain) {
    if (!info || !swapchain) return MakeSwapchain(original, device, info, allocator, swapchain);
    presentmode::Chains::Making making;
    presentmode::Chains::Plan(*info, whole::Wanted(), making);
    bool refused = false;
    VkResult r = MakeSwapchain(original, device, &making.info, allocator, swapchain);
    if (making.changed && r < 0 && r != VK_ERROR_DEVICE_LOST && r != VK_ERROR_SURFACE_LOST_KHR) {
        VkSwapchainCreateInfoKHR game = *info;
        game.oldSwapchain = VK_NULL_HANDLE;   // Used up by the try that failed.
        r = MakeSwapchain(original, device, &game, allocator, swapchain);
        refused = true;
    }
    if (r == VK_SUCCESS) {
        whole::VulkanChains().Made(*swapchain, making, refused);
        if (info->oldSwapchain) g_chainOver(info->oldSwapchain);
    }
    return r;
}

void ForgetSwapchain(VkSwapchainKHR handle) {
    whole::VulkanChains().Forget(handle);
    g_chainOver(handle);
    presenter::Forget(SwapchainKey(handle));
    Lock lock;
    if (g_engine && g_engine->Handle() == handle) { DestroyEngine(); g_engineSwapchain = VK_NULL_HANDLE; Reset(); }
    g_swapchains.erase(std::remove_if(g_swapchains.begin(), g_swapchains.end(), [&](const Swapchain& s) { return s.handle == handle; }), g_swapchains.end());
}

void ForgetDevice(VkDevice device) {
    gpufence::ForgetVulkan(device);
    std::vector<VkSwapchainKHR> left;   // Left behind by the game.
    {
        Lock lock;
        for (const Swapchain& s : g_swapchains) if (s.device && s.device->device == device) left.push_back(s.handle);
    }
    for (const VkSwapchainKHR s : left) presenter::Forget(SwapchainKey(s));
    vulkan::ForgetDevice(device);
    Lock lock;
    if (g_engine && g_engine->DeviceHandle() == device) { DestroyEngine(); g_engineSwapchain = VK_NULL_HANDLE; Reset(); }
    Device* d = FindDevice(device);
    g_swapchains.erase(std::remove_if(g_swapchains.begin(), g_swapchains.end(), [&](const Swapchain& s) { return s.device == d; }), g_swapchains.end());
    g_devices.erase(std::remove_if(g_devices.begin(), g_devices.end(), [&](const auto& p) { return p->device == device; }), g_devices.end());
}

template <int N>
VkResult VKAPI_CALL CreateSwapchainDetour(VkDevice device, const VkSwapchainCreateInfoKHR* info, const VkAllocationCallbacks* allocator, VkSwapchainKHR* swapchain) {
    return OnCreateSwapchain(reinterpret_cast<PFN_vkCreateSwapchainKHR>(g_createSwapchainSlots.original[N]), device, info, allocator, swapchain);
}

template <int N>
void VKAPI_CALL DestroySwapchainDetour(VkDevice device, VkSwapchainKHR swapchain, const VkAllocationCallbacks* allocator) {
    if (swapchain) { nvsleep::ForgetVulkan(swapchain); ForgetSwapchain(swapchain); sdrhdr::vulkan::ForgetSwapchain(swapchain); }
    reinterpret_cast<PFN_vkDestroySwapchainKHR>(g_destroySwapchainSlots.original[N])(device, swapchain, allocator);
}

template <int N>
VkResult VKAPI_CALL SwapchainImagesDetour(VkDevice device, VkSwapchainKHR swapchain, uint32_t* count, VkImage* images) {
    VkResult result = VK_SUCCESS;
    if (sdrhdr::vulkan::Images(swapchain, count, images, result)) return result;
    return reinterpret_cast<PFN_vkGetSwapchainImagesKHR>(g_swapchainImagesSlots.original[N])(device, swapchain, count, images);
}

template <int N>
void VKAPI_CALL DestroyDeviceDetour(VkDevice device, const VkAllocationCallbacks* allocator) {
    if (device) { ForgetDevice(device); sdrhdr::vulkan::ForgetDevice(device); nvsleep::vulkan::ForgetDevice(device); }
    reinterpret_cast<PFN_vkDestroyDevice>(g_destroyDeviceSlots.original[N])(device, allocator);
}

void NoteExclusive(VkSwapchainKHR swapchain, bool on) {
    Lock lock;
    if (Swapchain* s = FindSwapchain(swapchain)) s->exclusive = on;
}

template <int N>
VkResult VKAPI_CALL AcquireExclusiveDetour(VkDevice device, VkSwapchainKHR swapchain) {
    const VkResult r = reinterpret_cast<PFN_vkAcquireFullScreenExclusiveModeEXT>(g_acquireExclusiveSlots.original[N])(device, swapchain);
    if (r == VK_SUCCESS) NoteExclusive(swapchain, true);
    return r;
}

template <int N>
VkResult VKAPI_CALL ReleaseExclusiveDetour(VkDevice device, VkSwapchainKHR swapchain) {
    NoteExclusive(swapchain, false);
    return reinterpret_cast<PFN_vkReleaseFullScreenExclusiveModeEXT>(g_releaseExclusiveSlots.original[N])(device, swapchain);
}

#define FLATLINE_VK_DETOURS(name) {reinterpret_cast<void*>(&name<0>), reinterpret_cast<void*>(&name<1>), reinterpret_cast<void*>(&name<2>), reinterpret_cast<void*>(&name<3>)}
void* const kCreateSwapchainDetours[kSlots] FLATLINE_VK_DETOURS(CreateSwapchainDetour);
void* const kDestroySwapchainDetours[kSlots] FLATLINE_VK_DETOURS(DestroySwapchainDetour);
void* const kDestroyDeviceDetours[kSlots] FLATLINE_VK_DETOURS(DestroyDeviceDetour);
void* const kSwapchainImagesDetours[kSlots] FLATLINE_VK_DETOURS(SwapchainImagesDetour);
void* const kAcquireExclusiveDetours[kSlots] FLATLINE_VK_DETOURS(AcquireExclusiveDetour);
void* const kReleaseExclusiveDetours[kSlots] FLATLINE_VK_DETOURS(ReleaseExclusiveDetour);
#undef FLATLINE_VK_DETOURS

VkResult VKAPI_CALL CreateDeviceDetour(VkPhysicalDevice physical, const VkDeviceCreateInfo* info, const VkAllocationCallbacks* allocator, VkDevice* device) {
    // 2.22: with the extension NVIDIA pacing needs, where it was picked for this game.
    const auto* block = HostInfo().block;
    const bool nvidia = block && block->driverPacing == static_cast<int32_t>(core::DriverPacingRequest::On);
    const auto create = [&](const VkDeviceCreateInfo& with) { return nvsleep::vulkan::CreateDevice(g_loader, nvidia, g_createDevice, physical, &with, allocator, device); };
    // 2.24: and with those that hand motion clarity its frames, where that is on for this game.
    Sharing sharing;
    const VkResult r = Enabled() && info && device ? CreateSharingDevice(g_loader, physical, *info, create, sharing)
                                                   : nvsleep::vulkan::CreateDevice(g_loader, nvidia, g_createDevice, physical, info, allocator, device);
    Step(kVkStepCreateDevice);
    if (r != VK_SUCCESS || !device || !*device || !info || !g_getDeviceProcAddr) return r;
    auto d = std::make_unique<Device>();
    d->device = *device;
    d->physical = physical;
    d->sharing = sharing;
    bool complete = true;
#define FLATLINE_VK_LOAD(name) \
    d->name = reinterpret_cast<PFN_##name>(g_getDeviceProcAddr(d->device, #name)); \
    complete = complete && d->name != nullptr;
    FLATLINE_VK_DEVICE_FUNCTIONS(FLATLINE_VK_LOAD)
#undef FLATLINE_VK_LOAD
    d->complete = complete;
    if (!complete) return r;   // No swap chain extension: nothing to do here.
    Step(kVkStepDeviceComplete);
    if (g_memoryProperties) g_memoryProperties(physical, &d->memory);
    if (g_queueFamilies) {
        uint32_t count = 0;
        g_queueFamilies(physical, &count, nullptr);
        d->families.resize(count);
        if (count) g_queueFamilies(physical, &count, d->families.data());
        d->families.resize(count);
    }
    // The device's queues and their families (only queues the game asked for).
    for (uint32_t i = 0; i < info->queueCreateInfoCount; ++i) {
        const auto& q = info->pQueueCreateInfos[i];
        if (q.flags) continue;   // Protected queues come from vkGetDeviceQueue2.
        for (uint32_t index = 0; index < q.queueCount; ++index) {
            VkQueue queue = VK_NULL_HANDLE;
            d->vkGetDeviceQueue(d->device, q.queueFamilyIndex, index, &queue);
            if (queue) d->queues.push_back({queue, q.queueFamilyIndex});
        }
    }
    // The functions the game will call on this device.
    HookSlot(g_createSwapchainSlots, reinterpret_cast<void*>(g_getDeviceProcAddr(d->device, "vkCreateSwapchainKHR")), kCreateSwapchainDetours);
    HookSlot(g_destroySwapchainSlots, reinterpret_cast<void*>(g_getDeviceProcAddr(d->device, "vkDestroySwapchainKHR")), kDestroySwapchainDetours);
    HookSlot(g_destroyDeviceSlots, reinterpret_cast<void*>(g_getDeviceProcAddr(d->device, "vkDestroyDevice")), kDestroyDeviceDetours);
    HookSlot(g_swapchainImagesSlots, reinterpret_cast<void*>(d->vkGetSwapchainImagesKHR), kSwapchainImagesDetours);
    HookSlot(g_acquireExclusiveSlots, reinterpret_cast<void*>(g_getDeviceProcAddr(d->device, "vkAcquireFullScreenExclusiveModeEXT")), kAcquireExclusiveDetours);
    HookSlot(g_releaseExclusiveSlots, reinterpret_cast<void*>(g_getDeviceProcAddr(d->device, "vkReleaseFullScreenExclusiveModeEXT")), kReleaseExclusiveDetours);
    if (g_hookPresent) Step(g_hookPresent(reinterpret_cast<void*>(g_getDeviceProcAddr(d->device, "vkQueuePresentKHR"))) ? kVkStepPresentHooked : kVkStepPresentHookFailed);
    Lock lock;
    g_devices.push_back(std::move(d));
    return r;
}

VkResult VKAPI_CALL CreateSurfaceDetour(VkInstance instance, const VkWin32SurfaceCreateInfoKHR* info, const VkAllocationCallbacks* allocator, VkSurfaceKHR* surface) {
    const VkResult r = g_createSurface(instance, info, allocator, surface);
    if (r == VK_SUCCESS && surface && info) {
        Lock lock;
        g_surfaces.erase(std::remove_if(g_surfaces.begin(), g_surfaces.end(), [&](const auto& s) { return s.first == *surface; }), g_surfaces.end());
        g_surfaces.push_back({*surface, info->hwnd});
    }
    return r;
}

void VKAPI_CALL DestroySurfaceDetour(VkInstance instance, VkSurfaceKHR surface, const VkAllocationCallbacks* allocator) {
    {
        Lock lock;
        g_surfaces.erase(std::remove_if(g_surfaces.begin(), g_surfaces.end(), [&](const auto& s) { return s.first == surface; }), g_surfaces.end());
    }
    g_destroySurface(instance, surface, allocator);
}

} // namespace

bool Install(HMODULE loader, HookFn hook, HookPresentFn hookPresent, ChainOverFn chainOver) {
    if (!loader || !hook) return false;
    Step(kVkStepInstall);
    g_loader = loader;
    g_hook = hook;
    g_hookPresent = hookPresent;
    g_chainOver = chainOver;
    g_getDeviceProcAddr = reinterpret_cast<PFN_vkGetDeviceProcAddr>(GetProcAddress(loader, "vkGetDeviceProcAddr"));
    g_memoryProperties = reinterpret_cast<PFN_vkGetPhysicalDeviceMemoryProperties>(GetProcAddress(loader, "vkGetPhysicalDeviceMemoryProperties"));
    g_queueFamilies = reinterpret_cast<PFN_vkGetPhysicalDeviceQueueFamilyProperties>(GetProcAddress(loader, "vkGetPhysicalDeviceQueueFamilyProperties"));
    g_formatProperties = reinterpret_cast<PFN_vkGetPhysicalDeviceFormatProperties>(GetProcAddress(loader, "vkGetPhysicalDeviceFormatProperties"));
    g_surfaceCapabilities = reinterpret_cast<PFN_vkGetPhysicalDeviceSurfaceCapabilitiesKHR>(GetProcAddress(loader, "vkGetPhysicalDeviceSurfaceCapabilitiesKHR"));
    if (!g_getDeviceProcAddr || !g_memoryProperties || !g_queueFamilies || !g_formatProperties) return false;
    bool ok = true;
    if (!g_createDevice)
        ok = hook(reinterpret_cast<void*>(GetProcAddress(loader, "vkCreateDevice")), reinterpret_cast<void*>(&CreateDeviceDetour), reinterpret_cast<void**>(&g_createDevice)) && ok;
    if (ok && g_createDevice) Step(kVkStepCreateDeviceHooked);
    if (!g_createSurface) {
        if (void* target = reinterpret_cast<void*>(GetProcAddress(loader, "vkCreateWin32SurfaceKHR")))
            hook(target, reinterpret_cast<void*>(&CreateSurfaceDetour), reinterpret_cast<void**>(&g_createSurface));
    }
    if (!g_destroySurface) {
        if (void* target = reinterpret_cast<void*>(GetProcAddress(loader, "vkDestroySurfaceKHR")))
            hook(target, reinterpret_cast<void*>(&DestroySurfaceDetour), reinterpret_cast<void**>(&g_destroySurface));
    }
    return ok && g_createDevice != nullptr;
}

bool FindQueue(VkQueue queue, QueueInfo& info) {
    Lock lock;
    for (const auto& d : g_devices) {
        for (const auto& [handle, family] : d->queues) {
            if (handle != queue) continue;
            info.device = d->device;
            info.family = family;
            info.flags = family < d->families.size() ? d->families[family].queueFlags : 0;
            info.queueSubmit = d->vkQueueSubmit;
            info.createFence = d->vkCreateFence;
            info.destroyFence = d->vkDestroyFence;
            info.resetFences = d->vkResetFences;
            info.waitForFences = d->vkWaitForFences;
            return true;
        }
    }
    return false;
}

bool ShowMotion(VkQueue queue, const VkPresentInfoKHR* info, PFN_vkQueuePresentKHR present, VkResult& result) {
    if (!Enabled()) return false;
    const auto no = [](int32_t error) { NoteUnsupported(core::kMotionApiVulkan, error); return false; };
    if (!info || info->swapchainCount != 1 || !info->pSwapchains || !info->pImageIndices) return no(core::kMotionErrorQueue);
    GameDevice device;
    GameChain chain;
    bool known = false, shared = false, copies = false;
    {
        Lock lock;
        if (const Swapchain* s = FindSwapchain(info->pSwapchains[0]); s && s->device && s->device->complete) {
            known = true;
            const Device& d = *s->device;
            device = {g_loader, g_getDeviceProcAddr, d.device, d.physical, d.sharing, queue};
            for (const auto& [handle, family] : d.queues)
                if (handle == queue && family < d.families.size()) { device.family = family; device.flags = d.families[family].queueFlags; }
            chain = {s->handle, s->window, s->format, s->colorSpace, s->extent, s->images, s->exclusive};
            shared = s->presentMode == VK_PRESENT_MODE_SHARED_DEMAND_REFRESH_KHR || s->presentMode == VK_PRESENT_MODE_SHARED_CONTINUOUS_REFRESH_KHR;
            copies = (s->usage & VK_IMAGE_USAGE_TRANSFER_SRC_BIT) != 0;
        }
    }
    if (!known) return no(core::kMotionErrorLateLoad);   // Flatline arrived after the game made its device or swap chain.
    if (!device.flags || shared || chain.images.empty() || !copies) return no(core::kMotionErrorQueue);
    if (!chain.window) chain.window = GuessWindow();
    return ShowFrame(device, chain, *info, present, result);
}

bool Present(VkQueue queue, const VkPresentInfoKHR* info, PFN_vkQueuePresentKHR present, VkResult& result) {
    // The presenter draws the fixes for HDR games with its picture. While it
    // isn't running they go into the game's frame.
    if (ShowMotion(queue, info, present, result)) return true;
    if (!HdrFixWanted()) {
        WriteHdrFixState(core::kHdrFixOff);
        if (g_engine || g_engineSwapchain) {
            Lock lock;
            DestroyEngine();
            g_engineSwapchain = VK_NULL_HANDLE;
            Reset();
        }
        return false;
    }
    if (!info || info->swapchainCount != 1 || !info->pSwapchains || !info->pImageIndices) {
        WriteHdrFixState(core::kHdrFixUnsupported);
        return false;
    }
    const VkSwapchainKHR handle = info->pSwapchains[0];
    void* key = SwapchainKey(handle);
    if (g_engineSwapchain != handle) {
        Lock lock;
        DestroyEngine();
        g_engineSwapchain = handle;
    }
    const uint32_t sequence = HostInfo().block ? HostInfo().block->motionSequence : 0;
    if (g_fixFailed == key && g_fixFailedSequence == sequence) {
        if (g_engine) { Lock lock; DestroyEngine(); }
        return false;   // The state was written when it failed.
    }
    if (!g_engine) {
        Swapchain copy;
        Device* d = nullptr;
        {
            Lock lock;
            if (const Swapchain* s = FindSwapchain(handle)) { copy = *s; d = s->device; }
        }
        if (!d || !d->complete) {
            // Flatline arrived after the game made its device or swap chain.
            g_fixFailed = key;
            g_fixFailedSequence = sequence;
            WriteHdrFixState(core::kHdrFixLateLoad);
            return false;
        }
        if (!copy.window) copy.window = GuessWindow();
        auto engine = std::make_unique<Engine>(*d, copy);
        if (!engine->Init(queue)) {
            g_fixFailed = key;
            g_fixFailedSequence = sequence;
            WriteHdrFixState(engine->errorUnsupported ? core::kHdrFixUnsupported : core::kHdrFixFailed);
            return false;
        }
        Lock lock;
        g_engine = engine.release();
    }
    g_engine->SetCall(info, present);
    if (GradeFrame(*g_engine) != GradeResult::Presented) return false;
    result = g_engine->result;
    return true;
}

} // namespace flatline::motion::vulkan
