// FlatlinePacer.dll: a Vulkan game's frames for motion clarity's presenter (see motion_grab_vulkan.h).

#include "pacer/motion_grab_vulkan.h"

#include <vulkan/vulkan_win32.h>

#include <algorithm>
#include <cstring>
#include <memory>
#include <optional>
#include <string_view>
#include <utility>

#include "core/pacer_protocol.h"
#include "core/vulkan_sharing.h"
#include "pacer/motion_loop.h"
#include "pacer/motion_presenter.h"
#include "pacer/motion_vulkan.h"

namespace flatline::motion::vulkan {
namespace {

namespace core = spikebuster::core;
using flatline::vulkan::Load;

constexpr auto kTexture = VK_EXTERNAL_MEMORY_HANDLE_TYPE_D3D11_TEXTURE_BIT;
constexpr auto kFence = VK_EXTERNAL_SEMAPHORE_HANDLE_TYPE_D3D11_FENCE_BIT;
constexpr VkImageUsageFlags kRingUsage = VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
constexpr uint64_t kSecond = 1'000'000'000;

#define FLATLINE_VK_FUNCTIONS(X) \
    X(vkQueueSubmit) X(vkCreateCommandPool) X(vkDestroyCommandPool) X(vkAllocateCommandBuffers) \
    X(vkBeginCommandBuffer) X(vkEndCommandBuffer) X(vkCreateFence) X(vkDestroyFence) X(vkWaitForFences) X(vkResetFences) \
    X(vkCreateSemaphore) X(vkDestroySemaphore) X(vkCreateImage) X(vkDestroyImage) X(vkGetImageMemoryRequirements) \
    X(vkCreateBuffer) X(vkDestroyBuffer) X(vkGetBufferMemoryRequirements) X(vkBindBufferMemory) X(vkMapMemory) \
    X(vkInvalidateMappedMemoryRanges) X(vkAllocateMemory) X(vkFreeMemory) X(vkBindImageMemory) X(vkCmdPipelineBarrier) \
    X(vkCmdCopyImage) X(vkCmdBlitImage) X(vkCmdCopyImageToBuffer)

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

// A swap chain's format as the presenter reads it, and the Vulkan name of that one.
struct Format { DXGI_FORMAT dxgi = DXGI_FORMAT_UNKNOWN; VkFormat ring = VK_FORMAT_UNDEFINED; UINT bytes = 4; bool swapped = false; };
Format FormatOf(VkFormat format) {
    switch (format) {
    case VK_FORMAT_B8G8R8A8_UNORM: case VK_FORMAT_B8G8R8A8_SRGB: return {DXGI_FORMAT_B8G8R8A8_UNORM, VK_FORMAT_B8G8R8A8_UNORM};
    case VK_FORMAT_R8G8B8A8_UNORM: case VK_FORMAT_R8G8B8A8_SRGB:
    case VK_FORMAT_A8B8G8R8_UNORM_PACK32: case VK_FORMAT_A8B8G8R8_SRGB_PACK32: return {DXGI_FORMAT_R8G8B8A8_UNORM, VK_FORMAT_R8G8B8A8_UNORM};
    case VK_FORMAT_A2B10G10R10_UNORM_PACK32: return {DXGI_FORMAT_R10G10B10A2_UNORM, VK_FORMAT_A2B10G10R10_UNORM_PACK32};
    // Direct3D has none with red and blue this way round.
    case VK_FORMAT_A2R10G10B10_UNORM_PACK32: return {DXGI_FORMAT_R10G10B10A2_UNORM, VK_FORMAT_A2B10G10R10_UNORM_PACK32, 4, true};
    case VK_FORMAT_R16G16B16A16_SFLOAT: return {DXGI_FORMAT_R16G16B16A16_FLOAT, VK_FORMAT_R16G16B16A16_SFLOAT, 8};
    default: return {};
    }
}

VkImageMemoryBarrier Barrier(VkImage image, VkImageLayout from, VkImageLayout to, VkAccessFlags before, VkAccessFlags after) {
    VkImageMemoryBarrier b{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
    b.srcAccessMask = before;
    b.dstAccessMask = after;
    b.oldLayout = from;
    b.newLayout = to;
    b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    b.image = image;
    b.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    return b;
}

class VulkanGame final : public presenter::Game {
public:
    VulkanGame(const GameDevice& d, const GameChain& c, const VkPresentInfoKHR& info, PFN_vkQueuePresentKHR present)
        : device(d), chain(c), format(FormatOf(c.format)), m_info(info), m_present(present) {}

    void* Key() const override { return SwapchainKey(chain.handle); }
    bool Fits(const presenter::Grabber& grabber) const override;
    bool Fullscreen() override { return chain.exclusive; }
    Look Describe(presenter::GameFrame& frame) override {
        if (format.dxgi == DXGI_FORMAT_UNKNOWN || chain.images.empty()) return Look::Unsupported;
        frame = {chain.window, chain.extent.width, chain.extent.height, format.dxgi};
        return Look::Good;
    }
    presenter::Grabber* Connect(HRESULT& hr, uint32_t& api) override;
    void ReadOutput(int& encoding, double& peakNits, double& fullFrameNits) override {
        encoding = chain.colorSpace == VK_COLOR_SPACE_HDR10_ST2084_EXT ? 2
                 : chain.colorSpace == VK_COLOR_SPACE_EXTENDED_SRGB_LINEAR_EXT && chain.format == VK_FORMAT_R16G16B16A16_SFLOAT ? 1 : 0;
        peakNits = fullFrameNits = 0;
        if (encoding && chain.window) peakNits = PeakNitsForWindow(chain.window, nullptr, &fullFrameNits);
        if (encoding && peakNits <= 0) peakNits = 800.0;
    }
    // A swap chain's V-SYNC can't change from one present to the next. The game is behind its own at the strobing's rate, so
    // its presents don't wait.
    void Present(bool) override { result = m_present(device.queue, &m_info); }

    uint32_t Image() const { return m_info.pImageIndices[0]; }
    const VkPresentInfoKHR& Info() const { return m_info; }
    // The copy has waited for the game's semaphores: the present waits for the copy.
    void WaitFor(const VkSemaphore* copied) {
        m_info.waitSemaphoreCount = 1;
        m_info.pWaitSemaphores = copied;
    }

    const GameDevice& device;
    const GameChain& chain;
    const Format format;
    VkResult result = VK_SUCCESS;

private:
    VkPresentInfoKHR m_info;
    const PFN_vkQueuePresentKHR m_present;
};

// Semaphores a present may still wait for: nothing says when it has, so they go a few seconds later, or with the device.
struct Retired { VkDevice device; PFN_vkDestroySemaphore destroy; std::vector<VkSemaphore> semaphores; ULONGLONG at; };
SRWLOCK g_lock = SRWLOCK_INIT;
std::vector<Retired> g_retired;

// Frees those of `device`, and the old ones.
void FreeRetired(VkDevice device) {
    const ULONGLONG now = GetTickCount64();
    AcquireSRWLockExclusive(&g_lock);
    std::erase_if(g_retired, [&](const Retired& r) {
        if (r.device != device && now - r.at < 3000) return false;
        for (VkSemaphore s : r.semaphores) if (s) r.destroy(r.device, s, nullptr);
        return true;
    });
    ReleaseSRWLockExclusive(&g_lock);
}

class GrabberVk final : public presenter::Grabber {
public:
    ~GrabberVk() override {
        for (Commands& c : m_commands) Wait(c, kSecond);
        Close();
        for (Commands& c : m_commands) if (c.fence) m_fn.vkDestroyFence(m_device.device, c.fence, nullptr);
        if (m_pool) m_fn.vkDestroyCommandPool(m_device.device, m_pool, nullptr);
        FreeRetired(VK_NULL_HANDLE);
        if (m_copied.empty()) return;
        AcquireSRWLockExclusive(&g_lock);
        g_retired.push_back({m_device.device, m_fn.vkDestroySemaphore, std::move(m_copied), GetTickCount64()});
        ReleaseSRWLockExclusive(&g_lock);
    }
    uint32_t Family() const { return m_device.family; }

    bool Init(const VulkanGame& game) {
        api = core::kMotionApiVulkan;
        unfiltered = true;   // Flatline comes before every Vulkan layer, and Phosphor filters in one.
        m_device = game.device;
        m_format = game.format;
        m_extent = game.chain.extent;
        m_images = game.chain.images;
        m_swapped = m_format.swapped;
        if (!m_fn.Load(m_device.getProc, m_device.device)) { hr = E_NOINTERFACE; return false; }
        ReadCard();
        VkCommandPoolCreateInfo pool{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
        pool.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
        pool.queueFamilyIndex = m_device.family;
        if (!Ok(m_fn.vkCreateCommandPool(m_device.device, &pool, nullptr, &m_pool))) return false;
        VkCommandBufferAllocateInfo allocate{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
        allocate.commandPool = m_pool;
        allocate.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
        allocate.commandBufferCount = 1;
        VkFenceCreateInfo fence{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
        for (Commands& c : m_commands)
            if (!Ok(m_fn.vkAllocateCommandBuffers(m_device.device, &allocate, &c.buffer)) || !Ok(m_fn.vkCreateFence(m_device.device, &fence, nullptr, &c.fence))) return false;
        // One for each of the swap chain's images: a present may still hold the one before.
        VkSemaphoreCreateInfo semaphore{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
        m_copied.assign(m_images.size(), VK_NULL_HANDLE);
        for (VkSemaphore& s : m_copied) if (!Ok(m_fn.vkCreateSemaphore(m_device.device, &semaphore, nullptr, &s))) return false;
        return true;
    }

    bool Open(const HANDLE handles[presenter::kSlots], HANDLE fence) override {
        for (Commands& c : m_commands) Wait(c, kSecond);
        Close();
        m_frames = 0;
        if (m_shares && OpenShared(handles, fence)) { NoteWay(core::kMotionWayShared); return true; }
        Close();
        m_shares = false;   // The driver refused: not tried again for this swap chain.
        if (FAILED(hr = m_uploader.emplace().Open(adapter, handles, fence)) || !MakeBuffers()) { Close(); return false; }
        NoteWay(core::kMotionWayMemory);
        return true;
    }

    presenter::Copied Copy(presenter::Game& present, int slot, uint64_t& fence) override {
        auto& game = static_cast<VulkanGame&>(present);
        const uint32_t image = game.Image();
        Commands& c = m_commands[m_frames % kFrames];
        if (image >= m_images.size()) { hr = E_INVALIDARG; return presenter::Copied::Failed; }
        if (!Wait(c, kSecond)) return presenter::Copied::Failed;
        VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
        begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
        if (!Ok(m_fn.vkBeginCommandBuffer(c.buffer, &begin))) return presenter::Copied::Failed;
        if (m_shares) RecordShared(c.buffer, m_images[image], m_ring[slot].image);
        else RecordBuffer(c.buffer, m_images[image], c.pixels);
        if (!Ok(m_fn.vkEndCommandBuffer(c.buffer))) return presenter::Copied::Failed;

        const VkPresentInfoKHR& info = game.Info();
        const std::vector<VkPipelineStageFlags> stages(info.waitSemaphoreCount, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT);
        fence = m_fence ? presenter::NextFenceValue() : 0;
        const VkSemaphore done[2]{m_copied[image], m_fence};
        const uint64_t values[2]{0, fence};
        VkTimelineSemaphoreSubmitInfo timeline{VK_STRUCTURE_TYPE_TIMELINE_SEMAPHORE_SUBMIT_INFO};
        timeline.signalSemaphoreValueCount = 2;
        timeline.pSignalSemaphoreValues = values;
        VkSubmitInfo submit{VK_STRUCTURE_TYPE_SUBMIT_INFO};
        if (m_fence) submit.pNext = &timeline;
        submit.waitSemaphoreCount = info.waitSemaphoreCount;
        submit.pWaitSemaphores = info.pWaitSemaphores;
        submit.pWaitDstStageMask = stages.data();
        submit.commandBufferCount = 1;
        submit.pCommandBuffers = &c.buffer;
        submit.signalSemaphoreCount = m_fence ? 2 : 1;
        submit.pSignalSemaphores = done;
        if (!Ok(m_fn.vkQueueSubmit(game.device.queue, 1, &submit, c.fence))) return presenter::Copied::Failed;
        c.running = true;
        game.WaitFor(&m_copied[image]);
        ++m_frames;
        const int64_t now = Qpc();
        const bool paused = now - std::exchange(m_last, now) > HostInfo().qpcFrequency / 4;   // The frame before is an old one.

        if (m_shares) {
            if (!m_fence) Wait(c, kSecond / 10);   // Nothing else says when the copy is finished.
            return presenter::Copied::Done;
        }
        // The frame before: this one isn't here yet, and waiting for it would cost the game frames.
        if (m_frames < 2 || paused) return presenter::Copied::Later;
        Commands& before = m_commands[(m_frames - 2) % kFrames];
        if (!Wait(before, kSecond / 10)) return presenter::Copied::Later;
        fence = m_uploader->Upload(slot, Pixels(before), m_extent.width * m_format.bytes);
        return presenter::Copied::Done;
    }

private:
    static constexpr int kFrames = 4;
    struct Commands {
        VkCommandBuffer buffer = VK_NULL_HANDLE;
        VkFence fence = VK_NULL_HANDLE;
        bool running = false;
        VkBuffer pixels = VK_NULL_HANDLE;   // The slower way: the frame in the PC's memory.
        VkDeviceMemory memory = VK_NULL_HANDLE;
        void* mapped = nullptr;
    };
    struct Shared { VkImage image = VK_NULL_HANDLE; VkDeviceMemory memory = VK_NULL_HANDLE; };

    bool Ok(VkResult r) {
        if (r == VK_SUCCESS) return true;
        hr = r < 0 ? static_cast<HRESULT>(r) : E_FAIL;
        return false;
    }

    static void NoteWay(uint32_t way) {
        if (auto* b = HostInfo().block) b->motionSetup = (b->motionSetup & ~(core::kMotionWayShared | core::kMotionWayMemory)) | way;
    }

    bool Wait(Commands& c, uint64_t ns) {
        if (!c.running) return true;
        if (!Ok(m_fn.vkWaitForFences(m_device.device, 1, &c.fence, VK_TRUE, ns))) return false;
        m_fn.vkResetFences(m_device.device, 1, &c.fence);
        c.running = false;
        return true;
    }

    uint32_t MemoryType(uint32_t bits, VkMemoryPropertyFlags wanted) const {
        for (uint32_t i = 0; i < m_memory.memoryTypeCount; ++i)
            if ((bits & (1u << i)) && (m_memory.memoryTypes[i].propertyFlags & wanted) == wanted) return i;
        return UINT32_MAX;
    }

    // Which card it is, and whether it can open the presenter's images.
    void ReadCard() {
        const auto memory = Load<PFN_vkGetPhysicalDeviceMemoryProperties>(m_device.loader, "vkGetPhysicalDeviceMemoryProperties");
        const auto properties = Load<PFN_vkGetPhysicalDeviceProperties>(m_device.loader, "vkGetPhysicalDeviceProperties");
        const auto properties2 = Load<PFN_vkGetPhysicalDeviceProperties2>(m_device.loader, "vkGetPhysicalDeviceProperties2");
        const auto formats2 = Load<PFN_vkGetPhysicalDeviceImageFormatProperties2>(m_device.loader, "vkGetPhysicalDeviceImageFormatProperties2");
        const auto semaphores = Load<PFN_vkGetPhysicalDeviceExternalSemaphoreProperties>(m_device.loader, "vkGetPhysicalDeviceExternalSemaphoreProperties");
        if (memory) memory(m_device.physical, &m_memory);
        VkPhysicalDeviceProperties card{};
        if (properties) properties(m_device.physical, &card);
        adapter.software = card.deviceType == VK_PHYSICAL_DEVICE_TYPE_CPU;
        if (!properties2) return;
        VkPhysicalDeviceIDProperties id{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ID_PROPERTIES};
        VkPhysicalDeviceProperties2 all{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2};
        all.pNext = &id;
        properties2(m_device.physical, &all);
        if (!id.deviceLUIDValid) return;   // No telling which card Direct3D has to use.
        static_assert(sizeof(adapter.luid) == VK_LUID_SIZE);
        memcpy(&adapter.luid, id.deviceLUID, sizeof(adapter.luid));
        if (!m_device.sharing.images || !formats2 || (m_swapped && !(m_device.flags & VK_QUEUE_GRAPHICS_BIT))) return;

        VkPhysicalDeviceExternalImageFormatInfo external{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_EXTERNAL_IMAGE_FORMAT_INFO};
        external.handleType = kTexture;
        VkPhysicalDeviceImageFormatInfo2 image{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_IMAGE_FORMAT_INFO_2};
        image.pNext = &external;
        image.format = m_format.ring;
        image.type = VK_IMAGE_TYPE_2D;
        image.tiling = VK_IMAGE_TILING_OPTIMAL;
        image.usage = kRingUsage;
        VkExternalImageFormatProperties shared{VK_STRUCTURE_TYPE_EXTERNAL_IMAGE_FORMAT_PROPERTIES};
        VkImageFormatProperties2 can{VK_STRUCTURE_TYPE_IMAGE_FORMAT_PROPERTIES_2};
        can.pNext = &shared;
        m_shares = formats2(m_device.physical, &image, &can) == VK_SUCCESS &&
                   (shared.externalMemoryProperties.externalMemoryFeatures & VK_EXTERNAL_MEMORY_FEATURE_IMPORTABLE_BIT) &&
                   can.imageFormatProperties.maxExtent.width >= m_extent.width && can.imageFormatProperties.maxExtent.height >= m_extent.height;
        if (!m_shares || !m_device.sharing.fence || !semaphores) return;
        VkSemaphoreTypeCreateInfo type{VK_STRUCTURE_TYPE_SEMAPHORE_TYPE_CREATE_INFO};
        type.semaphoreType = VK_SEMAPHORE_TYPE_TIMELINE;
        VkPhysicalDeviceExternalSemaphoreInfo semaphore{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_EXTERNAL_SEMAPHORE_INFO};
        semaphore.pNext = &type;
        semaphore.handleType = kFence;
        VkExternalSemaphoreProperties opens{VK_STRUCTURE_TYPE_EXTERNAL_SEMAPHORE_PROPERTIES};
        semaphores(m_device.physical, &semaphore, &opens);
        m_sharesFence = (opens.externalSemaphoreFeatures & VK_EXTERNAL_SEMAPHORE_FEATURE_IMPORTABLE_BIT) != 0;
    }

    bool OpenShared(const HANDLE handles[presenter::kSlots], HANDLE fence) {
        const auto handleTypes = reinterpret_cast<PFN_vkGetMemoryWin32HandlePropertiesKHR>(m_device.getProc(m_device.device, "vkGetMemoryWin32HandlePropertiesKHR"));
        for (int i = 0; i < presenter::kSlots; ++i) {
            Shared& ring = m_ring[i];
            VkExternalMemoryImageCreateInfo external{VK_STRUCTURE_TYPE_EXTERNAL_MEMORY_IMAGE_CREATE_INFO};
            external.handleTypes = kTexture;
            VkImageCreateInfo image{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
            image.pNext = &external;
            image.imageType = VK_IMAGE_TYPE_2D;
            image.format = m_format.ring;
            image.extent = {m_extent.width, m_extent.height, 1};
            image.mipLevels = image.arrayLayers = 1;
            image.samples = VK_SAMPLE_COUNT_1_BIT;
            image.tiling = VK_IMAGE_TILING_OPTIMAL;
            image.usage = kRingUsage;
            image.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
            image.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
            if (!Ok(m_fn.vkCreateImage(m_device.device, &image, nullptr, &ring.image))) return false;
            VkMemoryRequirements needs{};
            m_fn.vkGetImageMemoryRequirements(m_device.device, ring.image, &needs);
            uint32_t bits = needs.memoryTypeBits;
            VkMemoryWin32HandlePropertiesKHR opened{VK_STRUCTURE_TYPE_MEMORY_WIN32_HANDLE_PROPERTIES_KHR};
            if (handleTypes && handleTypes(m_device.device, kTexture, handles[i], &opened) == VK_SUCCESS && (bits & opened.memoryTypeBits)) bits &= opened.memoryTypeBits;
            VkMemoryDedicatedAllocateInfo dedicated{VK_STRUCTURE_TYPE_MEMORY_DEDICATED_ALLOCATE_INFO};
            dedicated.image = ring.image;
            VkImportMemoryWin32HandleInfoKHR import{VK_STRUCTURE_TYPE_IMPORT_MEMORY_WIN32_HANDLE_INFO_KHR};
            import.pNext = &dedicated;
            import.handleType = kTexture;
            import.handle = handles[i];   // Stays the caller's.
            VkMemoryAllocateInfo allocate{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
            allocate.pNext = &import;
            allocate.allocationSize = needs.size;
            allocate.memoryTypeIndex = MemoryType(bits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
            if (allocate.memoryTypeIndex == UINT32_MAX) allocate.memoryTypeIndex = MemoryType(bits, 0);
            if (allocate.memoryTypeIndex == UINT32_MAX) { hr = E_OUTOFMEMORY; return false; }
            if (!Ok(m_fn.vkAllocateMemory(m_device.device, &allocate, nullptr, &ring.memory)) ||
                !Ok(m_fn.vkBindImageMemory(m_device.device, ring.image, ring.memory, 0))) return false;
        }
        const auto import = reinterpret_cast<PFN_vkImportSemaphoreWin32HandleKHR>(m_device.getProc(m_device.device, "vkImportSemaphoreWin32HandleKHR"));
        if (!fence || !m_sharesFence || !import) return true;
        VkSemaphoreTypeCreateInfo type{VK_STRUCTURE_TYPE_SEMAPHORE_TYPE_CREATE_INFO};
        type.semaphoreType = VK_SEMAPHORE_TYPE_TIMELINE;
        VkSemaphoreCreateInfo semaphore{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
        semaphore.pNext = &type;
        if (!Ok(m_fn.vkCreateSemaphore(m_device.device, &semaphore, nullptr, &m_fence))) return true;
        VkImportSemaphoreWin32HandleInfoKHR from{VK_STRUCTURE_TYPE_IMPORT_SEMAPHORE_WIN32_HANDLE_INFO_KHR};
        from.semaphore = m_fence;
        from.handleType = kFence;
        from.handle = fence;   // Stays the caller's.
        if (!Ok(import(m_device.device, &from))) { m_fn.vkDestroySemaphore(m_device.device, m_fence, nullptr); m_fence = VK_NULL_HANDLE; }
        return true;
    }

    bool MakeBuffers() {
        for (Commands& c : m_commands) {
            VkBufferCreateInfo buffer{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
            buffer.size = VkDeviceSize{m_extent.width} * m_extent.height * m_format.bytes;
            buffer.usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT;
            buffer.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
            if (!Ok(m_fn.vkCreateBuffer(m_device.device, &buffer, nullptr, &c.pixels))) return false;
            VkMemoryRequirements needs{};
            m_fn.vkGetBufferMemoryRequirements(m_device.device, c.pixels, &needs);
            // Cached: the processor reads every pixel, which is very slow from memory that isn't.
            uint32_t type = MemoryType(needs.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_CACHED_BIT);
            if (type == UINT32_MAX) type = MemoryType(needs.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT);
            if (type == UINT32_MAX) { hr = E_OUTOFMEMORY; return false; }
            m_coherent = (m_memory.memoryTypes[type].propertyFlags & VK_MEMORY_PROPERTY_HOST_COHERENT_BIT) != 0;
            VkMemoryAllocateInfo allocate{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
            allocate.allocationSize = needs.size;
            allocate.memoryTypeIndex = type;
            if (!Ok(m_fn.vkAllocateMemory(m_device.device, &allocate, nullptr, &c.memory)) || !Ok(m_fn.vkBindBufferMemory(m_device.device, c.pixels, c.memory, 0)) ||
                !Ok(m_fn.vkMapMemory(m_device.device, c.memory, 0, VK_WHOLE_SIZE, 0, &c.mapped))) return false;
        }
        return true;
    }

    const void* Pixels(const Commands& c) {
        if (!m_coherent) {
            VkMappedMemoryRange range{VK_STRUCTURE_TYPE_MAPPED_MEMORY_RANGE};
            range.memory = c.memory;
            range.size = VK_WHOLE_SIZE;
            m_fn.vkInvalidateMappedMemoryRanges(m_device.device, 1, &range);
        }
        if (!m_swapped) return c.mapped;
        const auto* from = static_cast<const uint32_t*>(c.mapped);
        m_turned.resize(size_t{m_extent.width} * m_extent.height);
        std::transform(from, from + m_turned.size(), m_turned.begin(), [](uint32_t p) { return (p & 0xC00FFC00u) | (p & 0x3FFu) << 20 | (p >> 20 & 0x3FFu); });
        return m_turned.data();
    }

    void RecordShared(VkCommandBuffer c, VkImage from, VkImage to) {
        VkImageMemoryBarrier barriers[2]{
            Barrier(from, VK_IMAGE_LAYOUT_PRESENT_SRC_KHR, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_ACCESS_MEMORY_WRITE_BIT, VK_ACCESS_TRANSFER_READ_BIT),
            Barrier(to, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 0, VK_ACCESS_TRANSFER_WRITE_BIT)};
        m_fn.vkCmdPipelineBarrier(c, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr, 2, barriers);
        const VkImageSubresourceLayers layers{VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
        if (m_swapped) {
            VkImageBlit whole{};
            whole.srcSubresource = whole.dstSubresource = layers;
            whole.srcOffsets[1] = whole.dstOffsets[1] = {static_cast<int32_t>(m_extent.width), static_cast<int32_t>(m_extent.height), 1};
            m_fn.vkCmdBlitImage(c, from, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, to, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &whole, VK_FILTER_NEAREST);
        } else {
            VkImageCopy whole{};
            whole.srcSubresource = whole.dstSubresource = layers;
            whole.extent = {m_extent.width, m_extent.height, 1};
            m_fn.vkCmdCopyImage(c, from, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, to, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &whole);
        }
        // Back to the game's present, and over to Direct3D.
        barriers[0] = Barrier(from, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_IMAGE_LAYOUT_PRESENT_SRC_KHR, 0, 0);
        barriers[1] = Barrier(to, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_GENERAL, VK_ACCESS_TRANSFER_WRITE_BIT, 0);
        barriers[1].srcQueueFamilyIndex = m_device.family;
        barriers[1].dstQueueFamilyIndex = VK_QUEUE_FAMILY_EXTERNAL;
        m_fn.vkCmdPipelineBarrier(c, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, 0, 0, nullptr, 0, nullptr, 2, barriers);
    }

    void RecordBuffer(VkCommandBuffer c, VkImage from, VkBuffer to) {
        VkImageMemoryBarrier image = Barrier(from, VK_IMAGE_LAYOUT_PRESENT_SRC_KHR, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_ACCESS_MEMORY_WRITE_BIT, VK_ACCESS_TRANSFER_READ_BIT);
        m_fn.vkCmdPipelineBarrier(c, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr, 1, &image);
        VkBufferImageCopy whole{};
        whole.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
        whole.imageExtent = {m_extent.width, m_extent.height, 1};
        m_fn.vkCmdCopyImageToBuffer(c, from, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, to, 1, &whole);
        image = Barrier(from, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, VK_IMAGE_LAYOUT_PRESENT_SRC_KHR, 0, 0);
        VkMemoryBarrier read{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
        read.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        read.dstAccessMask = VK_ACCESS_HOST_READ_BIT;
        m_fn.vkCmdPipelineBarrier(c, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_HOST_BIT | VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, 0, 1, &read, 0, nullptr, 1, &image);
    }

    void Close() {
        m_uploader.reset();
        for (Shared& r : m_ring) {
            if (r.image) m_fn.vkDestroyImage(m_device.device, r.image, nullptr);
            if (r.memory) m_fn.vkFreeMemory(m_device.device, r.memory, nullptr);
            r = {};
        }
        if (m_fence) { m_fn.vkDestroySemaphore(m_device.device, m_fence, nullptr); m_fence = VK_NULL_HANDLE; }
        for (Commands& c : m_commands) {
            if (c.pixels) m_fn.vkDestroyBuffer(m_device.device, c.pixels, nullptr);
            if (c.memory) m_fn.vkFreeMemory(m_device.device, c.memory, nullptr);   // Unmaps it too.
            c.pixels = VK_NULL_HANDLE; c.memory = VK_NULL_HANDLE; c.mapped = nullptr;
        }
    }

    GameDevice m_device;
    Functions m_fn;
    Format m_format;
    bool m_swapped = false;
    VkExtent2D m_extent{};
    std::vector<VkImage> m_images;
    VkPhysicalDeviceMemoryProperties m_memory{};
    bool m_shares = false, m_sharesFence = false;
    VkCommandPool m_pool = VK_NULL_HANDLE;
    Commands m_commands[kFrames];
    uint64_t m_frames = 0;
    int64_t m_last = 0;   // When the last frame came.
    std::vector<VkSemaphore> m_copied;
    Shared m_ring[presenter::kSlots];
    VkSemaphore m_fence = VK_NULL_HANDLE;
    std::optional<presenter::Uploader> m_uploader;
    bool m_coherent = true;
    std::vector<uint32_t> m_turned;
};

bool VulkanGame::Fits(const presenter::Grabber& grabber) const { return grabber.api == core::kMotionApiVulkan && static_cast<const GrabberVk&>(grabber).Family() == device.family; }

presenter::Grabber* VulkanGame::Connect(HRESULT& hr, uint32_t& api) {
    auto grabber = std::make_unique<GrabberVk>();
    if (grabber->Init(*this)) return grabber.release();
    hr = grabber->hr;
    api = grabber->api;
    return nullptr;
}

} // namespace

VkResult CreateSharingDevice(HMODULE loader, VkPhysicalDevice physical, const VkDeviceCreateInfo& info,
                             const std::function<VkResult(const VkDeviceCreateInfo&)>& create, Sharing& sharing) {
    sharing = {};
    if (!flatline::vulkan::DeviceGroup(info)) {
        const auto list = flatline::vulkan::Offered(loader, physical);
        std::vector<std::string_view> offered;
        for (const auto& e : list) offered.push_back(e.extensionName);
        const std::vector<std::string_view> game(info.ppEnabledExtensionNames, info.ppEnabledExtensionNames + info.enabledExtensionCount);
        const auto plan = core::PlanVulkanSharing(game, offered);
        if (plan.images) {
            VkDeviceCreateInfo mine = info;
            std::vector<const char*> names(info.ppEnabledExtensionNames, info.ppEnabledExtensionNames + info.enabledExtensionCount);
            names.insert(names.end(), plan.add.begin(), plan.add.end());
            mine.enabledExtensionCount = static_cast<uint32_t>(names.size());
            mine.ppEnabledExtensionNames = names.data();
            std::optional<flatline::vulkan::TimelineSemaphores> timeline;
            if (plan.fence) timeline.emplace(mine);
            if (create(mine) == VK_SUCCESS) {
                sharing = {true, plan.fence && timeline->Possible()};
                return VK_SUCCESS;
            }
        }
    }
    return create(info);
}

void ForgetDevice(VkDevice device) { FreeRetired(device); }

bool ShowFrame(const GameDevice& device, const GameChain& chain, const VkPresentInfoKHR& info, PFN_vkQueuePresentKHR present, VkResult& result) {
    VulkanGame game(device, chain, info, present);
    if (!presenter::Submit(game)) return false;
    result = game.result;
    return true;
}

} // namespace flatline::motion::vulkan
