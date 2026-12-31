// FlatlinePacer.dll: SDR to HDR for Vulkan games (see sdr_hdr_vulkan.h). The idea of the stand-ins and of asking the game
// for a new swap chain is Phosphor's (its Vulkan layer, 0.55).

#include "pacer/sdr_hdr_vulkan.h"

#include <algorithm>
#include <atomic>
#include <cstring>
#include <memory>
#include <vector>

#include "core/hdr.h"
#include "pacer/motion_loop.h"
#include "pacer/motion_spirv.h"
#include "pacer/sdr_hdr_shared.h"

namespace flatline::sdrhdr::vulkan {
namespace {

namespace core = spikebuster::core;

constexpr VkSurfaceFormatKHR kScrgb{VK_FORMAT_R16G16B16A16_SFLOAT, VK_COLOR_SPACE_EXTENDED_SRGB_LINEAR_EXT};
constexpr VkFormat kAmountFormat = VK_FORMAT_R32_SFLOAT;

core::PacerBlock* Block() { return flatline::motion::HostInfo().block; }

// ---------------------------------------------------------------------------
// The instance: scRGB needs VK_EXT_swapchain_colorspace.
// ---------------------------------------------------------------------------

PFN_vkCreateInstance g_createInstance = nullptr;
PFN_vkEnumerateInstanceExtensionProperties g_instanceExtensions = nullptr;
PFN_vkGetPhysicalDeviceSurfaceFormatsKHR g_surfaceFormats = nullptr;
PFN_vkGetPhysicalDeviceSurfaceFormats2KHR g_surfaceFormats2 = nullptr;
PFN_vkGetPhysicalDeviceMemoryProperties g_memoryProperties = nullptr;
PFN_vkGetPhysicalDeviceFormatProperties g_formatProperties = nullptr;
std::atomic<bool> g_ready{false}, g_colorSpaces{false};
std::atomic<bool> g_added{false}, g_asksItself{false};   // Added by Flatline, so the game doesn't know of them; never hidden from a game that asks for them.

VkResult VKAPI_CALL CreateInstanceDetour(const VkInstanceCreateInfo* info, const VkAllocationCallbacks* allocator, VkInstance* instance) {
    if (OnHookThread()) return g_createInstance(info, allocator, instance);
    WaitForHooks(g_ready);
    const auto asks = [&](const char* name) {
        for (uint32_t i = 0; info && i < info->enabledExtensionCount; ++i) if (!std::strcmp(info->ppEnabledExtensionNames[i], name)) return true;
        return false;
    };
    const bool theirs = asks(VK_EXT_SWAPCHAIN_COLOR_SPACE_EXTENSION_NAME);
    if (theirs) g_asksItself = true;
    if (Wanted() && !theirs && asks(VK_KHR_SURFACE_EXTENSION_NAME) && g_instanceExtensions) {
        uint32_t count = 0;
        g_instanceExtensions(nullptr, &count, nullptr);
        std::vector<VkExtensionProperties> all(count);
        g_instanceExtensions(nullptr, &count, all.data());
        if (std::any_of(all.begin(), all.end(), [](const auto& e) { return !std::strcmp(e.extensionName, VK_EXT_SWAPCHAIN_COLOR_SPACE_EXTENSION_NAME); })) {
            std::vector<const char*> names(info->ppEnabledExtensionNames, info->ppEnabledExtensionNames + info->enabledExtensionCount);
            names.push_back(VK_EXT_SWAPCHAIN_COLOR_SPACE_EXTENSION_NAME);
            VkInstanceCreateInfo mine = *info;
            mine.enabledExtensionCount = static_cast<uint32_t>(names.size());
            mine.ppEnabledExtensionNames = names.data();
            if (g_createInstance(&mine, allocator, instance) == VK_SUCCESS) { g_colorSpaces = g_added = true; return VK_SUCCESS; }
        }
    }
    const VkResult r = g_createInstance(info, allocator, instance);
    if (r == VK_SUCCESS && theirs) g_colorSpaces = true;
    return r;
}

// Vulkan's two-call lists, from one that is complete.
template <class T, class Copy>
VkResult GiveList(const std::vector<T>& from, uint32_t* count, T* out, Copy copy) {
    if (!out) { *count = static_cast<uint32_t>(from.size()); return VK_SUCCESS; }
    const uint32_t n = std::min(*count, static_cast<uint32_t>(from.size()));
    for (uint32_t i = 0; i < n; ++i) copy(out[i], from[i]);
    *count = n;
    return n < from.size() ? VK_INCOMPLETE : VK_SUCCESS;
}

VkResult VKAPI_CALL SurfaceFormatsDetour(VkPhysicalDevice physical, VkSurfaceKHR surface, uint32_t* count, VkSurfaceFormatKHR* formats) {
    if (!g_added || g_asksItself || !count) return g_surfaceFormats(physical, surface, count, formats);
    uint32_t n = 0;
    VkResult r = g_surfaceFormats(physical, surface, &n, nullptr);
    if (r != VK_SUCCESS) return r;
    std::vector<VkSurfaceFormatKHR> all(n);
    r = g_surfaceFormats(physical, surface, &n, all.data());
    if (r < 0) return r;
    all.resize(n);
    std::erase_if(all, [](const auto& f) { return f.colorSpace != VK_COLOR_SPACE_SRGB_NONLINEAR_KHR; });
    return GiveList(all, count, formats, [](auto& to, const auto& from) { to = from; });
}

VkResult VKAPI_CALL SurfaceFormats2Detour(VkPhysicalDevice physical, const VkPhysicalDeviceSurfaceInfo2KHR* info, uint32_t* count, VkSurfaceFormat2KHR* formats) {
    if (!g_added || g_asksItself || !count) return g_surfaceFormats2(physical, info, count, formats);
    uint32_t n = 0;
    VkResult r = g_surfaceFormats2(physical, info, &n, nullptr);
    if (r != VK_SUCCESS) return r;
    std::vector<VkSurfaceFormat2KHR> all(n, VkSurfaceFormat2KHR{VK_STRUCTURE_TYPE_SURFACE_FORMAT_2_KHR});
    r = g_surfaceFormats2(physical, info, &n, all.data());
    if (r < 0) return r;
    all.resize(n);
    std::erase_if(all, [](const auto& f) { return f.surfaceFormat.colorSpace != VK_COLOR_SPACE_SRGB_NONLINEAR_KHR; });
    return GiveList(all, count, formats, [](auto& to, const auto& from) { to.surfaceFormat = from.surfaceFormat; });
}

// ---------------------------------------------------------------------------
// Devices and swap chains
// ---------------------------------------------------------------------------

#define FLATLINE_VK_FUNCTIONS(X) \
    X(vkQueueSubmit) X(vkGetSwapchainImagesKHR) X(vkDestroySwapchainKHR) X(vkCreateCommandPool) X(vkDestroyCommandPool) \
    X(vkAllocateCommandBuffers) X(vkBeginCommandBuffer) X(vkEndCommandBuffer) X(vkCreateFence) X(vkDestroyFence) \
    X(vkWaitForFences) X(vkResetFences) X(vkCreateSemaphore) X(vkDestroySemaphore) X(vkCreateImage) X(vkDestroyImage) \
    X(vkGetImageMemoryRequirements) X(vkAllocateMemory) X(vkFreeMemory) X(vkBindImageMemory) X(vkCreateImageView) X(vkDestroyImageView) \
    X(vkCreateSampler) X(vkDestroySampler) X(vkCreateDescriptorSetLayout) X(vkDestroyDescriptorSetLayout) X(vkCreateDescriptorPool) \
    X(vkDestroyDescriptorPool) X(vkAllocateDescriptorSets) X(vkUpdateDescriptorSets) X(vkCreatePipelineLayout) X(vkDestroyPipelineLayout) \
    X(vkCreateShaderModule) X(vkDestroyShaderModule) X(vkCreateGraphicsPipelines) X(vkDestroyPipeline) X(vkCreateRenderPass) \
    X(vkDestroyRenderPass) X(vkCreateFramebuffer) X(vkDestroyFramebuffer) X(vkCmdPipelineBarrier) X(vkCmdBeginRenderPass) \
    X(vkCmdEndRenderPass) X(vkCmdBindPipeline) X(vkCmdBindDescriptorSets) X(vkCmdPushConstants) X(vkCmdDraw) X(vkCmdSetViewport) X(vkCmdSetScissor)

struct Functions {
#define FLATLINE_VK_MEMBER(name) PFN_##name name = nullptr;
    FLATLINE_VK_FUNCTIONS(FLATLINE_VK_MEMBER)
#undef FLATLINE_VK_MEMBER
    bool Load(PFN_vkGetDeviceProcAddr get, VkDevice device) {
        bool all = true;
#define FLATLINE_VK_LOAD(name) name = reinterpret_cast<PFN_##name>(get(device, #name)); all = all && name;
        FLATLINE_VK_FUNCTIONS(FLATLINE_VK_LOAD)
#undef FLATLINE_VK_LOAD
        return all;
    }
};

// The swap chain formats SDR to HDR takes: 8-bit, and 10-bit pictures that are SDR all the same. `plain`: read without a curve.
bool SdrFormat(VkFormat format, VkFormat& plain) {
    switch (format) {
    case VK_FORMAT_B8G8R8A8_UNORM: case VK_FORMAT_B8G8R8A8_SRGB: plain = VK_FORMAT_B8G8R8A8_UNORM; return true;
    case VK_FORMAT_R8G8B8A8_UNORM: case VK_FORMAT_R8G8B8A8_SRGB: plain = VK_FORMAT_R8G8B8A8_UNORM; return true;
    case VK_FORMAT_A8B8G8R8_UNORM_PACK32: case VK_FORMAT_A8B8G8R8_SRGB_PACK32: plain = VK_FORMAT_A8B8G8R8_UNORM_PACK32; return true;
    case VK_FORMAT_A2B10G10R10_UNORM_PACK32: case VK_FORMAT_A2R10G10B10_UNORM_PACK32: plain = format; return true;
    default: return false;
    }
}

struct Picture {
    VkImage image = VK_NULL_HANDLE;
    VkDeviceMemory memory = VK_NULL_HANDLE;
    VkImageView view = VK_NULL_HANDLE;
};

// A swap chain made HDR, with everything its frames are drawn with.
class Chain {
public:
    Chain(const DeviceInfo& device, const Functions& functions, VkExtent2D extent) : device_(device.device), physical_(device.physical), fn_(functions), extent_(extent) {}
    Chain(const Chain&) = delete;
    Chain& operator=(const Chain&) = delete;
    ~Chain() {   // Nothing of it is in use any more.
        for (Image& i : images_) {
            Free(i.standIn);
            if (i.framebuffer) fn_.vkDestroyFramebuffer(device_, i.framebuffer, nullptr);
            if (i.view) fn_.vkDestroyImageView(device_, i.view, nullptr);
            if (i.fence) fn_.vkDestroyFence(device_, i.fence, nullptr);
            if (i.drawn) fn_.vkDestroySemaphore(device_, i.drawn, nullptr);
        }
        for (Amount& a : amounts_) {
            Free(a.picture);
            if (a.framebuffer) fn_.vkDestroyFramebuffer(device_, a.framebuffer, nullptr);
        }
        if (pool_) fn_.vkDestroyCommandPool(device_, pool_, nullptr);
        if (descriptors_) fn_.vkDestroyDescriptorPool(device_, descriptors_, nullptr);
        for (VkPipeline p : {scene_, expand_}) if (p) fn_.vkDestroyPipeline(device_, p, nullptr);
        for (VkRenderPass p : {scenePass_, expandPass_}) if (p) fn_.vkDestroyRenderPass(device_, p, nullptr);
        if (layout_) fn_.vkDestroyPipelineLayout(device_, layout_, nullptr);
        if (setLayout_) fn_.vkDestroyDescriptorSetLayout(device_, setLayout_, nullptr);
        if (sampler_) fn_.vkDestroySampler(device_, sampler_, nullptr);
    }

    bool Init(VkSwapchainKHR swapchain, const VkSwapchainCreateInfoKHR& game, VkFormat plain, VkFormat real, bool encoded) {
        encoded_ = encoded;
        uint32_t count = 0;
        if (fn_.vkGetSwapchainImagesKHR(device_, swapchain, &count, nullptr) != VK_SUCCESS || !count) return false;
        std::vector<VkImage> reals(count);
        if (fn_.vkGetSwapchainImagesKHR(device_, swapchain, &count, reals.data()) != VK_SUCCESS) return false;
        images_.resize(count);
        VkSamplerCreateInfo sampler{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
        sampler.addressModeU = sampler.addressModeV = sampler.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        const VkDescriptorSetLayoutBinding binding{0, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr};
        VkDescriptorSetLayoutCreateInfo set{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
        set.bindingCount = 1; set.pBindings = &binding;
        const VkDescriptorPoolSize size{VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, count + 2};
        VkDescriptorPoolCreateInfo pool{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
        pool.maxSets = count + 2; pool.poolSizeCount = 1; pool.pPoolSizes = &size;
        if (fn_.vkCreateSampler(device_, &sampler, nullptr, &sampler_) != VK_SUCCESS ||
            fn_.vkCreateDescriptorSetLayout(device_, &set, nullptr, &setLayout_) != VK_SUCCESS ||
            fn_.vkCreateDescriptorPool(device_, &pool, nullptr, &descriptors_) != VK_SUCCESS) return false;
        const VkDescriptorSetLayout layouts[2]{setLayout_, setLayout_};
        const VkPushConstantRange range{VK_SHADER_STAGE_FRAGMENT_BIT, 0, kPushBytes};
        VkPipelineLayoutCreateInfo layout{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
        layout.setLayoutCount = 2; layout.pSetLayouts = layouts; layout.pushConstantRangeCount = 1; layout.pPushConstantRanges = &range;
        if (fn_.vkCreatePipelineLayout(device_, &layout, nullptr, &layout_) != VK_SUCCESS) return false;
        if (!(scenePass_ = Pass(kAmountFormat, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL)) || !(expandPass_ = Pass(real, VK_IMAGE_LAYOUT_PRESENT_SRC_KHR))) return false;
        if (!(scene_ = Pipeline(scenePass_, flatline::motion::kSdrHdrSceneSpirv, sizeof(flatline::motion::kSdrHdrSceneSpirv))) ||
            !(expand_ = Pipeline(expandPass_, flatline::motion::kSdrHdrExpandSpirv, sizeof(flatline::motion::kSdrHdrExpandSpirv)))) return false;

        VkImageCreateInfo one{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
        one.imageType = VK_IMAGE_TYPE_2D; one.format = kAmountFormat; one.extent = {1, 1, 1}; one.mipLevels = one.arrayLayers = 1;
        one.samples = VK_SAMPLE_COUNT_1_BIT; one.usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
        for (Amount& a : amounts_)
            if (!Make(one, kAmountFormat, a.picture) || !(a.framebuffer = Framebuffer(scenePass_, a.picture.view, {1, 1})) || !(a.set = Set(a.picture.view))) return false;

        // As the game asked for its swap chain's images, plus reading them. Always mutable: an sRGB one is read as it is.
        VkImageCreateInfo stand = one;
        stand.flags = VK_IMAGE_CREATE_MUTABLE_FORMAT_BIT;
        if (game.flags & VK_SWAPCHAIN_CREATE_MUTABLE_FORMAT_BIT_KHR) stand.flags |= VK_IMAGE_CREATE_EXTENDED_USAGE_BIT;
        stand.format = game.imageFormat;
        stand.extent = {extent_.width, extent_.height, 1};
        stand.usage = game.imageUsage | VK_IMAGE_USAGE_SAMPLED_BIT;
        stand.sharingMode = game.imageSharingMode;
        stand.queueFamilyIndexCount = game.queueFamilyIndexCount;
        stand.pQueueFamilyIndices = game.pQueueFamilyIndices;
        VkSemaphoreCreateInfo semaphore{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
        VkFenceCreateInfo fence{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
        fence.flags = VK_FENCE_CREATE_SIGNALED_BIT;
        for (uint32_t i = 0; i < count; ++i) {
            Image& image = images_[i];
            if (!Make(stand, plain, image.standIn) || !(image.view = View(reals[i], real)) || !(image.framebuffer = Framebuffer(expandPass_, image.view, extent_)) ||
                !(image.set = Set(image.standIn.view)) || fn_.vkCreateSemaphore(device_, &semaphore, nullptr, &image.drawn) != VK_SUCCESS ||
                fn_.vkCreateFence(device_, &fence, nullptr, &image.fence) != VK_SUCCESS) return false;
        }
        return true;
    }

    // The swap chain is gone: its big pictures go as soon as the last frame is drawn. The rest is small and can wait.
    void DropPictures() {
        for (Image& i : images_)
            if (i.fence && fn_.vkWaitForFences(device_, 1, &i.fence, VK_TRUE, 0) == VK_SUCCESS) { Free(i.standIn); i.standIn = {}; }
    }

    const auto& Images() const { return images_; }
    VkSemaphore Drawn(uint32_t index) const { return images_[index].drawn; }

    // Records and submits: waits for `waits`, signals Drawn(index).
    bool Draw(VkQueue queue, uint32_t family, uint32_t index, const VkSemaphore* waits, uint32_t waitCount) {
        if (index >= images_.size() || (!pool_ && !MakePool(family)) || family != family_ || !images_[index].commands) return false;
        Image& image = images_[index];
        if (fn_.vkWaitForFences(device_, 1, &image.fence, VK_TRUE, 1'000'000'000) != VK_SUCCESS) return false;
        VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
        begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
        const VkCommandBuffer c = image.commands;
        if (fn_.vkBeginCommandBuffer(c, &begin) != VK_SUCCESS) return false;
        const Amount &now = amounts_[turn_], &before = amounts_[turn_ ^ 1];
        // The stand-in as the game left it for its present; on the first frame, the amount "before" holds nothing yet.
        VkImageMemoryBarrier barriers[2]{Barrier(image.standIn.image, VK_IMAGE_LAYOUT_PRESENT_SRC_KHR, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL),
                                         Barrier(before.picture.image, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL)};
        fn_.vkCmdPipelineBarrier(c, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0, 0, nullptr, 0, nullptr, first_ ? 2 : 1, barriers);
        Constants push = ConstantsNow(extent_.width, extent_.height, first_);
        push.unused[0] = encoded_ ? 1.0f : 0.0f;
        fn_.vkCmdPushConstants(c, layout_, VK_SHADER_STAGE_FRAGMENT_BIT, 0, kPushBytes, &push);
        Fill(c, scenePass_, scene_, now.framebuffer, {1, 1}, image.set, before.set);
        Fill(c, expandPass_, expand_, image.framebuffer, extent_, image.set, now.set);
        std::swap(barriers[0].oldLayout, barriers[0].newLayout);
        std::swap(barriers[0].srcAccessMask, barriers[0].dstAccessMask);
        fn_.vkCmdPipelineBarrier(c, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, 0, 0, nullptr, 0, nullptr, 1, barriers);
        if (fn_.vkEndCommandBuffer(c) != VK_SUCCESS) return false;
        const std::vector<VkPipelineStageFlags> stages(waitCount, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT);
        VkSubmitInfo submit{VK_STRUCTURE_TYPE_SUBMIT_INFO};
        submit.waitSemaphoreCount = waitCount; submit.pWaitSemaphores = waits; submit.pWaitDstStageMask = stages.data();
        submit.commandBufferCount = 1; submit.pCommandBuffers = &c;
        submit.signalSemaphoreCount = 1; submit.pSignalSemaphores = &image.drawn;
        fn_.vkResetFences(device_, 1, &image.fence);
        if (fn_.vkQueueSubmit(queue, 1, &submit, image.fence) != VK_SUCCESS) return false;
        turn_ ^= 1;
        first_ = false;
        return true;
    }

private:
    struct Image {
        Picture standIn;
        VkImageView view = VK_NULL_HANDLE;   // Of the swap chain's own.
        VkFramebuffer framebuffer = VK_NULL_HANDLE;
        VkDescriptorSet set = VK_NULL_HANDLE;
        VkCommandBuffer commands = VK_NULL_HANDLE;
        VkFence fence = VK_NULL_HANDLE;
        VkSemaphore drawn = VK_NULL_HANDLE;
    };
    struct Amount { Picture picture; VkFramebuffer framebuffer = VK_NULL_HANDLE; VkDescriptorSet set = VK_NULL_HANDLE; };
    static constexpr uint32_t kPushBytes = 10 * sizeof(float);

    static VkImageMemoryBarrier Barrier(VkImage image, VkImageLayout from, VkImageLayout to) {
        VkImageMemoryBarrier b{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
        b.dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
        b.oldLayout = from; b.newLayout = to;
        b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        b.image = image;
        b.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        return b;
    }

    void Fill(VkCommandBuffer c, VkRenderPass pass, VkPipeline pipeline, VkFramebuffer into, VkExtent2D extent, VkDescriptorSet game, VkDescriptorSet amount) {
        VkRenderPassBeginInfo begin{VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};
        begin.renderPass = pass; begin.framebuffer = into; begin.renderArea.extent = extent;
        fn_.vkCmdBeginRenderPass(c, &begin, VK_SUBPASS_CONTENTS_INLINE);
        fn_.vkCmdBindPipeline(c, VK_PIPELINE_BIND_POINT_GRAPHICS, pipeline);
        const VkDescriptorSet sets[2]{game, amount};
        fn_.vkCmdBindDescriptorSets(c, VK_PIPELINE_BIND_POINT_GRAPHICS, layout_, 0, 2, sets, 0, nullptr);
        const VkViewport viewport{0, 0, static_cast<float>(extent.width), static_cast<float>(extent.height), 0, 1};
        const VkRect2D scissor{{0, 0}, extent};
        fn_.vkCmdSetViewport(c, 0, 1, &viewport);
        fn_.vkCmdSetScissor(c, 0, 1, &scissor);
        fn_.vkCmdDraw(c, 3, 1, 0, 0);
        fn_.vkCmdEndRenderPass(c);
    }

    void Free(Picture& p) {
        if (p.view) fn_.vkDestroyImageView(device_, p.view, nullptr);
        if (p.image) fn_.vkDestroyImage(device_, p.image, nullptr);
        if (p.memory) fn_.vkFreeMemory(device_, p.memory, nullptr);
    }

    bool Make(const VkImageCreateInfo& info, VkFormat viewed, Picture& p) {
        if (fn_.vkCreateImage(device_, &info, nullptr, &p.image) != VK_SUCCESS) return false;
        VkMemoryRequirements need{};
        fn_.vkGetImageMemoryRequirements(device_, p.image, &need);
        VkPhysicalDeviceMemoryProperties memory{};
        g_memoryProperties(physical_, &memory);
        VkMemoryAllocateInfo allocate{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
        allocate.allocationSize = need.size;
        allocate.memoryTypeIndex = UINT32_MAX;
        for (uint32_t i = memory.memoryTypeCount; i-- > 0;)
            if ((need.memoryTypeBits >> i & 1) && (memory.memoryTypes[i].propertyFlags & VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT)) allocate.memoryTypeIndex = i;
        return allocate.memoryTypeIndex != UINT32_MAX && fn_.vkAllocateMemory(device_, &allocate, nullptr, &p.memory) == VK_SUCCESS &&
               fn_.vkBindImageMemory(device_, p.image, p.memory, 0) == VK_SUCCESS && (p.view = View(p.image, viewed));
    }

    // Everything below: null when Vulkan refuses.
    VkImageView View(VkImage image, VkFormat format) {
        VkImageViewCreateInfo info{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
        info.image = image; info.viewType = VK_IMAGE_VIEW_TYPE_2D; info.format = format;
        info.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        VkImageView view = VK_NULL_HANDLE;
        return fn_.vkCreateImageView(device_, &info, nullptr, &view) == VK_SUCCESS ? view : VK_NULL_HANDLE;
    }

    VkFramebuffer Framebuffer(VkRenderPass pass, VkImageView view, VkExtent2D extent) {
        VkFramebufferCreateInfo info{VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO};
        info.renderPass = pass; info.attachmentCount = 1; info.pAttachments = &view; info.width = extent.width; info.height = extent.height; info.layers = 1;
        VkFramebuffer framebuffer = VK_NULL_HANDLE;
        return fn_.vkCreateFramebuffer(device_, &info, nullptr, &framebuffer) == VK_SUCCESS ? framebuffer : VK_NULL_HANDLE;
    }

    VkDescriptorSet Set(VkImageView view) {
        VkDescriptorSetAllocateInfo info{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
        info.descriptorPool = descriptors_; info.descriptorSetCount = 1; info.pSetLayouts = &setLayout_;
        VkDescriptorSet set = VK_NULL_HANDLE;
        if (fn_.vkAllocateDescriptorSets(device_, &info, &set) != VK_SUCCESS) return VK_NULL_HANDLE;
        const VkDescriptorImageInfo image{sampler_, view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
        VkWriteDescriptorSet write{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
        write.dstSet = set; write.descriptorCount = 1; write.descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER; write.pImageInfo = &image;
        fn_.vkUpdateDescriptorSets(device_, 1, &write, 0, nullptr);
        return set;
    }

    VkRenderPass Pass(VkFormat format, VkImageLayout last) {
        VkAttachmentDescription attachment{};
        attachment.format = format; attachment.samples = VK_SAMPLE_COUNT_1_BIT;
        attachment.loadOp = attachment.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
        attachment.storeOp = VK_ATTACHMENT_STORE_OP_STORE; attachment.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
        attachment.finalLayout = last;
        const VkAttachmentReference color{0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
        VkSubpassDescription subpass{};
        subpass.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS; subpass.colorAttachmentCount = 1; subpass.pColorAttachments = &color;
        const VkPipelineStageFlags both = VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
        const VkSubpassDependency around[2]{
            {VK_SUBPASS_EXTERNAL, 0, both, both, VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, 0},
            {0, VK_SUBPASS_EXTERNAL, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, both, VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT, 0}};
        VkRenderPassCreateInfo info{VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO};
        info.attachmentCount = 1; info.pAttachments = &attachment; info.subpassCount = 1; info.pSubpasses = &subpass; info.dependencyCount = 2; info.pDependencies = around;
        VkRenderPass pass = VK_NULL_HANDLE;
        return fn_.vkCreateRenderPass(device_, &info, nullptr, &pass) == VK_SUCCESS ? pass : VK_NULL_HANDLE;
    }

    VkPipeline Pipeline(VkRenderPass pass, const uint32_t* fragment, size_t bytes) {
        VkShaderModule modules[2]{};
        const auto load = [&](const uint32_t* code, size_t size, VkShaderModule& module) {
            VkShaderModuleCreateInfo info{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
            info.codeSize = size; info.pCode = code;
            return fn_.vkCreateShaderModule(device_, &info, nullptr, &module) == VK_SUCCESS;
        };
        VkPipeline pipeline = VK_NULL_HANDLE;
        if (load(flatline::motion::kMotionVertSpirv, sizeof(flatline::motion::kMotionVertSpirv), modules[0]) && load(fragment, bytes, modules[1])) {
            VkPipelineShaderStageCreateInfo stages[2]{{VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO}, {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO}};
            stages[0].stage = VK_SHADER_STAGE_VERTEX_BIT; stages[0].module = modules[0]; stages[0].pName = "main";
            stages[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT; stages[1].module = modules[1]; stages[1].pName = "main";
            VkPipelineVertexInputStateCreateInfo input{VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
            VkPipelineInputAssemblyStateCreateInfo assembly{VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO};
            assembly.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
            VkPipelineViewportStateCreateInfo viewport{VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO};
            viewport.viewportCount = viewport.scissorCount = 1;
            VkPipelineRasterizationStateCreateInfo raster{VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO};
            raster.lineWidth = 1;
            VkPipelineMultisampleStateCreateInfo samples{VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO};
            samples.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
            VkPipelineColorBlendAttachmentState channel{};
            channel.colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT | VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;
            VkPipelineColorBlendStateCreateInfo blend{VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO};
            blend.attachmentCount = 1; blend.pAttachments = &channel;
            const VkDynamicState changes[2]{VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
            VkPipelineDynamicStateCreateInfo dynamic{VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO};
            dynamic.dynamicStateCount = 2; dynamic.pDynamicStates = changes;
            VkGraphicsPipelineCreateInfo info{VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO};
            info.stageCount = 2; info.pStages = stages; info.pVertexInputState = &input; info.pInputAssemblyState = &assembly; info.pViewportState = &viewport;
            info.pRasterizationState = &raster; info.pMultisampleState = &samples; info.pColorBlendState = &blend; info.pDynamicState = &dynamic;
            info.layout = layout_; info.renderPass = pass;
            if (fn_.vkCreateGraphicsPipelines(device_, VK_NULL_HANDLE, 1, &info, nullptr, &pipeline) != VK_SUCCESS) pipeline = VK_NULL_HANDLE;
        }
        for (VkShaderModule m : modules) if (m) fn_.vkDestroyShaderModule(device_, m, nullptr);
        return pipeline;
    }

    // The family of the queue the game presents on, known at its first present.
    bool MakePool(uint32_t family) {
        VkCommandPoolCreateInfo info{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
        info.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT; info.queueFamilyIndex = family;
        if (fn_.vkCreateCommandPool(device_, &info, nullptr, &pool_) != VK_SUCCESS) return false;
        family_ = family;
        std::vector<VkCommandBuffer> buffers(images_.size());
        VkCommandBufferAllocateInfo allocate{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
        allocate.commandPool = pool_; allocate.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY; allocate.commandBufferCount = static_cast<uint32_t>(buffers.size());
        if (fn_.vkAllocateCommandBuffers(device_, &allocate, buffers.data()) != VK_SUCCESS) return false;
        for (size_t i = 0; i < buffers.size(); ++i) images_[i].commands = buffers[i];
        return true;
    }

    VkDevice device_;
    VkPhysicalDevice physical_;
    Functions fn_;
    VkExtent2D extent_;
    std::vector<Image> images_;
    Amount amounts_[2];   // The bright-scene amount, this frame's and the one before.
    VkSampler sampler_ = VK_NULL_HANDLE;
    VkDescriptorSetLayout setLayout_ = VK_NULL_HANDLE;
    VkDescriptorPool descriptors_ = VK_NULL_HANDLE;
    VkPipelineLayout layout_ = VK_NULL_HANDLE;
    VkRenderPass scenePass_ = VK_NULL_HANDLE, expandPass_ = VK_NULL_HANDLE;
    VkPipeline scene_ = VK_NULL_HANDLE, expand_ = VK_NULL_HANDLE;
    VkCommandPool pool_ = VK_NULL_HANDLE;
    uint32_t family_ = 0;
    int turn_ = 0;
    bool first_ = true, encoded_ = false;
};

// Every swap chain the game made since Flatline came.
struct Known {
    VkSwapchainKHR handle = VK_NULL_HANDLE;
    VkDevice device = VK_NULL_HANDLE;
    VkPhysicalDevice physical = VK_NULL_HANDLE;
    VkSurfaceKHR surface = VK_NULL_HANDLE;
    HWND window = nullptr;
    VkFormat format = VK_FORMAT_UNDEFINED;
    VkColorSpaceKHR colorSpace = VK_COLOR_SPACE_SRGB_NONLINEAR_KHR;
    bool possible = false;
    std::shared_ptr<Chain> chain;   // Made HDR.
};

SRWLOCK g_lock = SRWLOCK_INIT;
struct Lock {
    Lock() { AcquireSRWLockExclusive(&g_lock); }
    ~Lock() { ReleaseSRWLockExclusive(&g_lock); }
    Lock(const Lock&) = delete;
    Lock& operator=(const Lock&) = delete;
};
std::vector<Known> g_known;
// Of swap chains that went. The last present may still wait on their semaphores: freed seconds later, or with the device.
struct Retired { VkDevice device; ULONGLONG at; std::shared_ptr<Chain> chain; };
std::vector<Retired> g_retired;
constexpr int kGiveUp = 3;
int g_failures = 0;           // In a row: drawing, or the driver. A window that is just being resized can fail once. After three the game stays SDR.
int g_asked = 0;              // Times the game was asked for a new swap chain. At most three: not every game listens.
ULONGLONG g_askAt = 0;
bool g_politely = false;      // Asked once already, the way a game may ignore.
bool g_ask = false;           // This present should.

bool Find(VkSwapchainKHR handle, Known& known) {
    Lock lock;
    for (const Known& k : g_known) if (k.handle == handle) { known = k; return true; }
    return false;
}

bool Renderable(VkPhysicalDevice physical, VkFormat format) {
    VkFormatProperties p{};
    if (g_formatProperties) g_formatProperties(physical, format, &p);
    return (p.optimalTilingFeatures & VK_FORMAT_FEATURE_COLOR_ATTACHMENT_BIT) != 0;
}

bool Possible(const DeviceInfo& device, const VkSwapchainCreateInfoKHR& info) {
    VkFormat plain{};
    return g_memoryProperties && SdrFormat(info.imageFormat, plain) && info.imageColorSpace == VK_COLOR_SPACE_SRGB_NONLINEAR_KHR && info.imageArrayLayers == 1 &&
           !(info.flags & ~static_cast<VkSwapchainCreateFlagsKHR>(VK_SWAPCHAIN_CREATE_MUTABLE_FORMAT_BIT_KHR)) &&
           info.presentMode != VK_PRESENT_MODE_SHARED_DEMAND_REFRESH_KHR && info.presentMode != VK_PRESENT_MODE_SHARED_CONTINUOUS_REFRESH_KHR &&
           Renderable(device.physical, kScrgb.format);
}

// Drivers list scRGB while the display is in HDR, some always.
bool Offered(VkPhysicalDevice physical, VkSurfaceKHR surface) {
    uint32_t n = 0;
    if (!g_surfaceFormats || g_surfaceFormats(physical, surface, &n, nullptr) != VK_SUCCESS) return false;
    std::vector<VkSurfaceFormatKHR> all(n);
    if (g_surfaceFormats(physical, surface, &n, all.data()) < 0) return false;
    all.resize(n);
    return std::any_of(all.begin(), all.end(), [](const auto& f) { return f.format == kScrgb.format && f.colorSpace == kScrgb.colorSpace; });
}

bool TestDisplay() { const auto* b = Block(); return b && b->testHdrDisplay; }

// Whether the window's display is in HDR, for PacerBlock::hdrDisplayOn. Asks Windows again only when a display changed.
int32_t DisplayState(HWND window) {
    static IDXGIFactory1* factory = nullptr;
    static HMONITOR monitor = nullptr;
    static int32_t state = -1;
    if (TestDisplay()) return 1;
    if (!window) return -1;
    const HMONITOR on = MonitorFromWindow(window, MONITOR_DEFAULTTONEAREST);
    if (factory && on == monitor && factory->IsCurrent()) return state;
    if (factory) factory->Release();
    factory = flatline::motion::NewDxgiFactory();
    monitor = on;
    bool hdr = false;
    state = factory && flatline::motion::PeakNitsForWindow(window, &hdr, nullptr, factory) > 0 ? (hdr ? 1 : 0) : -1;
    return state;
}

void SetDisplayState(HWND window, bool now) {
    static ULONGLONG checked = 0;
    const ULONGLONG ms = GetTickCount64();
    auto* b = Block();
    if (!b || (!now && ms - checked < 1000)) return;
    checked = ms;
    if (const int32_t state = DisplayState(window); b->hdrDisplayOn != state) b->hdrDisplayOn = state;
}

// ToolReason, or a Direct3D game that runs on Vulkan: that is DXVK's or vkd3d-proton's own swap chain.
int32_t Tool() {
    if (const int32_t tool = ToolReason()) return tool;
    return OnVulkan(L"d3d12.dll") ? core::kSdrHdrReasonVkd3d : OnVulkan(L"d3d11.dll") ? core::kSdrHdrReasonDxvk : core::kSdrHdrReasonNone;
}

// What the HDR tab says about the game's own picture.
void Report(const Known& k) {
    auto* b = Block();
    if (!b) return;
    const auto signal = k.chain || k.colorSpace == VK_COLOR_SPACE_EXTENDED_SRGB_LINEAR_EXT ? core::HdrSignal::Scrgb
                        : k.colorSpace == VK_COLOR_SPACE_HDR10_ST2084_EXT                  ? core::HdrSignal::Hdr10
                                                                                           : core::HdrSignal::Sdr;
    b->hdrSignal = static_cast<int32_t>(signal);
    b->hdrGuessed = 0;
    b->hdrMadeBy = static_cast<int32_t>(k.chain ? core::HdrMadeBy::Flatline : core::HdrMadeBy::Game);
}

// The state of a swap chain that wasn't made HDR. True: worth asking the game for a new one.
bool ReportSdr(const Known& k) {
    if (k.colorSpace != VK_COLOR_SPACE_SRGB_NONLINEAR_KHR) { WriteState(core::kSdrHdrNativeHdr); return false; }
    if (!k.possible) { WriteState(core::kSdrHdrUnsupported, core::kSdrHdrReasonFormat); return false; }
    static ULONGLONG checked = 0;   // Tools load late too; looking at every module takes a while.
    static int32_t tool = core::kSdrHdrReasonNone;
    if (const ULONGLONG now = GetTickCount64(); !checked || now - checked > 5000) { checked = now; tool = Tool(); }
    if (tool) { WriteState(core::kSdrHdrBlocked, tool); return false; }
    if (g_failures >= kGiveUp) { WriteState(core::kSdrHdrFailed); return false; }
    if (!g_colorSpaces || !AtStart()) { WriteState(core::kSdrHdrWaiting); return false; }
    const auto* b = Block();
    const bool hdr = b && b->hdrDisplayOn;
    const bool ask = hdr && g_asked < 3, now = ask && GetTickCount64() >= g_askAt;
    WriteState(!hdr || ask || GetTickCount64() < g_askAt ? core::kSdrHdrDisplaySdr : core::kSdrHdrWaiting);
    if (!now) return false;
    if (Offered(k.physical, k.surface) || TestDisplay()) return true;
    ++g_asked;   // A new one couldn't be HDR either. The driver may need a moment after Windows HDR came on.
    g_askAt = GetTickCount64() + 4000;
    return false;
}

} // namespace

void HoldGame(HMODULE loader, HookFn hookNow) {
    static std::atomic<bool> held{false};
    if (!loader || held) return;
    g_memoryProperties = reinterpret_cast<PFN_vkGetPhysicalDeviceMemoryProperties>(GetProcAddress(loader, "vkGetPhysicalDeviceMemoryProperties"));
    g_formatProperties = reinterpret_cast<PFN_vkGetPhysicalDeviceFormatProperties>(GetProcAddress(loader, "vkGetPhysicalDeviceFormatProperties"));
    if (!AtStart() || !Wanted() || held.exchange(true)) return;
    g_instanceExtensions = reinterpret_cast<PFN_vkEnumerateInstanceExtensionProperties>(GetProcAddress(loader, "vkEnumerateInstanceExtensionProperties"));
    const auto hook = [&](const char* name, auto* detour, auto& original) {
        if (!hookNow(reinterpret_cast<void*>(GetProcAddress(loader, name)), reinterpret_cast<void*>(detour), reinterpret_cast<void**>(&original))) original = nullptr;
    };
    hook("vkGetPhysicalDeviceSurfaceFormatsKHR", &SurfaceFormatsDetour, g_surfaceFormats);
    hook("vkGetPhysicalDeviceSurfaceFormats2KHR", &SurfaceFormats2Detour, g_surfaceFormats2);
    if (g_surfaceFormats) hook("vkCreateInstance", &CreateInstanceDetour, g_createInstance);   // Last: the lists are kept clean from the first instance on.
}

void LetGameGo() { g_ready = true; }

bool CreateSwapchain(const DeviceInfo& device, HWND window, PFN_vkCreateSwapchainKHR create, const VkSwapchainCreateInfoKHR& info,
                     const VkAllocationCallbacks* allocator, VkSwapchainKHR* swapchain, bool& spent) {
    spent = false;
    if (!Wanted() || !AtStart() || !g_colorSpaces || g_failures >= kGiveUp || !Possible(device, info) || Tool()) return false;
    SetDisplayState(window, true);
    if (!DisplayInHdr()) return false;   // Asked for again once Windows HDR is on (AfterPresent).
    const bool offered = Offered(device.physical, info.surface);
    if (!offered && !TestDisplay()) return false;
    Functions fn;
    if (!fn.Load(device.getProc, device.device)) return false;
    VkFormat plain{};
    SdrFormat(info.imageFormat, plain);
    VkSwapchainCreateInfoKHR mine = info;
    if (offered) { mine.imageFormat = kScrgb.format; mine.imageColorSpace = kScrgb.colorSpace; }
    else mine.imageFormat = plain;   // A test: the picture as SDR shows it.
    mine.imageUsage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
    mine.imageSharingMode = VK_SHARING_MODE_EXCLUSIVE;   // Only the queue that presents draws into it.
    mine.queueFamilyIndexCount = 0;
    mine.flags = 0;
    // The game's list of view formats is for its own format. Drivers don't read it without the flag; it goes where that
    // doesn't mean writing into the game's memory.
    if (const auto* next = static_cast<const VkBaseInStructure*>(mine.pNext); next && next->sType == VK_STRUCTURE_TYPE_IMAGE_FORMAT_LIST_CREATE_INFO) mine.pNext = next->pNext;
    VkResult r = VK_SUCCESS;
    {
        OwnCalls own;   // A driver may make a DXGI swap chain in here.
        r = create(device.device, &mine, allocator, swapchain);
    }
    spent = info.oldSwapchain != VK_NULL_HANDLE;   // Used up by the call, even a failed one.
    if (r != VK_SUCCESS) { ++g_failures; return false; }
    auto chain = std::make_shared<Chain>(device, fn, info.imageExtent);
    if (!chain->Init(*swapchain, info, plain, mine.imageFormat, !offered)) {
        chain.reset();
        fn.vkDestroySwapchainKHR(device.device, *swapchain, allocator);
        *swapchain = VK_NULL_HANDLE;
        ++g_failures;
        return false;
    }
    NoteSwapchain(device, window, *swapchain, info);
    Lock lock;
    g_known.back().chain = std::move(chain);
    g_asked = 0;
    g_politely = false;
    return true;
}

void NoteSwapchain(const DeviceInfo& device, HWND window, VkSwapchainKHR swapchain, const VkSwapchainCreateInfoKHR& info) {
    Known k;
    k.handle = swapchain;
    k.device = device.device;
    k.physical = device.physical;
    k.surface = info.surface;
    k.window = window;
    k.format = info.imageFormat;
    k.colorSpace = info.imageColorSpace;
    k.possible = Possible(device, info);
    if (auto* b = Block()) b->sdrHdrSeen = (AtStart() && g_colorSpaces ? 1u : 0u) | (static_cast<uint32_t>(info.imageFormat) & 0xFF) << 8;
    Lock lock;
    std::erase_if(g_known, [&](const Known& old) { return old.handle == swapchain; });
    g_known.push_back(std::move(k));
}

bool Images(VkSwapchainKHR swapchain, uint32_t* count, VkImage* images, VkResult& result) {
    Known k;
    if (!count || !Find(swapchain, k) || !k.chain) return false;
    std::vector<VkImage> all;
    for (const auto& i : k.chain->Images()) all.push_back(i.standIn.image);
    result = GiveList(all, count, images, [](auto& to, const auto& from) { to = from; });
    return true;
}

void ForgetSwapchain(VkSwapchainKHR swapchain) {
    Lock lock;
    for (Retired& r : g_retired) r.chain->DropPictures();
    for (Known& k : g_known) {
        if (k.handle != swapchain || !k.chain) continue;
        k.chain->DropPictures();
        g_retired.push_back({k.device, GetTickCount64(), std::move(k.chain)});
    }
    std::erase_if(g_known, [&](const Known& k) { return k.handle == swapchain; });
}

void ForgetDevice(VkDevice device) {
    Lock lock;
    std::erase_if(g_known, [&](const Known& k) { return k.device == device; });
    std::erase_if(g_retired, [&](const Retired& r) { return r.device == device; });
}

bool Present(VkQueue queue, const VkPresentInfoKHR* info, PFN_vkQueuePresentKHR present, bool primary, VkResult& result) {
    g_ask = false;
    if (!info || !info->swapchainCount || !info->pSwapchains || !info->pImageIndices) return false;
    std::vector<Known> known(info->swapchainCount);
    bool converted = false;
    {
        Lock lock;
        const ULONGLONG now = GetTickCount64();
        std::erase_if(g_retired, [&](const Retired& r) { return now - r.at > 3000; });
        for (uint32_t i = 0; i < info->swapchainCount; ++i) {
            for (const Known& k : g_known) if (k.handle == info->pSwapchains[i]) known[i] = k;
            converted = converted || known[i].chain;
        }
    }
    if (primary && known[0].handle) {
        if (Wanted() || known[0].chain || known[0].colorSpace != VK_COLOR_SPACE_SRGB_NONLINEAR_KHR) SetDisplayState(known[0].window, false);
        Report(known[0]);
    }
    if (primary && !known[0].chain) {
        if (!Wanted()) WriteState(core::kSdrHdrOff);
        else if (!known[0].handle) WriteState(core::kSdrHdrWaiting);   // Made before Flatline came.
        else g_ask = ReportSdr(known[0]);
    }
    if (!converted) return false;

    // The first drawing waits for the game's own work; the others come after it on the same queue.
    flatline::motion::vulkan::QueueInfo on;
    bool drawn = flatline::motion::vulkan::FindQueue(queue, on) && (on.flags & VK_QUEUE_GRAPHICS_BIT);
    bool waited = false;
    std::vector<VkSemaphore> done;
    for (uint32_t i = 0; drawn && i < info->swapchainCount; ++i) {
        if (!known[i].chain) continue;
        const uint32_t index = info->pImageIndices[i];
        drawn = known[i].chain->Draw(queue, on.family, index, info->pWaitSemaphores, waited ? 0 : info->waitSemaphoreCount);
        if (!drawn) break;
        waited = true;
        done.push_back(known[i].chain->Drawn(index));
    }
    if (drawn) {
        g_failures = 0;
        VkPresentInfoKHR mine = *info;
        mine.waitSemaphoreCount = static_cast<uint32_t>(done.size());
        mine.pWaitSemaphores = done.data();
        {
            OwnCalls own;
            result = present(queue, &mine);
        }
        if (primary && known[0].chain) WriteState(!Wanted() ? core::kSdrHdrOff : DisplayInHdr() ? core::kSdrHdrRunning : core::kSdrHdrDisplaySdr);
        return true;
    }
    // It can't be drawn. The driver refused: the game makes a new swap chain. A queue without graphics: one that stays its own.
    // It gets back what a present that failed this way leaves: its semaphores waited for, its fences signaled.
    g_failures = on.flags & VK_QUEUE_GRAPHICS_BIT ? g_failures + 1 : kGiveUp;
    if (primary && g_failures >= kGiveUp) WriteState(core::kSdrHdrFailed);
    if (on.queueSubmit) {
        if (!waited) done.assign(info->pWaitSemaphores, info->pWaitSemaphores + info->waitSemaphoreCount);
        const std::vector<VkPipelineStageFlags> stages(done.size(), VK_PIPELINE_STAGE_ALL_COMMANDS_BIT);
        VkSubmitInfo submit{VK_STRUCTURE_TYPE_SUBMIT_INFO};
        submit.waitSemaphoreCount = static_cast<uint32_t>(done.size()); submit.pWaitSemaphores = done.data(); submit.pWaitDstStageMask = stages.data();
        on.queueSubmit(queue, 1, &submit, VK_NULL_HANDLE);
        for (auto* at = static_cast<const VkBaseInStructure*>(info->pNext); at; at = at->pNext) {
            if (at->sType != VK_STRUCTURE_TYPE_SWAPCHAIN_PRESENT_FENCE_INFO_EXT) continue;
            const auto* fences = reinterpret_cast<const VkSwapchainPresentFenceInfoEXT*>(at);
            for (uint32_t i = 0; i < fences->swapchainCount; ++i) if (fences->pFences[i]) on.queueSubmit(queue, 0, nullptr, fences->pFences[i]);
        }
    }
    result = VK_ERROR_OUT_OF_DATE_KHR;
    if (info->pResults) std::fill_n(info->pResults, info->swapchainCount, result);
    return true;
}

VkResult AfterPresent(const VkPresentInfoKHR* info, VkResult result) {
    if (!g_ask || result != VK_SUCCESS) return result;
    g_ask = false;
    g_askAt = GetTickCount64() + 4000;
    ++g_asked;
    result = g_politely ? VK_ERROR_OUT_OF_DATE_KHR : VK_SUBOPTIMAL_KHR;   // Some games close on the first.
    g_politely = true;
    if (info->pResults) info->pResults[0] = result;
    return result;
}

} // namespace flatline::sdrhdr::vulkan
