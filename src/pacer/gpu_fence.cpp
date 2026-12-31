#include "pacer/gpu_fence.h"
#include "pacer/d3d_device.h"
#include "pacer/motion_dxgi.h"
#include "pacer/motion_vulkan.h"

#include <d3d10_1.h>
#include <d3d11_4.h>
#include <d3d12.h>

#include <atomic>

namespace flatline::gpufence {
namespace {

template <typename T> void SafeRelease(T*& p) { if (p) { p->Release(); p = nullptr; } }

int64_t Qpc() {
    LARGE_INTEGER value{};
    QueryPerformanceCounter(&value);
    return value.QuadPart;
}

SRWLOCK g_lock = SRWLOCK_INIT;

struct State {
    void* swapChain = nullptr;        // Not referenced: only compared.
    IUnknown* device = nullptr;       // Identity of the device behind it (referenced through the objects below).
    bool tried = false;               // Setup ran for this swap chain and device (it may have failed).
    // Direct3D 11.
    ID3D11DeviceContext4* context = nullptr;
    ID3D11Fence* fence11 = nullptr;
    // Direct3D 12.
    ID3D12CommandQueue* queue = nullptr;
    ID3D12Fence* fence12 = nullptr;
    HANDLE event = nullptr;
    HANDLE newestEvent = nullptr;     // NewestDoneEvent().
    uint64_t marked = 0;              // Value of the newest frame's signal.
} g_state;

// The markers that can only be asked (1.95), one per frame, used in turn.
enum class Api { None, D3D9, D3D10, OpenGl, Vulkan };
using GlSync = void*;
struct GlFunctions {
    GlSync(APIENTRY* fenceSync)(unsigned, unsigned) = nullptr;
    void(APIENTRY* deleteSync)(GlSync) = nullptr;
    unsigned(APIENTRY* clientWaitSync)(GlSync, unsigned, uint64_t) = nullptr;
    void(APIENTRY* flush)() = nullptr;
    HGLRC(WINAPI* currentContext)() = nullptr;
    PROC(WINAPI* getProc)(LPCSTR) = nullptr;
};
constexpr unsigned kGlGpuCommandsComplete = 0x9117, kGlTimeoutExpired = 0x911B;

constexpr uint64_t kMarkers = 8;          // More frames than any game keeps waiting.
struct Marker {
    IDirect3DQuery9* d3d9 = nullptr;
    ID3D10Query* d3d10 = nullptr;
    GlSync gl = nullptr;
    VkFence vk = VK_NULL_HANDLE;
};
struct Ring {
    Api api = Api::None;                  // None: nothing set up, or `key` can't be asked.
    void* key = nullptr;                  // The game's device, context or queue. Not referenced.
    ID3D10Device* d3d10 = nullptr;        // Alive through the queries.
    motion::vulkan::QueueInfo vk;
    Marker markers[kMarkers];
    uint64_t marked = 0, done = 0;
    bool skipped = false;                 // The newest frame found no free marker: the GPU is that far behind.
} g_ring;
GlFunctions g_gl;
std::atomic<IUnknown*> g_d3d9Device{};    // For D3D9Refs, asked on every Release of a device.
std::atomic<ULONG> g_d3d9Refs{};

bool MarkerDone(Marker& marker) {
    switch (g_ring.api) {
    case Api::D3D9: return marker.d3d9->GetData(nullptr, 0, D3DGETDATA_FLUSH) != S_FALSE;   // An error (device lost): nothing to wait for.
    case Api::D3D10: return marker.d3d10->GetData(nullptr, 0, D3D10_ASYNC_GETDATA_DONOTFLUSH) != S_FALSE;
    case Api::OpenGl:
        if (g_gl.clientWaitSync(marker.gl, 0, 0) == kGlTimeoutExpired) return false;
        g_gl.deleteSync(marker.gl);
        marker.gl = nullptr;
        return true;
    case Api::Vulkan: return g_ring.vk.waitForFences(g_ring.vk.device, 1, &marker.vk, VK_TRUE, 0) != VK_TIMEOUT;
    default: return true;
    }
}

Marker& MarkerOf(uint64_t frame) { return g_ring.markers[frame % kMarkers]; }

int RingPendingLocked() {
    while (g_ring.done < g_ring.marked && MarkerDone(MarkerOf(g_ring.done + 1))) ++g_ring.done;
    return static_cast<int>(g_ring.marked - g_ring.done) + (g_ring.skipped ? 1 : 0);
}

void ReleaseRingLocked() {
    g_d3d9Refs = 0;   // First: releasing a query may come back through the device's Release.
    g_d3d9Device = nullptr;
    const bool glHere = g_ring.api == Api::OpenGl && g_gl.currentContext() == g_ring.key;   // Else the context is gone, and these with it.
    uint64_t patience = 100'000'000;   // Nanoseconds, once: a stuck GPU stalls nothing for long.
    for (Marker& marker : g_ring.markers) {
        SafeRelease(marker.d3d9);
        SafeRelease(marker.d3d10);
        if (marker.gl && glHere) g_gl.deleteSync(marker.gl);
        // A fence in use must not be destroyed: one the GPU never reaches is left behind.
        if (!marker.vk) continue;
        if (g_ring.vk.waitForFences(g_ring.vk.device, 1, &marker.vk, VK_TRUE, patience) != VK_TIMEOUT) g_ring.vk.destroyFence(g_ring.vk.device, marker.vk, nullptr);
        else patience = 0;
    }
    g_ring = {};
}

// Another device, context or queue than the last frame's: starts over. True when `key` must be set up.
bool NewRingLocked(void* key) {
    if (g_ring.key == key) return false;
    ReleaseRingLocked();
    g_ring.key = key;
    return true;
}

// Marks the frame with the next free marker. `issue` returns false when the API refused.
template <typename Issue> bool MarkRingLocked(Issue issue) {
    if (g_ring.api == Api::None) return false;
    g_ring.skipped = false;
    if (RingPendingLocked() >= static_cast<int>(kMarkers)) { g_ring.skipped = true; return true; }
    if (!issue(MarkerOf(g_ring.marked + 1))) return false;
    ++g_ring.marked;
    return true;
}

ULONG RefsOf(IUnknown* object) {
    object->AddRef();
    return object->Release();
}

void ReleaseLocked() {
    SafeRelease(g_state.fence11);
    SafeRelease(g_state.context);
    SafeRelease(g_state.fence12);
    SafeRelease(g_state.queue);
    g_state.swapChain = nullptr;
    g_state.device = nullptr;
    g_state.tried = false;
    g_state.marked = 0;
}

bool IsDirectQueue(ID3D12CommandQueue* queue) {
    const D3D12_COMMAND_QUEUE_DESC desc = queue->GetDesc();
    return desc.Type == D3D12_COMMAND_LIST_TYPE_DIRECT;
}

bool HasFenceLocked() { return g_state.fence11 || g_state.fence12; }

bool MarkD3D10Locked(ID3D10Device* device) {
    if (NewRingLocked(device)) {
        D3D10_QUERY_DESC desc{D3D10_QUERY_EVENT, 0};
        bool ok = true;
        for (Marker& marker : g_ring.markers) ok = ok && SUCCEEDED(device->CreateQuery(&desc, &marker.d3d10));
        if (ok) { g_ring.api = Api::D3D10; g_ring.d3d10 = device; }
    }
    return MarkRingLocked([](Marker& marker) {
        marker.d3d10->End();
        g_ring.d3d10->Flush();
        return true;
    });
}

uint64_t CompletedLocked() {
    if (g_state.fence11) return g_state.fence11->GetCompletedValue();
    if (g_state.fence12) return g_state.fence12->GetCompletedValue();
    return UINT64_MAX;
}

// The swap chain's device: its Direct3D 11 device, or (Direct3D 12) its command queue. Referenced.
IUnknown* DeviceOf(IDXGISwapChain* swapChain, bool& d3d12) {
    IUnknown* device = nullptr;
    d3d12 = false;
    if (ID3D11Device* d3d11 = Direct3D11Device(swapChain)) return d3d11;
    if (SUCCEEDED(swapChain->GetDevice(__uuidof(ID3D12CommandQueue), reinterpret_cast<void**>(&device))) && device) { d3d12 = true; return device; }
    // Most Direct3D 12 swap chains don't hand out their queue: use the last
    // queue this thread submitted work to (the hooked ExecuteCommandLists).
    if (ID3D12CommandQueue* queue = flatline::motion::LastQueue()) {
        queue->AddRef();
        d3d12 = true;
        return queue;
    }
    return nullptr;
}

void SetUpLocked(IDXGISwapChain* swapChain, IUnknown* device, bool d3d12) {
    g_state.swapChain = swapChain;
    g_state.device = device;
    g_state.tried = true;
    if (!g_state.event) g_state.event = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    if (!g_state.event) return;
    if (d3d12) {
        auto* queue = static_cast<ID3D12CommandQueue*>(device);
        D3D12_COMMAND_QUEUE_DESC desc = queue->GetDesc();
        if (desc.Type != D3D12_COMMAND_LIST_TYPE_DIRECT) return;
        ID3D12Device* dev = nullptr;
        if (FAILED(queue->GetDevice(__uuidof(ID3D12Device), reinterpret_cast<void**>(&dev))) || !dev) return;
        ID3D12Fence* fence = nullptr;
        const HRESULT hr = dev->CreateFence(0, D3D12_FENCE_FLAG_NONE, __uuidof(ID3D12Fence), reinterpret_cast<void**>(&fence));
        dev->Release();
        if (FAILED(hr) || !fence) return;
        queue->AddRef();
        g_state.queue = queue;
        g_state.fence12 = fence;
        return;
    }
    auto* dev11 = static_cast<ID3D11Device*>(device);
    ID3D11Device5* dev5 = nullptr;
    if (FAILED(dev11->QueryInterface(__uuidof(ID3D11Device5), reinterpret_cast<void**>(&dev5))) || !dev5) return;
    ID3D11DeviceContext* immediate = nullptr;
    dev11->GetImmediateContext(&immediate);
    ID3D11DeviceContext4* context = nullptr;
    if (immediate) {
        immediate->QueryInterface(__uuidof(ID3D11DeviceContext4), reinterpret_cast<void**>(&context));
        immediate->Release();
    }
    ID3D11Fence* fence = nullptr;
    if (context) dev5->CreateFence(0, D3D11_FENCE_FLAG_NONE, __uuidof(ID3D11Fence), reinterpret_cast<void**>(&fence));
    dev5->Release();
    if (!context || !fence) { SafeRelease(context); SafeRelease(fence); return; }
    g_state.context = context;
    g_state.fence11 = fence;
}

} // namespace

bool MarkFrame(IDXGISwapChain* swapChain, bool submit) {
    if (!swapChain) return false;
    // Direct3D 10 (1.95): its device answers for Direct3D 11 too, and a Direct3D 11 one may answer for 10
    // (HDR fixes, SDR to HDR): Direct3D11Device tells them apart.
    ID3D11Device* d3d11 = Direct3D11Device(swapChain);
    if (d3d11) d3d11->Release();
    ID3D10Device* d3d10 = nullptr;
    if (!d3d11 && SUCCEEDED(swapChain->GetDevice(__uuidof(ID3D10Device), reinterpret_cast<void**>(&d3d10))) && d3d10) {
        AcquireSRWLockExclusive(&g_lock);
        ReleaseLocked();
        const bool marked = MarkD3D10Locked(d3d10);
        ReleaseSRWLockExclusive(&g_lock);
        d3d10->Release();
        return marked;
    }
    bool d3d12 = false;
    IUnknown* device = DeviceOf(swapChain, d3d12);   // Referenced; released below.
    AcquireSRWLockExclusive(&g_lock);
    if (g_ring.key) ReleaseRingLocked();
    // A Direct3D 12 frame whose last submit went to a copy or compute queue:
    // keep the direct queue already set up for this swap chain.
    const bool keep = g_state.swapChain == swapChain && HasFenceLocked() && g_state.queue && device && device != g_state.device &&
                      d3d12 && !IsDirectQueue(static_cast<ID3D12CommandQueue*>(device));
    if (!keep && (g_state.swapChain != swapChain || g_state.device != device)) {
        ReleaseLocked();
        if (device) SetUpLocked(swapChain, device, d3d12);
    }
    bool ok = false;
    if (g_state.fence11) {
        g_state.context->Signal(g_state.fence11, ++g_state.marked);
        if (submit) g_state.context->Flush();
        ok = true;
    } else if (g_state.fence12) {
        ok = SUCCEEDED(g_state.queue->Signal(g_state.fence12, g_state.marked + 1));
        if (ok) ++g_state.marked;
    }
    ReleaseSRWLockExclusive(&g_lock);
    if (device) device->Release();
    return ok;
}

bool MarkFrameD3D9(IDirect3DDevice9* device) {
    if (!device) return false;
    AcquireSRWLockExclusive(&g_lock);
    ReleaseLocked();
    if (NewRingLocked(device)) {
        const ULONG before = RefsOf(device);
        bool ok = true;
        for (Marker& marker : g_ring.markers) ok = ok && SUCCEEDED(device->CreateQuery(D3DQUERYTYPE_EVENT, &marker.d3d9));
        if (ok) g_ring.api = Api::D3D9;
        const ULONG after = RefsOf(device);
        g_d3d9Refs = after > before ? after - before : 0;
        g_d3d9Device = device;
    }
    const bool marked = MarkRingLocked([](Marker& marker) {
        if (FAILED(marker.d3d9->Issue(D3DISSUE_END))) return false;
        marker.d3d9->GetData(nullptr, 0, D3DGETDATA_FLUSH);
        return true;
    });
    ReleaseSRWLockExclusive(&g_lock);
    return marked;
}

bool MarkFrameGl() {
    AcquireSRWLockExclusive(&g_lock);
    ReleaseLocked();
    if (!g_gl.currentContext) {
        if (HMODULE gl = GetModuleHandleW(L"opengl32.dll")) {
            g_gl.getProc = reinterpret_cast<decltype(g_gl.getProc)>(reinterpret_cast<void*>(GetProcAddress(gl, "wglGetProcAddress")));
            g_gl.flush = reinterpret_cast<decltype(g_gl.flush)>(reinterpret_cast<void*>(GetProcAddress(gl, "glFlush")));
            g_gl.currentContext = reinterpret_cast<decltype(g_gl.currentContext)>(reinterpret_cast<void*>(GetProcAddress(gl, "wglGetCurrentContext")));
        }
    }
    HGLRC context = g_gl.currentContext && g_gl.getProc && g_gl.flush ? g_gl.currentContext() : nullptr;
    bool marked = false;
    if (context) {
        if (NewRingLocked(context)) {
            // Each context may come from another driver, with functions of its own.
            const auto load = [](auto& fn, const char* name) { fn = reinterpret_cast<std::remove_reference_t<decltype(fn)>>(reinterpret_cast<void*>(g_gl.getProc(name))); };
            load(g_gl.fenceSync, "glFenceSync");
            load(g_gl.deleteSync, "glDeleteSync");
            load(g_gl.clientWaitSync, "glClientWaitSync");
            if (g_gl.fenceSync && g_gl.deleteSync && g_gl.clientWaitSync) g_ring.api = Api::OpenGl;
        }
        marked = MarkRingLocked([](Marker& marker) {
            marker.gl = g_gl.fenceSync(kGlGpuCommandsComplete, 0);
            if (!marker.gl) return false;
            g_gl.flush();
            return true;
        });
    }
    ReleaseSRWLockExclusive(&g_lock);
    return marked;
}

VulkanMark MarkFrameVulkan(VkQueue queue) {
    AcquireSRWLockExclusive(&g_lock);
    ReleaseLocked();
    VulkanMark result = VulkanMark::NoSignal;
    if (g_ring.key != queue) {
        motion::vulkan::QueueInfo info;
        if (!motion::vulkan::FindQueue(queue, info)) result = VulkanMark::LateLoad;   // Asked again next frame.
        else {
            NewRingLocked(queue);
            g_ring.vk = info;
            // An empty submit's fence comes after all the queue got before it. On a queue that can't
            // draw, the frame was made elsewhere, and this would say it is done too early.
            bool ok = (info.flags & VK_QUEUE_GRAPHICS_BIT) != 0;
            VkFenceCreateInfo create{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
            create.flags = VK_FENCE_CREATE_SIGNALED_BIT;   // Never waited for in vain on release.
            for (Marker& marker : g_ring.markers) ok = ok && info.createFence(info.device, &create, nullptr, &marker.vk) == VK_SUCCESS;
            if (ok) g_ring.api = Api::Vulkan;
        }
    }
    // The game keeps other threads off this queue while it presents on it.
    if (g_ring.key == queue && MarkRingLocked([queue](Marker& marker) {
            if (g_ring.vk.resetFences(g_ring.vk.device, 1, &marker.vk) != VK_SUCCESS) return false;
            if (g_ring.vk.queueSubmit(queue, 0, nullptr, marker.vk) == VK_SUCCESS) return true;
            // Refused: a fence that will never signal. Nothing uses it, so it can go.
            g_ring.vk.destroyFence(g_ring.vk.device, marker.vk, nullptr);
            marker.vk = VK_NULL_HANDLE;
            g_ring.api = Api::None;
            return false;
        })) result = VulkanMark::Marked;
    ReleaseSRWLockExclusive(&g_lock);
    return result;
}

bool Supported() {
    AcquireSRWLockShared(&g_lock);
    const bool ok = HasFenceLocked() || g_ring.api != Api::None;
    ReleaseSRWLockShared(&g_lock);
    return ok;
}

int Pending() {
    AcquireSRWLockExclusive(&g_lock);   // The markers are counted off as they are found done.
    int pending = -1;
    if (g_ring.api != Api::None) pending = RingPendingLocked();
    else if (HasFenceLocked()) {
        const uint64_t done = CompletedLocked();
        pending = done == UINT64_MAX || done >= g_state.marked ? 0 : static_cast<int>(g_state.marked - done);   // UINT64_MAX: device removed.
    }
    ReleaseSRWLockExclusive(&g_lock);
    return pending;
}

HANDLE NewestDoneEvent() {
    AcquireSRWLockExclusive(&g_lock);
    HRESULT hr = E_FAIL;
    if (HasFenceLocked() && g_state.marked) {
        if (!g_state.newestEvent) g_state.newestEvent = CreateEventW(nullptr, FALSE, FALSE, nullptr);
        if (g_state.newestEvent) {
            ResetEvent(g_state.newestEvent);
            if (g_state.fence11) hr = g_state.fence11->SetEventOnCompletion(g_state.marked, g_state.newestEvent);
            else hr = g_state.fence12->SetEventOnCompletion(g_state.marked, g_state.newestEvent);
        }
    }
    HANDLE event = SUCCEEDED(hr) ? g_state.newestEvent : nullptr;
    ReleaseSRWLockExclusive(&g_lock);
    return event;
}

bool NewestDone() { return Pending() == 0; }

bool WaitAllButNewest(DWORD timeoutMs, int64_t& doneQpc, void (*nap)()) {
    AcquireSRWLockExclusive(&g_lock);
    if (g_ring.api != Api::None) {
        const ULONGLONG give = GetTickCount64() + timeoutMs;
        int pending = RingPendingLocked();
        if (pending <= 1) { ReleaseSRWLockExclusive(&g_lock); return false; }
        while (pending > 1 && GetTickCount64() < give) {
            ReleaseSRWLockExclusive(&g_lock);
            nap();
            AcquireSRWLockExclusive(&g_lock);
            pending = g_ring.api != Api::None ? RingPendingLocked() : 0;
        }
        ReleaseSRWLockExclusive(&g_lock);
        if (pending > 1) return false;
        doneQpc = Qpc();
        return true;
    }
    if (!HasFenceLocked() || g_state.marked < 2) { ReleaseSRWLockExclusive(&g_lock); return false; }
    const uint64_t target = g_state.marked - 1;
    const uint64_t done = CompletedLocked();
    if (done == UINT64_MAX || done >= target) { ReleaseSRWLockExclusive(&g_lock); return false; }
    ResetEvent(g_state.event);   // A wait that timed out may have left it set.
    HRESULT hr = E_FAIL;
    if (g_state.fence11) hr = g_state.fence11->SetEventOnCompletion(target, g_state.event);
    else if (g_state.fence12) hr = g_state.fence12->SetEventOnCompletion(target, g_state.event);
    HANDLE event = g_state.event;
    ReleaseSRWLockExclusive(&g_lock);
    if (FAILED(hr)) return false;
    // The event is set when the GPU reaches the value; the objects stay alive
    // while the game presents on this thread.
    if (WaitForSingleObject(event, timeoutMs) != WAIT_OBJECT_0) return false;
    doneQpc = Qpc();
    return true;
}

void Forget() {
    AcquireSRWLockExclusive(&g_lock);
    ReleaseLocked();
    if (g_ring.key) ReleaseRingLocked();
    ReleaseSRWLockExclusive(&g_lock);
}

ULONG D3D9Refs(IUnknown* device) { return device && g_d3d9Device == device ? g_d3d9Refs.load() : 0; }

void ForgetD3D9(IUnknown* device) {
    if (!device || g_d3d9Device != device) return;
    AcquireSRWLockExclusive(&g_lock);
    if (g_ring.key == device) ReleaseRingLocked();
    ReleaseSRWLockExclusive(&g_lock);
}

void ForgetVulkan(VkDevice device) {
    AcquireSRWLockExclusive(&g_lock);
    if (g_ring.key && g_ring.vk.device == device) ReleaseRingLocked();
    ReleaseSRWLockExclusive(&g_lock);
}

} // namespace flatline::gpufence
