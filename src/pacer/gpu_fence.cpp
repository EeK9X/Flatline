#include "pacer/gpu_fence.h"
#include "pacer/motion_dxgi.h"

#include <d3d11_4.h>
#include <d3d12.h>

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

uint64_t CompletedLocked() {
    if (g_state.fence11) return g_state.fence11->GetCompletedValue();
    if (g_state.fence12) return g_state.fence12->GetCompletedValue();
    return UINT64_MAX;
}

// The swap chain's device: its Direct3D 11 device, or (Direct3D 12) its command queue. Referenced.
IUnknown* DeviceOf(IDXGISwapChain* swapChain, bool& d3d12) {
    IUnknown* device = nullptr;
    d3d12 = false;
    if (SUCCEEDED(swapChain->GetDevice(__uuidof(ID3D11Device), reinterpret_cast<void**>(&device))) && device) return device;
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
    bool d3d12 = false;
    IUnknown* device = DeviceOf(swapChain, d3d12);   // Referenced; released below.
    AcquireSRWLockExclusive(&g_lock);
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

bool Supported() {
    AcquireSRWLockShared(&g_lock);
    const bool ok = HasFenceLocked();
    ReleaseSRWLockShared(&g_lock);
    return ok;
}

int Pending() {
    AcquireSRWLockShared(&g_lock);
    int pending = -1;
    if (HasFenceLocked()) {
        const uint64_t done = CompletedLocked();
        pending = done == UINT64_MAX || done >= g_state.marked ? 0 : static_cast<int>(g_state.marked - done);   // UINT64_MAX: device removed.
    }
    ReleaseSRWLockShared(&g_lock);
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

bool WaitAllButNewest(DWORD timeoutMs, int64_t& doneQpc) {
    AcquireSRWLockExclusive(&g_lock);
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
    ReleaseSRWLockExclusive(&g_lock);
}

} // namespace flatline::gpufence
