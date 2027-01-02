#include "pacer/nv_sleep_vulkan.h"

#include <algorithm>
#include <string_view>
#include <vector>

#include "pacer/vulkan_device.h"

namespace flatline::nvsleep::vulkan {

using spikebuster::core::DriverMode;
using spikebuster::core::DriverPacingState;

namespace {

using flatline::vulkan::DeviceGroup;
using flatline::vulkan::Load;
using flatline::vulkan::TimelineSemaphores;

constexpr uint32_t kNvidia = 0x10DE;   // PCI vendor id.

struct Device {
    VkDevice device = VK_NULL_HANDLE;
    DriverPacingState state = DriverPacingState::LateLoad;
    PFN_vkSetLatencySleepModeNV setMode = nullptr;
    PFN_vkLatencySleepNV sleep = nullptr;
    PFN_vkWaitSemaphoresKHR wait = nullptr;
    PFN_vkGetSemaphoreCounterValueKHR counter = nullptr;
    PFN_vkDestroySemaphore destroySemaphore = nullptr;
    VkSemaphore semaphore = VK_NULL_HANDLE;
    uint64_t value = 0;   // The last one the driver was asked to signal.
};
struct Chain {
    VkSwapchainKHR handle = VK_NULL_HANDLE;
    VkDevice device = VK_NULL_HANDLE;
    bool latency = false;
};

SRWLOCK g_lock = SRWLOCK_INIT;
std::vector<Device> g_devices;
std::vector<Chain> g_chains;

struct Lock {
    Lock() { AcquireSRWLockExclusive(&g_lock); }
    ~Lock() { ReleaseSRWLockExclusive(&g_lock); }
    Lock(const Lock&) = delete;
    Lock& operator=(const Lock&) = delete;
};

// Call with g_lock held.
Device* FindDevice(VkDevice device) {
    for (Device& d : g_devices) if (d.device == device) return &d;
    return nullptr;
}
Device* DeviceOf(VkSwapchainKHR swapchain, const Chain** found = nullptr) {
    for (const Chain& c : g_chains) {
        if (c.handle != swapchain) continue;
        if (found) *found = &c;
        return FindDevice(c.device);
    }
    return nullptr;
}

spikebuster::core::VulkanPacingPlan PlanFor(HMODULE loader, VkPhysicalDevice physical, const VkDeviceCreateInfo& info) {
    const auto properties = Load<PFN_vkGetPhysicalDeviceProperties>(loader, "vkGetPhysicalDeviceProperties");
    if (!properties || DeviceGroup(info)) return {};
    VkPhysicalDeviceProperties card{};
    properties(physical, &card);
    std::vector<VkExtensionProperties> list;
    if (card.vendorID == kNvidia) list = flatline::vulkan::Offered(loader, physical);
    std::vector<std::string_view> offered;
    for (const auto& e : list) offered.push_back(e.extensionName);
    const std::vector<std::string_view> game(info.ppEnabledExtensionNames, info.ppEnabledExtensionNames + info.enabledExtensionCount);
    return spikebuster::core::PlanVulkanPacing(game, offered, card.vendorID == kNvidia);
}

// The extension is on: its functions, and the semaphore the driver signals.
bool Prepare(HMODULE loader, Device& d) {
    const auto get = Load<PFN_vkGetDeviceProcAddr>(loader, "vkGetDeviceProcAddr");
    if (!get) return false;
    const auto create = reinterpret_cast<PFN_vkCreateSemaphore>(get(d.device, "vkCreateSemaphore"));
    d.setMode = reinterpret_cast<PFN_vkSetLatencySleepModeNV>(get(d.device, "vkSetLatencySleepModeNV"));
    d.sleep = reinterpret_cast<PFN_vkLatencySleepNV>(get(d.device, "vkLatencySleepNV"));
    d.wait = reinterpret_cast<PFN_vkWaitSemaphoresKHR>(get(d.device, "vkWaitSemaphoresKHR"));
    d.counter = reinterpret_cast<PFN_vkGetSemaphoreCounterValueKHR>(get(d.device, "vkGetSemaphoreCounterValueKHR"));
    d.destroySemaphore = reinterpret_cast<PFN_vkDestroySemaphore>(get(d.device, "vkDestroySemaphore"));
    if (!create || !d.setMode || !d.sleep || !d.wait || !d.counter || !d.destroySemaphore) return false;
    VkSemaphoreTypeCreateInfo timeline{VK_STRUCTURE_TYPE_SEMAPHORE_TYPE_CREATE_INFO};
    timeline.semaphoreType = VK_SEMAPHORE_TYPE_TIMELINE;
    VkSemaphoreCreateInfo semaphore{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
    semaphore.pNext = &timeline;
    return create(d.device, &semaphore, nullptr, &d.semaphore) == VK_SUCCESS;
}

} // namespace

VkResult CreateDevice(HMODULE loader, bool wanted, PFN_vkCreateDevice create, VkPhysicalDevice physical, const VkDeviceCreateInfo* info,
                      const VkAllocationCallbacks* allocator, VkDevice* device) {
    if (!wanted || !loader || !info || !device) return create(physical, info, allocator, device);   // No entry: LateLoad.
    Device d;
    const auto plan = PlanFor(loader, physical, *info);
    d.state = plan.state;
    VkResult r = VK_ERROR_INITIALIZATION_FAILED;
    if (plan.state == DriverPacingState::Active) {
        VkDeviceCreateInfo mine = *info;
        std::vector<const char*> names(info->ppEnabledExtensionNames, info->ppEnabledExtensionNames + info->enabledExtensionCount);
        names.insert(names.end(), plan.add.begin(), plan.add.end());
        mine.enabledExtensionCount = static_cast<uint32_t>(names.size());
        mine.ppEnabledExtensionNames = names.data();
        const TimelineSemaphores semaphores(mine);
        if (semaphores.Possible()) r = create(physical, &mine, allocator, device);
        if (r != VK_SUCCESS) d.state = DriverPacingState::Failed;
    }
    if (r != VK_SUCCESS) r = create(physical, info, allocator, device);
    if (r != VK_SUCCESS) return r;
    d.device = *device;
    if (d.state == DriverPacingState::Active && !Prepare(loader, d)) d.state = DriverPacingState::Failed;
    Lock lock;
    std::erase_if(g_devices, [&](const Device& old) { return old.device == d.device; });   // A device gone without a word.
    g_devices.push_back(d);
    return r;
}

void ForgetDevice(VkDevice device) {
    Lock lock;
    std::erase_if(g_chains, [&](const Chain& c) { return c.device == device; });
    if (const Device* d = FindDevice(device); d && d->semaphore) {
        // One the driver still has to signal may not be destroyed: it goes with the device.
        uint64_t reached = 0;
        if (d->counter(device, d->semaphore, &reached) == VK_SUCCESS && reached >= d->value) d->destroySemaphore(device, d->semaphore, nullptr);
    }
    std::erase_if(g_devices, [&](const Device& d) { return d.device == device; });
}

VkResult CreateSwapchain(PFN_vkCreateSwapchainKHR create, VkDevice device, VkSwapchainCreateInfoKHR& info, const VkAllocationCallbacks* allocator,
                         VkSwapchainKHR* swapchain) {
    bool latency = false;
    {
        Lock lock;
        const Device* d = FindDevice(device);
        latency = d && d->state == DriverPacingState::Active;
    }
    VkResult r = VK_ERROR_INITIALIZATION_FAILED;
    if (latency) {
        VkSwapchainLatencyCreateInfoNV low{VK_STRUCTURE_TYPE_SWAPCHAIN_LATENCY_CREATE_INFO_NV};
        low.pNext = info.pNext;
        low.latencyModeEnable = VK_TRUE;
        VkSwapchainCreateInfoKHR mine = info;
        mine.pNext = &low;
        r = create(device, &mine, allocator, swapchain);
        if (r != VK_SUCCESS) {
            latency = false;
            info.oldSwapchain = VK_NULL_HANDLE;
        }
    }
    if (r != VK_SUCCESS) r = create(device, &info, allocator, swapchain);
    if (r != VK_SUCCESS) return r;
    Lock lock;
    std::erase_if(g_chains, [&](const Chain& c) { return c.handle == *swapchain; });
    g_chains.push_back({*swapchain, device, latency});
    return r;
}

void ForgetSwapchain(VkSwapchainKHR swapchain) {
    Lock lock;
    std::erase_if(g_chains, [&](const Chain& c) { return c.handle == swapchain; });
}

DriverPacingState StateOf(VkSwapchainKHR swapchain) {
    Lock lock;
    const Chain* chain = nullptr;
    const Device* d = DeviceOf(swapchain, &chain);
    if (!d) return DriverPacingState::LateLoad;
    return d->state == DriverPacingState::Active && !chain->latency ? DriverPacingState::Failed : d->state;
}

bool SetMode(VkSwapchainKHR swapchain, bool on, uint32_t intervalUs) {
    Lock lock;
    const Device* d = DeviceOf(swapchain);
    if (!d || d->state != DriverPacingState::Active) return false;
    VkLatencySleepModeInfoNV mode{VK_STRUCTURE_TYPE_LATENCY_SLEEP_MODE_INFO_NV};
    mode.lowLatencyMode = VK_TRUE;
    mode.lowLatencyBoost = VK_FALSE;   // No forced max clocks: power and heat stay as they were.
    mode.minimumIntervalUs = intervalUs;
    return d->setMode(d->device, swapchain, on ? &mode : nullptr) == VK_SUCCESS;
}

DriverMode::Hold Sleep(VkSwapchainKHR swapchain, uint32_t timeoutMs) {
    Device d;
    {
        Lock lock;
        Device* found = DeviceOf(swapchain);
        if (!found || found->state != DriverPacingState::Active) return DriverMode::Hold::Refused;
        ++found->value;
        d = *found;
    }
    VkLatencySleepInfoNV sleep{VK_STRUCTURE_TYPE_LATENCY_SLEEP_INFO_NV};
    sleep.signalSemaphore = d.semaphore;
    sleep.value = d.value;
    if (d.sleep(d.device, swapchain, &sleep) != VK_SUCCESS) return DriverMode::Hold::Refused;
    VkSemaphoreWaitInfo wait{VK_STRUCTURE_TYPE_SEMAPHORE_WAIT_INFO};
    wait.semaphoreCount = 1;
    wait.pSemaphores = &d.semaphore;
    wait.pValues = &d.value;
    const VkResult r = d.wait(d.device, &wait, uint64_t{timeoutMs} * 1'000'000);
    return r == VK_SUCCESS ? DriverMode::Hold::LetGo : r == VK_TIMEOUT ? DriverMode::Hold::Late : DriverMode::Hold::Refused;
}

} // namespace flatline::nvsleep::vulkan
