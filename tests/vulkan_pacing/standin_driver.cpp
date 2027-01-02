// A Vulkan layer that plays an NVIDIA driver with VK_NV_low_latency2, for tools/wine-vulkan-pacing.sh: the session has no
// NVIDIA card. It checks what the extension asks of its caller, and holds a swap chain to the interval it was given.
// The interval picks the part it plays: 51 fps never lets the game go, 52 fps doesn't hold the cap, 53 fps refuses the mode.
// At vkDestroyDevice it adds a line to /tmp/flatline-standin.log. Its `shown` are the present modes the game's frames went up
// with, in order (0: at once, 2: with the refresh), for Hide tearing (tools/wine-loadcap.sh).
#include <vulkan/vulkan.h>
#include <vulkan/vk_layer.h>

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace {

using Clock = std::chrono::steady_clock;

// Wine makes instances and devices of its own next to the game's, so each has its own entry. A queue and its device share
// the loader's dispatch table, whose address is the first thing in both.
void* Key(const void* handle) { return *static_cast<void* const*>(handle); }

struct Instance { VkInstance handle; PFN_vkGetInstanceProcAddr next; };
struct Device {
    VkDevice handle;
    PFN_vkGetDeviceProcAddr next;
    bool pacing;
    std::map<VkSwapchainKHR, bool> chains;   // Made for low latency?
    VkSwapchainKHR on;                       // The one the mode is on for.
    uint32_t intervalUs;
    Clock::time_point last;
    std::thread signal;
    int sleeps, presents, sleepsSincePresent, twice, modes, offs, bad;
    std::map<VkSwapchainKHR, VkPresentModeKHR> modeOf;
    std::string shown;
    VkPresentModeKHR lastShown;

    template <typename T> T Next(const char* name) { return reinterpret_cast<T>(next(handle, name)); }
    bool Plays(double fps) const { return intervalUs == static_cast<uint32_t>(1e6 / fps + 0.5); }
};
std::mutex g_lock;
std::map<void*, Instance> g_instances;   // A physical device shares its instance's table.
std::map<void*, std::unique_ptr<Device>> g_devices;

Instance InstanceOf(const void* handle) { std::lock_guard lock(g_lock); return g_instances[Key(handle)]; }
Device& DeviceOf(const void* handle) { std::lock_guard lock(g_lock); return *g_devices[Key(handle)]; }

VkResult VKAPI_CALL CreateInstance(const VkInstanceCreateInfo* info, const VkAllocationCallbacks* allocator, VkInstance* instance) {
    auto* link = reinterpret_cast<VkLayerInstanceCreateInfo*>(const_cast<void*>(info->pNext));
    while (link && !(link->sType == VK_STRUCTURE_TYPE_LOADER_INSTANCE_CREATE_INFO && link->function == VK_LAYER_LINK_INFO)) link = reinterpret_cast<VkLayerInstanceCreateInfo*>(const_cast<void*>(link->pNext));
    if (!link) return VK_ERROR_INITIALIZATION_FAILED;
    const auto next = link->u.pLayerInfo->pfnNextGetInstanceProcAddr;
    link->u.pLayerInfo = link->u.pLayerInfo->pNext;
    const VkResult r = reinterpret_cast<PFN_vkCreateInstance>(next(nullptr, "vkCreateInstance"))(info, allocator, instance);
    if (r == VK_SUCCESS) { std::lock_guard lock(g_lock); g_instances[Key(*instance)] = {*instance, next}; }
    return r;
}

void VKAPI_CALL GetProperties(VkPhysicalDevice physical, VkPhysicalDeviceProperties* p) {
    const Instance i = InstanceOf(physical);
    reinterpret_cast<PFN_vkGetPhysicalDeviceProperties>(i.next(i.handle, "vkGetPhysicalDeviceProperties"))(physical, p);
    p->vendorID = 0x10DE;
}

VkResult VKAPI_CALL EnumerateExtensions(VkPhysicalDevice physical, const char* layer, uint32_t* count, VkExtensionProperties* list) {
    const Instance i = InstanceOf(physical);
    const auto next = reinterpret_cast<PFN_vkEnumerateDeviceExtensionProperties>(i.next(i.handle, "vkEnumerateDeviceExtensionProperties"));
    uint32_t n = 0;
    next(physical, nullptr, &n, nullptr);
    std::vector<VkExtensionProperties> all(n);
    next(physical, nullptr, &n, all.data());
    for (const char* name : {"VK_NV_low_latency2", "VK_KHR_present_id"}) {
        bool there = false;
        for (const auto& e : all) there = there || !strcmp(e.extensionName, name);
        if (there) continue;
        VkExtensionProperties e{};
        strcpy(e.extensionName, name);
        e.specVersion = 1;
        all.push_back(e);
    }
    (void)layer;
    if (!list) { *count = static_cast<uint32_t>(all.size()); return VK_SUCCESS; }
    const uint32_t room = *count;
    *count = std::min(room, static_cast<uint32_t>(all.size()));
    std::copy_n(all.begin(), *count, list);
    return room < all.size() ? VK_INCOMPLETE : VK_SUCCESS;
}

VkResult VKAPI_CALL CreateDevice(VkPhysicalDevice physical, const VkDeviceCreateInfo* info, const VkAllocationCallbacks* allocator, VkDevice* device) {
    bool pacing = false, presentId = false, timeline = false, feature = false;
    std::vector<const char*> names;
    for (uint32_t i = 0; i < info->enabledExtensionCount; ++i) {
        const std::string name = info->ppEnabledExtensionNames[i];
        if (name == "VK_NV_low_latency2") { pacing = true; continue; }
        if (name == "VK_KHR_present_id") { presentId = true; continue; }   // Mesa's software driver may not have it.
        if (name == "VK_KHR_timeline_semaphore") timeline = true;
        names.push_back(info->ppEnabledExtensionNames[i]);
    }
    VkLayerDeviceCreateInfo* link = nullptr;
    int features = 0;
    for (auto* n = static_cast<const VkBaseInStructure*>(info->pNext); n; n = n->pNext) {
        if (n->sType == VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES) { ++features; feature = feature || reinterpret_cast<const VkPhysicalDeviceVulkan12Features*>(n)->timelineSemaphore; }
        if (n->sType == VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_TIMELINE_SEMAPHORE_FEATURES) { ++features; feature = feature || reinterpret_cast<const VkPhysicalDeviceTimelineSemaphoreFeatures*>(n)->timelineSemaphore; }
        auto* l = reinterpret_cast<VkLayerDeviceCreateInfo*>(const_cast<VkBaseInStructure*>(n));
        if (!link && n->sType == VK_STRUCTURE_TYPE_LOADER_DEVICE_CREATE_INFO && l->function == VK_LAYER_LINK_INFO) link = l;
    }
    if (!link) return VK_ERROR_INITIALIZATION_FAILED;
    if (pacing && !(presentId && timeline && feature && features == 1)) return VK_ERROR_EXTENSION_NOT_PRESENT;
    const auto nextInstance = link->u.pLayerInfo->pfnNextGetInstanceProcAddr;
    const auto nextDevice = link->u.pLayerInfo->pfnNextGetDeviceProcAddr;
    link->u.pLayerInfo = link->u.pLayerInfo->pNext;
    VkDeviceCreateInfo mine = *info;
    mine.enabledExtensionCount = static_cast<uint32_t>(names.size());
    mine.ppEnabledExtensionNames = names.data();
    const VkResult r = reinterpret_cast<PFN_vkCreateDevice>(nextInstance(InstanceOf(physical).handle, "vkCreateDevice"))(physical, &mine, allocator, device);
    if (r != VK_SUCCESS) return r;
    auto d = std::make_unique<Device>();
    d->handle = *device;
    d->next = nextDevice;
    d->pacing = pacing;
    std::lock_guard lock(g_lock);
    g_devices[Key(*device)] = std::move(d);
    return r;
}

void VKAPI_CALL DestroyDevice(VkDevice device, const VkAllocationCallbacks* allocator) {
    Device& d = DeviceOf(device);
    if (d.signal.joinable()) d.signal.join();
    if (FILE* log = fopen("/tmp/flatline-standin.log", "a")) {
        fprintf(log, "pacing=%d modes=%d offs=%d sleeps=%d presents=%d shown=%s twice=%d bad=%d stillOn=%d\n", d.pacing, d.modes, d.offs, d.sleeps, d.presents, d.shown.c_str(), d.twice, d.bad, d.on != VK_NULL_HANDLE);
        fclose(log);
    }
    const auto destroy = d.Next<PFN_vkDestroyDevice>("vkDestroyDevice");
    {
        std::lock_guard lock(g_lock);
        g_devices.erase(Key(device));
    }
    destroy(device, allocator);
}

VkResult VKAPI_CALL CreateSwapchain(VkDevice device, const VkSwapchainCreateInfoKHR* info, const VkAllocationCallbacks* allocator, VkSwapchainKHR* swapchain) {
    Device& d = DeviceOf(device);
    bool latency = false;
    for (auto* n = static_cast<const VkBaseInStructure*>(info->pNext); n; n = n->pNext)
        if (n->sType == VK_STRUCTURE_TYPE_SWAPCHAIN_LATENCY_CREATE_INFO_NV) latency = reinterpret_cast<const VkSwapchainLatencyCreateInfoNV*>(n)->latencyModeEnable;
    const VkResult r = d.Next<PFN_vkCreateSwapchainKHR>("vkCreateSwapchainKHR")(device, info, allocator, swapchain);
    if (r == VK_SUCCESS) { d.chains[*swapchain] = latency; d.modeOf[*swapchain] = info->presentMode; }
    return r;
}

void VKAPI_CALL DestroySwapchain(VkDevice device, VkSwapchainKHR swapchain, const VkAllocationCallbacks* allocator) {
    Device& d = DeviceOf(device);
    d.chains.erase(swapchain);
    if (d.on == swapchain) { ++d.bad; d.on = VK_NULL_HANDLE; }   // Flatline turns its mode off first.
    d.Next<PFN_vkDestroySwapchainKHR>("vkDestroySwapchainKHR")(device, swapchain, allocator);
}

VkResult VKAPI_CALL QueuePresent(VkQueue queue, const VkPresentInfoKHR* info) {
    Device& d = DeviceOf(queue);
    ++d.presents;
    d.sleepsSincePresent = 0;
    VkPresentModeKHR& mode = d.modeOf[info->pSwapchains[0]];
    for (auto* n = static_cast<const VkBaseInStructure*>(info->pNext); n; n = n->pNext)
        if (n->sType == VK_STRUCTURE_TYPE_SWAPCHAIN_PRESENT_MODE_INFO_EXT) mode = reinterpret_cast<const VkSwapchainPresentModeInfoEXT*>(n)->pPresentModes[0];
    if (d.shown.empty() || mode != d.lastShown) d.shown += (d.shown.empty() ? "" : ".") + std::to_string(mode);
    d.lastShown = mode;
    return d.Next<PFN_vkQueuePresentKHR>("vkQueuePresentKHR")(queue, info);
}

VkResult VKAPI_CALL SetMode(VkDevice device, VkSwapchainKHR swapchain, const VkLatencySleepModeInfoNV* mode) {
    Device& d = DeviceOf(device);
    if (!d.pacing || !d.chains.count(swapchain) || !d.chains[swapchain]) { ++d.bad; return VK_ERROR_INITIALIZATION_FAILED; }
    if (!mode) { ++d.offs; d.on = VK_NULL_HANDLE; return VK_SUCCESS; }
    ++d.modes;
    d.intervalUs = mode->minimumIntervalUs;
    if (d.Plays(53)) return VK_ERROR_INITIALIZATION_FAILED;
    d.on = swapchain;
    return VK_SUCCESS;
}

VkResult VKAPI_CALL LatencySleep(VkDevice device, VkSwapchainKHR swapchain, const VkLatencySleepInfoNV* info) {
    Device& d = DeviceOf(device);
    if (d.on != swapchain || !info) { ++d.bad; return VK_ERROR_INITIALIZATION_FAILED; }
    ++d.sleeps;
    if (++d.sleepsSincePresent > 1) ++d.twice;
    if (d.signal.joinable()) d.signal.join();
    if (d.Plays(51)) return VK_SUCCESS;
    const auto due = d.Plays(52) ? Clock::now() : std::max(Clock::now(), d.last + std::chrono::microseconds(d.intervalUs));
    d.last = due;
    d.signal = std::thread([&d, device, due, semaphore = info->signalSemaphore, value = info->value] {
        std::this_thread::sleep_until(due);
        VkSemaphoreSignalInfo signal{VK_STRUCTURE_TYPE_SEMAPHORE_SIGNAL_INFO, nullptr, semaphore, value};
        d.Next<PFN_vkSignalSemaphoreKHR>("vkSignalSemaphoreKHR")(device, &signal);
    });
    return VK_SUCCESS;
}

PFN_vkVoidFunction Mine(const char* name) {
    static const std::map<std::string, PFN_vkVoidFunction> mine{
#define M(n, f) {n, reinterpret_cast<PFN_vkVoidFunction>(&f)}
        M("vkCreateInstance", CreateInstance), M("vkGetPhysicalDeviceProperties", GetProperties),
        M("vkEnumerateDeviceExtensionProperties", EnumerateExtensions), M("vkCreateDevice", CreateDevice), M("vkDestroyDevice", DestroyDevice),
        M("vkCreateSwapchainKHR", CreateSwapchain), M("vkDestroySwapchainKHR", DestroySwapchain), M("vkQueuePresentKHR", QueuePresent),
        M("vkSetLatencySleepModeNV", SetMode), M("vkLatencySleepNV", LatencySleep)};
#undef M
    const auto found = mine.find(name);
    return found == mine.end() ? nullptr : found->second;
}

} // namespace

extern "C" {
__attribute__((visibility("default"))) PFN_vkVoidFunction VKAPI_CALL vkGetDeviceProcAddr(VkDevice device, const char* name) {
    if (!strcmp(name, "vkGetDeviceProcAddr")) return reinterpret_cast<PFN_vkVoidFunction>(&vkGetDeviceProcAddr);
    if (const auto mine = Mine(name)) return mine;
    return DeviceOf(device).next(device, name);
}
__attribute__((visibility("default"))) PFN_vkVoidFunction VKAPI_CALL vkGetInstanceProcAddr(VkInstance instance, const char* name) {
    if (!strcmp(name, "vkGetInstanceProcAddr")) return reinterpret_cast<PFN_vkVoidFunction>(&vkGetInstanceProcAddr);
    if (!strcmp(name, "vkGetDeviceProcAddr")) return reinterpret_cast<PFN_vkVoidFunction>(&vkGetDeviceProcAddr);
    if (const auto mine = Mine(name)) return mine;
    return instance ? InstanceOf(instance).next(instance, name) : nullptr;
}
}
