// Flatline for Linux: the Vulkan layer that puts the limiter into a game (libFlatlineLayer.so).
//
// Windows games on Proton draw through DXVK or VKD3D-Proton, so they end up in Vulkan as native games do, and
// one layer covers DirectX 8 to 12 and Vulkan. Only the `flatline` command turns it on, for the game it starts.
// The layer changes nothing it passes on: it waits before vkQueuePresentKHR and notes the time.
#include "linux/limiter.h"

#include <cstdlib>
#include <cstring>
#include <mutex>
#include <unordered_map>

#include <vulkan/vk_layer.h>
#include <vulkan/vulkan.h>

#define FLATLINE_EXPORT extern "C" __attribute__((visibility("default")))

namespace {

using flatline::linux_app::Limiter;

Limiter& TheLimiter() {
    // Never destroyed: a game may still present while the process shuts down.
    static Limiter* const limiter = [] {
        const char* profile = std::getenv("FLATLINE_PROFILE");
        const char* frames = std::getenv("FLATLINE_FRAMES");
        return new Limiter(profile ? profile : "", frames ? frames : "");
    }();
    return *limiter;
}

struct InstanceCalls {
    VkInstance instance;
    PFN_vkGetInstanceProcAddr getProc;
    PFN_vkDestroyInstance destroy;
};
struct DeviceCalls {
    PFN_vkGetDeviceProcAddr getProc;
    PFN_vkDestroyDevice destroy;
    PFN_vkQueuePresentKHR present;
    PFN_vkCreateSwapchainKHR createSwapchain;
    PFN_vkDestroySwapchainKHR destroySwapchain;
};

// The loader gives an instance and its GPUs one dispatch table, and a device and its queues another. Its address
// is the first thing in each object, and the documented key for layers.
template <class Handle> void* Key(Handle handle) { return *reinterpret_cast<void**>(handle); }

// Never destroyed either, for the same reason.
std::mutex& g_lock = *new std::mutex;
auto& g_instances = *new std::unordered_map<void*, InstanceCalls>;
auto& g_devices = *new std::unordered_map<void*, DeviceCalls>;

template <class Map> typename Map::mapped_type Find(const Map& map, void* key) {
    const std::lock_guard hold(g_lock);
    const auto it = map.find(key);
    return it == map.end() ? typename Map::mapped_type{} : it->second;
}

// The link to the next layer or the driver, which the loader leaves in the create info.
template <class Link> Link* FindLink(const void* next, VkStructureType type) {
    auto* info = static_cast<Link*>(const_cast<void*>(next));
    while (info && !(info->sType == type && info->function == VK_LAYER_LINK_INFO))
        info = static_cast<Link*>(const_cast<void*>(info->pNext));
    return info;
}

VKAPI_ATTR VkResult VKAPI_CALL CreateInstance(const VkInstanceCreateInfo* info, const VkAllocationCallbacks* allocator, VkInstance* instance) {
    auto* link = FindLink<VkLayerInstanceCreateInfo>(info->pNext, VK_STRUCTURE_TYPE_LOADER_INSTANCE_CREATE_INFO);
    if (!link) return VK_ERROR_INITIALIZATION_FAILED;
    const auto getProc = link->u.pLayerInfo->pfnNextGetInstanceProcAddr;
    link->u.pLayerInfo = link->u.pLayerInfo->pNext;
    const auto create = reinterpret_cast<PFN_vkCreateInstance>(getProc(VK_NULL_HANDLE, "vkCreateInstance"));
    if (!create) return VK_ERROR_INITIALIZATION_FAILED;
    const VkResult result = create(info, allocator, instance);
    if (result != VK_SUCCESS) return result;
    const std::lock_guard hold(g_lock);
    g_instances[Key(*instance)] = {*instance, getProc, reinterpret_cast<PFN_vkDestroyInstance>(getProc(*instance, "vkDestroyInstance"))};
    return result;
}

VKAPI_ATTR void VKAPI_CALL DestroyInstance(VkInstance instance, const VkAllocationCallbacks* allocator) {
    if (!instance) return;
    void* const key = Key(instance);
    const auto calls = Find(g_instances, key);
    {
        const std::lock_guard hold(g_lock);
        g_instances.erase(key);
    }
    if (calls.destroy) calls.destroy(instance, allocator);
}

VKAPI_ATTR VkResult VKAPI_CALL CreateDevice(VkPhysicalDevice gpu, const VkDeviceCreateInfo* info, const VkAllocationCallbacks* allocator, VkDevice* device) {
    auto* link = FindLink<VkLayerDeviceCreateInfo>(info->pNext, VK_STRUCTURE_TYPE_LOADER_DEVICE_CREATE_INFO);
    if (!link) return VK_ERROR_INITIALIZATION_FAILED;
    const auto getInstanceProc = link->u.pLayerInfo->pfnNextGetInstanceProcAddr;
    const auto getProc = link->u.pLayerInfo->pfnNextGetDeviceProcAddr;
    link->u.pLayerInfo = link->u.pLayerInfo->pNext;
    const auto create = reinterpret_cast<PFN_vkCreateDevice>(getInstanceProc(Find(g_instances, Key(gpu)).instance, "vkCreateDevice"));
    if (!create) return VK_ERROR_INITIALIZATION_FAILED;
    const VkResult result = create(gpu, info, allocator, device);
    if (result != VK_SUCCESS) return result;
    const std::lock_guard hold(g_lock);
    g_devices[Key(*device)] = {getProc, reinterpret_cast<PFN_vkDestroyDevice>(getProc(*device, "vkDestroyDevice")),
                               reinterpret_cast<PFN_vkQueuePresentKHR>(getProc(*device, "vkQueuePresentKHR")),
                               reinterpret_cast<PFN_vkCreateSwapchainKHR>(getProc(*device, "vkCreateSwapchainKHR")),
                               reinterpret_cast<PFN_vkDestroySwapchainKHR>(getProc(*device, "vkDestroySwapchainKHR"))};
    return result;
}

VKAPI_ATTR void VKAPI_CALL DestroyDevice(VkDevice device, const VkAllocationCallbacks* allocator) {
    if (!device) return;
    void* const key = Key(device);
    const auto calls = Find(g_devices, key);
    {
        const std::lock_guard hold(g_lock);
        g_devices.erase(key);
    }
    if (calls.destroy) calls.destroy(device, allocator);
}

VKAPI_ATTR VkResult VKAPI_CALL QueuePresent(VkQueue queue, const VkPresentInfoKHR* info) {
    if (info->swapchainCount > 0) TheLimiter().BeforePresent((uint64_t)info->pSwapchains[0]);
    return Find(g_devices, Key(queue)).present(queue, info);
}

// A new size, fullscreen or V-Sync gives the game a new swapchain. The limiter follows it at once.
VKAPI_ATTR VkResult VKAPI_CALL CreateSwapchain(VkDevice device, const VkSwapchainCreateInfoKHR* info, const VkAllocationCallbacks* allocator, VkSwapchainKHR* chain) {
    const VkResult result = Find(g_devices, Key(device)).createSwapchain(device, info, allocator, chain);
    if (result == VK_SUCCESS) TheLimiter().ChainReplaced((uint64_t)info->oldSwapchain, (uint64_t)*chain);
    return result;
}

VKAPI_ATTR void VKAPI_CALL DestroySwapchain(VkDevice device, VkSwapchainKHR chain, const VkAllocationCallbacks* allocator) {
    TheLimiter().ChainReplaced((uint64_t)chain, 0);
    Find(g_devices, Key(device)).destroySwapchain(device, chain, allocator);
}

// Ours in place of the next layer's, for the calls of the swapchain extension.
PFN_vkVoidFunction SwapchainCall(const char* name) {
    if (!std::strcmp(name, "vkQueuePresentKHR")) return reinterpret_cast<PFN_vkVoidFunction>(QueuePresent);
    if (!std::strcmp(name, "vkCreateSwapchainKHR")) return reinterpret_cast<PFN_vkVoidFunction>(CreateSwapchain);
    if (!std::strcmp(name, "vkDestroySwapchainKHR")) return reinterpret_cast<PFN_vkVoidFunction>(DestroySwapchain);
    return nullptr;
}

VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL GetDeviceProc(VkDevice device, const char* name) {
    if (!std::strcmp(name, "vkGetDeviceProcAddr")) return reinterpret_cast<PFN_vkVoidFunction>(GetDeviceProc);
    if (!std::strcmp(name, "vkDestroyDevice")) return reinterpret_cast<PFN_vkVoidFunction>(DestroyDevice);
    const auto calls = Find(g_devices, Key(device));
    if (!calls.getProc) return nullptr;
    const auto next = calls.getProc(device, name);
    // Null when the game didn't ask for windows on this device: it must stay null.
    const auto ours = next ? SwapchainCall(name) : nullptr;
    return ours ? ours : next;
}

VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL GetInstanceProc(VkInstance instance, const char* name) {
    if (!std::strcmp(name, "vkGetInstanceProcAddr")) return reinterpret_cast<PFN_vkVoidFunction>(GetInstanceProc);
    if (!std::strcmp(name, "vkCreateInstance")) return reinterpret_cast<PFN_vkVoidFunction>(CreateInstance);
    if (!instance) return nullptr;
    if (!std::strcmp(name, "vkDestroyInstance")) return reinterpret_cast<PFN_vkVoidFunction>(DestroyInstance);
    if (!std::strcmp(name, "vkCreateDevice")) return reinterpret_cast<PFN_vkVoidFunction>(CreateDevice);
    if (!std::strcmp(name, "vkGetDeviceProcAddr")) return reinterpret_cast<PFN_vkVoidFunction>(GetDeviceProc);
    if (!std::strcmp(name, "vkDestroyDevice")) return reinterpret_cast<PFN_vkVoidFunction>(DestroyDevice);
    const auto calls = Find(g_instances, Key(instance));
    if (!calls.getProc) return nullptr;
    const auto next = calls.getProc(instance, name);
    const auto ours = next ? SwapchainCall(name) : nullptr;
    return ours ? ours : next;
}

} // namespace

FLATLINE_EXPORT VKAPI_ATTR VkResult VKAPI_CALL vkNegotiateLoaderLayerInterfaceVersion(VkNegotiateLayerInterface* version) {
    if (!version || version->sType != LAYER_NEGOTIATE_INTERFACE_STRUCT || version->loaderLayerInterfaceVersion < 2)
        return VK_ERROR_INITIALIZATION_FAILED;
    version->loaderLayerInterfaceVersion = 2;
    version->pfnGetInstanceProcAddr = GetInstanceProc;
    version->pfnGetDeviceProcAddr = GetDeviceProc;
    version->pfnGetPhysicalDeviceProcAddr = nullptr;
    return VK_SUCCESS;
}
