#include "pacer/nv_sleep.h"
#include "pacer/d3d_device.h"
#include "pacer/motion_dxgi.h"
#include "pacer/nv_sleep_nvapi.h"
#include "pacer/nv_sleep_vulkan.h"

#include <d3d11.h>
#include <d3d12.h>

#include <algorithm>

namespace flatline::nvsleep {

using spikebuster::core::DriverMode;
using spikebuster::core::DriverPacingRequest;
using spikebuster::core::DriverPacingState;

namespace {

SRWLOCK g_lock = SRWLOCK_INIT;
void* g_swapChain = nullptr;      // The swap chain the device came from (compared only, not referenced).
IUnknown* g_device = nullptr;     // The game's Direct3D device, referenced unless g_isD3D9.
bool g_isD3D9 = false;
VkSwapchainKHR g_vulkan = VK_NULL_HANDLE;   // Or the game's Vulkan swap chain.
DriverMode g_mode;                // The driver's mode on that device or swap chain.

struct Driver final : DriverMode::Driver {
    bool SetMode(bool on, uint32_t intervalUs) override {
        return g_vulkan ? vulkan::SetMode(g_vulkan, on, intervalUs) : g_device && nvapi::SetMode(g_device, on, intervalUs);
    }
    // In Vulkan that is known from the game's device (vulkan::StateOf).
    bool GameSleeps() override { return !g_vulkan && nvapi::GameSleeps(g_device); }
} g_driver;

// `gone`: the device is no more, and the driver's mode with it.
void DropDeviceLocked(bool gone = false) {
    g_mode.Forget(gone || g_isD3D9 ? nullptr : &g_driver);
    if (g_device && !g_isD3D9) g_device->Release();
    g_device = nullptr;
    g_isD3D9 = false;
    g_swapChain = nullptr;
    g_vulkan = VK_NULL_HANDLE;
}

// Active: the driver can be asked about what the game presents with.
DriverPacingState TargetStateLocked() {
    if (g_vulkan) return vulkan::StateOf(g_vulkan);
    if (!g_device) return DriverPacingState::NotSupported;
    return nvapi::Ready() ? DriverPacingState::Active : DriverPacingState::NotNvidia;
}

// The swap chain's Direct3D 10 or 11 device, or the Direct3D 12 device of its queue. Referenced.
IUnknown* DeviceOf(IDXGISwapChain* swapChain) {
    IUnknown* device = nullptr;
    if (ID3D11Device* d3d11 = Direct3D11Device(swapChain)) return d3d11;
    if (SUCCEEDED(swapChain->GetDevice(kIidD3D10Device, reinterpret_cast<void**>(&device))) && device) return device;
    ID3D12CommandQueue* queue = nullptr;
    if (FAILED(swapChain->GetDevice(__uuidof(ID3D12CommandQueue), reinterpret_cast<void**>(&queue))) || !queue) {
        // Most Direct3D 12 swap chains don't hand out their queue: the last one the game submitted to.
        queue = flatline::motion::LastQueue();
        if (queue) queue->AddRef();
    }
    if (!queue) return nullptr;
    ID3D12Device* dev12 = nullptr;
    queue->GetDevice(__uuidof(ID3D12Device), reinterpret_cast<void**>(&dev12));
    queue->Release();
    return dev12;
}

} // namespace

void NoteSwapChain(IDXGISwapChain* swapChain) {
    if (!swapChain) return;
    AcquireSRWLockExclusive(&g_lock);
    // A swap chain without a usable device yet (a Direct3D 12 game before its first
    // submit is seen) is asked again every 120 frames, not on every frame.
    static uint32_t retry = 0;
    if (swapChain != g_swapChain || (!g_device && ++retry % 120 == 0)) {
        DropDeviceLocked();
        g_device = DeviceOf(swapChain);
        g_swapChain = swapChain;
    }
    ReleaseSRWLockExclusive(&g_lock);
}

void NoteDeviceD3D9(IDirect3DDevice9* device) {
    AcquireSRWLockExclusive(&g_lock);
    if (device != g_device) {
        DropDeviceLocked();
        g_device = device;
        g_isD3D9 = device != nullptr;
    }
    ReleaseSRWLockExclusive(&g_lock);
}

void ForgetD3D9(IUnknown* device) {
    AcquireSRWLockExclusive(&g_lock);
    if (g_isD3D9 && g_device == device) DropDeviceLocked(true);
    ReleaseSRWLockExclusive(&g_lock);
}

void NoteVulkan(VkSwapchainKHR swapchain) {
    AcquireSRWLockExclusive(&g_lock);
    if (swapchain != g_vulkan) {
        DropDeviceLocked();
        g_vulkan = swapchain;
    }
    ReleaseSRWLockExclusive(&g_lock);
}

void ForgetVulkan(VkSwapchainKHR swapchain) {
    AcquireSRWLockExclusive(&g_lock);
    if (g_vulkan && g_vulkan == swapchain) DropDeviceLocked();
    ReleaseSRWLockExclusive(&g_lock);
    vulkan::ForgetSwapchain(swapchain);
}

void Forget() {
    AcquireSRWLockExclusive(&g_lock);
    DropDeviceLocked();
    ReleaseSRWLockExclusive(&g_lock);
}

bool Active() { return g_mode.Active(); }

bool AfterPresent(DriverPacingRequest request, uint32_t intervalUs, double frameUs, DriverPacingState& state) {
    AcquireSRWLockExclusive(&g_lock);
    bool sleep = false;
    const auto target = request == DriverPacingRequest::On && intervalUs ? TargetStateLocked() : DriverPacingState::Active;
    if (target == DriverPacingState::Active) {
        sleep = g_mode.OnFrame(g_driver, request, intervalUs, frameUs, state);
    } else {
        g_mode.TurnOff(nullptr);
        state = target;
    }
    IUnknown* device = sleep ? g_device : nullptr;
    const VkSwapchainKHR swapchain = sleep ? g_vulkan : VK_NULL_HANDLE;
    const bool hold = device && !g_isD3D9;
    if (hold) device->AddRef();
    ReleaseSRWLockExclusive(&g_lock);
    // Outside the lock: the driver may wait here for up to a frame.
    if (device) {
        nvapi::Sleep(device);
        if (hold) device->Release();
    } else if (swapchain) {
        const auto hold = vulkan::Sleep(swapchain, std::max(100u, intervalUs / 1000 * 2));
        AcquireSRWLockExclusive(&g_lock);
        if (g_vulkan == swapchain) g_mode.Held(g_driver, hold);
        ReleaseSRWLockExclusive(&g_lock);
    }
    return sleep;
}

} // namespace flatline::nvsleep
