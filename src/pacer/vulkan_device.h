// FlatlinePacer.dll: what Flatline adds to a Vulkan game's device as the game makes it (nv_sleep_vulkan.cpp,
// motion_grab_vulkan.cpp).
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

#include <algorithm>
#include <vector>

namespace flatline::vulkan {

template <typename T>
T Load(HMODULE loader, const char* name) { return reinterpret_cast<T>(reinterpret_cast<void*>(GetProcAddress(loader, name))); }

// The extensions the graphics card offers.
inline std::vector<VkExtensionProperties> Offered(HMODULE loader, VkPhysicalDevice physical) {
    std::vector<VkExtensionProperties> list;
    const auto extensions = Load<PFN_vkEnumerateDeviceExtensionProperties>(loader, "vkEnumerateDeviceExtensionProperties");
    uint32_t count = 0;
    if (extensions) extensions(physical, nullptr, &count, nullptr);
    list.resize(count);
    if (count) extensions(physical, nullptr, &count, list.data());
    list.resize(std::min<size_t>(count, list.size()));
    return list;
}

inline bool Writable(const void* address) {
    MEMORY_BASIC_INFORMATION memory{};
    if (!VirtualQuery(address, &memory, sizeof(memory)) || memory.State != MEM_COMMIT || (memory.Protect & PAGE_GUARD)) return false;
    return (memory.Protect & 0xFF & (PAGE_READWRITE | PAGE_WRITECOPY | PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY)) != 0;
}

// Timeline semaphores are a feature the device has to be made with. A game that lists its features and left them off
// has the switch turned on in its own list for the call, because that list can't hold the same feature twice.
class TimelineSemaphores {
public:
    explicit TimelineSemaphores(VkDeviceCreateInfo& info) {
        for (auto* next = static_cast<const VkBaseInStructure*>(info.pNext); next; next = next->pNext) {
            const VkBool32* found = nullptr;
            if (next->sType == VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES) found = &reinterpret_cast<const VkPhysicalDeviceVulkan12Features*>(next)->timelineSemaphore;
            else if (next->sType == VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_TIMELINE_SEMAPHORE_FEATURES) found = &reinterpret_cast<const VkPhysicalDeviceTimelineSemaphoreFeatures*>(next)->timelineSemaphore;
            else continue;
            if (*found) return;
            if (!Writable(found)) { m_possible = false; return; }
            m_games = const_cast<VkBool32*>(found);
            *m_games = VK_TRUE;
            return;
        }
        m_own.pNext = const_cast<void*>(info.pNext);
        m_own.timelineSemaphore = VK_TRUE;
        info.pNext = &m_own;
    }
    ~TimelineSemaphores() { if (m_games) *m_games = VK_FALSE; }
    TimelineSemaphores(const TimelineSemaphores&) = delete;
    TimelineSemaphores& operator=(const TimelineSemaphores&) = delete;
    bool Possible() const { return m_possible; }

private:
    VkPhysicalDeviceTimelineSemaphoreFeatures m_own{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_TIMELINE_SEMAPHORE_FEATURES};
    VkBool32* m_games = nullptr;
    bool m_possible = true;
};

// Several graphics cards as one device: neither NVIDIA's pacing nor shared images work there.
inline bool DeviceGroup(const VkDeviceCreateInfo& info) {
    for (auto* next = static_cast<const VkBaseInStructure*>(info.pNext); next; next = next->pNext)
        if (next->sType == VK_STRUCTURE_TYPE_DEVICE_GROUP_DEVICE_CREATE_INFO) return reinterpret_cast<const VkDeviceGroupDeviceCreateInfo*>(next)->physicalDeviceCount > 1;
    return false;
}

} // namespace flatline::vulkan
