// FlatlinePacer.dll: Direct3D 11 and 12 for motion clarity and the fixes for
// HDR games (see motion_dxgi.h).
//
// Motion clarity's frames go to the presenter (motion_presenter.cpp). The two
// engines here draw the fixes for HDR games into the swap chain's current back
// buffer (motion_loop.h's GradeFrame): Direct3D 11 on its own device context
// state, so the game's state is untouched; Direct3D 12 with its own command
// lists on the game's queue. (Up to 1.55 they also drew and presented motion
// clarity's added refreshes from the game's thread.)

#include "pacer/motion_dxgi.h"

#include <d3d11_1.h>
#include <d3d12.h>
#include <d3dcompiler.h>
#include <dxgi1_6.h>

#include "core/hdr.h"
#include "pacer/color_space.h"
#include "pacer/sdr_hdr.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cwchar>
#include <iterator>

#include "core/motion.h"
#include "pacer/motion_loop.h"
#include "pacer/motion_presenter.h"
#include "pacer/motion_shader.h"

namespace flatline::motion {

// The typeless family of a back buffer format, and the view that reads its raw values.
bool FormatFamily(DXGI_FORMAT format, DXGI_FORMAT& typeless, DXGI_FORMAT& view) {
    switch (format) {
    case DXGI_FORMAT_R8G8B8A8_UNORM: case DXGI_FORMAT_R8G8B8A8_UNORM_SRGB: case DXGI_FORMAT_R8G8B8A8_TYPELESS:
        typeless = DXGI_FORMAT_R8G8B8A8_TYPELESS; view = DXGI_FORMAT_R8G8B8A8_UNORM; return true;
    case DXGI_FORMAT_B8G8R8A8_UNORM: case DXGI_FORMAT_B8G8R8A8_UNORM_SRGB: case DXGI_FORMAT_B8G8R8A8_TYPELESS:
        typeless = DXGI_FORMAT_B8G8R8A8_TYPELESS; view = DXGI_FORMAT_B8G8R8A8_UNORM; return true;
    case DXGI_FORMAT_R10G10B10A2_UNORM: case DXGI_FORMAT_R10G10B10A2_TYPELESS:
        typeless = DXGI_FORMAT_R10G10B10A2_TYPELESS; view = DXGI_FORMAT_R10G10B10A2_UNORM; return true;
    case DXGI_FORMAT_R16G16B16A16_FLOAT: case DXGI_FORMAT_R16G16B16A16_TYPELESS:
        typeless = DXGI_FORMAT_R16G16B16A16_TYPELESS; view = DXGI_FORMAT_R16G16B16A16_FLOAT; return true;
    default: return false;
    }
}

// d3dcompiler_47.dll, loaded on first use.
namespace {
using CompileFn = HRESULT(WINAPI*)(LPCVOID, SIZE_T, LPCSTR, const D3D_SHADER_MACRO*, ID3DInclude*, LPCSTR, LPCSTR, UINT, UINT, ID3DBlob**, ID3DBlob**);
CompileFn Compiler() {
    static CompileFn compile = [] {
        HMODULE module = LoadLibraryW(L"d3dcompiler_47.dll");
        return module ? reinterpret_cast<CompileFn>(GetProcAddress(module, "D3DCompile")) : nullptr;
    }();
    return compile;
}

} // namespace

HRESULT CompileMotionShader(const char* entry, const char* target, ID3DBlob** blob) {
    auto compile = Compiler();
    if (!compile) return HRESULT_FROM_WIN32(ERROR_MOD_NOT_FOUND);
    ID3DBlob* errors = nullptr;
    const HRESULT hr = compile(kMotionShader, sizeof(kMotionShader) - 1, "flatline-motion", nullptr, nullptr, entry, target,
                               D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, blob, &errors);
    if (errors) errors->Release();
    return hr;
}

namespace {

namespace core = spikebuster::core;

template <class T> void SafeRelease(T*& p) { if (p) { p->Release(); p = nullptr; } }

bool IsSrgb(DXGI_FORMAT format) { return format == DXGI_FORMAT_R8G8B8A8_UNORM_SRGB || format == DXGI_FORMAT_B8G8R8A8_UNORM_SRGB; }

// ---------------------------------------------------------------------------
// Engines: a motion Target on a DXGI swap chain.
// ---------------------------------------------------------------------------

class Engine : public Target {
public:
    // Ready for this swap chain's current back buffer (size and format checked each refresh).
    virtual bool Prepare(IDXGISwapChain* swapChain) = 0;
    HRESULT hr = S_OK;   // The engines' own failure code.

    // The game's Present call this frame.
    IDXGISwapChain* chain = nullptr;
    UINT syncInterval = 1, flags = 0;
    const DXGI_PRESENT_PARAMETERS* parameters = nullptr;
    PresentFn present = nullptr;
    Present1Fn present1 = nullptr;
    HRESULT result = S_OK;
    bool outputRead = false;
    DXGI_FORMAT dxgiFormat = DXGI_FORMAT_UNKNOWN;
    // What the display was last read for (1.41).
    int32_t colorSpace = -1;
    uint32_t colorSpaceSerial = 0;
    HMONITOR outputMonitor = nullptr;
    DXGI_FORMAT outputFormat = DXGI_FORMAT_UNKNOWN;
    int outputChecks = 0;

    bool Begin(int index) override;
    bool Present(int index) override;
    // DXGI frame statistics: the present on screen, when its refresh started,
    // and how many of Flatline's presents wait behind it (1.33).
    bool QueueTiming(int64_t& shownQpc, int& queued) override {
        if (!chain) return false;
        DXGI_FRAME_STATISTICS stats{};
        UINT last = 0;
        if (FAILED(chain->GetFrameStatistics(&stats)) || FAILED(chain->GetLastPresentCount(&last))) return false;
        if (stats.SyncQPCTime.QuadPart <= 0 || stats.PresentCount == 0 || last < stats.PresentCount) return false;
        shownQpc = stats.SyncQPCTime.QuadPart;
        queued = static_cast<int>(last - stats.PresentCount);
        return true;
    }
    void PassThrough() override {
        result = present1 ? present1(static_cast<IDXGISwapChain1*>(chain), syncInterval, flags, parameters) : present(chain, syncInterval, flags);
    }
};

// ---------------------------------------------------------------------------
// Direct3D 11
// ---------------------------------------------------------------------------

class D3D11Engine final : public Engine {
public:
    ~D3D11Engine() override {
        ReleaseFrame();
        ReleaseRing();
        SafeRelease(m_vs); SafeRelease(m_ps); SafeRelease(m_cb); SafeRelease(m_state);
        SafeRelease(m_ms); SafeRelease(m_measureRtv); SafeRelease(m_measure);
        for (auto*& r : m_measureRead) SafeRelease(r);
        SafeRelease(m_ctx1); SafeRelease(m_ctx); SafeRelease(m_dev1); SafeRelease(m_dev);
    }

    bool Init(IDXGISwapChain* swapChain) {
        api = core::kMotionApiD3D11;
        if (FAILED(hr = swapChain->GetDevice(__uuidof(ID3D11Device), reinterpret_cast<void**>(&m_dev))) || !m_dev) return false;
        if (FAILED(hr = m_dev->QueryInterface(__uuidof(ID3D11Device1), reinterpret_cast<void**>(&m_dev1)))) return false;
        m_dev->GetImmediateContext(&m_ctx);
        if (!m_ctx || FAILED(hr = m_ctx->QueryInterface(__uuidof(ID3D11DeviceContext1), reinterpret_cast<void**>(&m_ctx1)))) return false;
        const D3D_FEATURE_LEVEL level = m_dev->GetFeatureLevel();
        if (level < D3D_FEATURE_LEVEL_10_0) { hr = E_NOTIMPL; return false; }
        D3D_FEATURE_LEVEL chosen{};
        if (FAILED(hr = m_dev1->CreateDeviceContextState(0, &level, 1, D3D11_SDK_VERSION, __uuidof(ID3D11Device), &chosen, &m_state))) return false;
        ID3DBlob* vs = nullptr;
        ID3DBlob* ps = nullptr;
        if (FAILED(hr = CompileMotionShader("VS", "vs_4_0", &vs)) || FAILED(hr = CompileMotionShader("PS", "ps_4_0", &ps))) { SafeRelease(vs); SafeRelease(ps); return false; }
        hr = m_dev->CreateVertexShader(vs->GetBufferPointer(), vs->GetBufferSize(), nullptr, &m_vs);
        if (SUCCEEDED(hr)) hr = m_dev->CreatePixelShader(ps->GetBufferPointer(), ps->GetBufferSize(), nullptr, &m_ps);
        SafeRelease(vs);
        SafeRelease(ps);
        // The bright-scene guard's measurement (1.33) is optional: without it HDR runs as before.
        ID3DBlob* ms = nullptr;
        if (SUCCEEDED(hr) && SUCCEEDED(CompileMotionShader("MS", "ps_4_0", &ms)) && ms) m_dev->CreatePixelShader(ms->GetBufferPointer(), ms->GetBufferSize(), nullptr, &m_ms);
        SafeRelease(ms);
        if (FAILED(hr)) return false;
        D3D11_BUFFER_DESC cb{};
        cb.ByteWidth = sizeof(Params);
        cb.Usage = D3D11_USAGE_DYNAMIC;
        cb.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
        cb.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
        return SUCCEEDED(hr = m_dev->CreateBuffer(&cb, nullptr, &m_cb));
    }

    bool Prepare(IDXGISwapChain* swapChain) override {
        ReleaseFrame();
        if (FAILED(hr = flatline::sdrhdr::GetRealBuffer(swapChain, 0, __uuidof(ID3D11Texture2D), reinterpret_cast<void**>(&m_back))) || !m_back) return false;
        D3D11_TEXTURE2D_DESC desc{};
        m_back->GetDesc(&desc);
        DXGI_FORMAT typeless{}, view{};
        if (desc.SampleDesc.Count != 1 || !FormatFamily(desc.Format, typeless, view)) { hr = DXGI_ERROR_UNSUPPORTED; return false; }
        if (desc.Width != width || desc.Height != height || desc.Format != dxgiFormat || !m_ring[0] || m_ringCount < ringSlots) {
            const int count = desc.Width == width && desc.Height == height && desc.Format == dxgiFormat ? std::max(m_ringCount, ringSlots) : ringSlots;
            ReleaseRing();
            width = desc.Width; height = desc.Height; dxgiFormat = desc.Format;
            D3D11_TEXTURE2D_DESC ring{};
            ring.Width = width; ring.Height = height; ring.MipLevels = 1; ring.ArraySize = 1;
            ring.Format = typeless; ring.SampleDesc.Count = 1; ring.Usage = D3D11_USAGE_DEFAULT; ring.BindFlags = D3D11_BIND_SHADER_RESOURCE;
            D3D11_SHADER_RESOURCE_VIEW_DESC srv{};
            srv.Format = view; srv.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D; srv.Texture2D.MipLevels = 1;
            for (int i = 0; i < count; ++i) {
                if (FAILED(hr = m_dev->CreateTexture2D(&ring, nullptr, &m_ring[i])) || FAILED(hr = m_dev->CreateShaderResourceView(m_ring[i], &srv, &m_srv[i]))) { ReleaseRing(); return false; }
            }
            m_ringCount = count;
        }
        D3D11_RENDER_TARGET_VIEW_DESC rtv{};
        rtv.Format = desc.Format;   // Typed back buffers only take their own format.
        rtv.ViewDimension = D3D11_RTV_DIMENSION_TEXTURE2D;
        return SUCCEEDED(hr = m_dev->CreateRenderTargetView(m_back, &rtv, &m_rtv));
    }

    void CopyFrame(int slot) override { if (m_back && m_ring[slot]) m_ctx->CopyResource(m_ring[slot], m_back); }

    void Draw(const Params& params, const int slots[3]) override {
        if (!m_rtv) return;
        ID3DDeviceContextState* previous = nullptr;
        m_ctx1->SwapDeviceContextState(m_state, &previous);
        D3D11_MAPPED_SUBRESOURCE mapped{};
        if (SUCCEEDED(m_ctx->Map(m_cb, 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped))) { memcpy(mapped.pData, &params, sizeof(params)); m_ctx->Unmap(m_cb, 0); }
        D3D11_VIEWPORT viewport{0, 0, static_cast<float>(width), static_cast<float>(height), 0, 1};
        m_ctx->RSSetViewports(1, &viewport);
        m_ctx->OMSetRenderTargets(1, &m_rtv, nullptr);
        m_ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        m_ctx->VSSetShader(m_vs, nullptr, 0);
        m_ctx->PSSetShader(m_ps, nullptr, 0);
        m_ctx->PSSetConstantBuffers(0, 1, &m_cb);
        ID3D11ShaderResourceView* views[3]{m_srv[slots[0]], m_srv[slots[1]], m_srv[slots[2]]};
        m_ctx->PSSetShaderResources(0, 3, views);
        m_ctx->Draw(3, 0);
        ID3D11ShaderResourceView* none[3]{};
        m_ctx->PSSetShaderResources(0, 3, none);
        ID3D11RenderTargetView* noTarget = nullptr;
        m_ctx->OMSetRenderTargets(1, &noTarget, nullptr);
        m_ctx1->SwapDeviceContextState(previous, nullptr);
        SafeRelease(previous);
    }

    void Clear() override {
        const float black[4]{0, 0, 0, 1};
        if (m_rtv) m_ctx->ClearRenderTargetView(m_rtv, black);
    }

    bool Measure(const Params& params, int slot, float* bins) override {
        if (!m_ms || !m_srv[slot] || !EnsureMeasure()) return false;
        ID3DDeviceContextState* previous = nullptr;
        m_ctx1->SwapDeviceContextState(m_state, &previous);
        D3D11_MAPPED_SUBRESOURCE mapped{};
        if (SUCCEEDED(m_ctx->Map(m_cb, 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped))) { memcpy(mapped.pData, &params, sizeof(params)); m_ctx->Unmap(m_cb, 0); }
        D3D11_VIEWPORT viewport{0, 0, static_cast<float>(core::kAblBins), 1, 0, 1};
        m_ctx->RSSetViewports(1, &viewport);
        m_ctx->OMSetRenderTargets(1, &m_measureRtv, nullptr);
        m_ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        m_ctx->VSSetShader(m_vs, nullptr, 0);
        m_ctx->PSSetShader(m_ms, nullptr, 0);
        m_ctx->PSSetConstantBuffers(0, 1, &m_cb);
        m_ctx->PSSetShaderResources(0, 1, &m_srv[slot]);
        m_ctx->Draw(3, 0);
        ID3D11ShaderResourceView* none = nullptr;
        m_ctx->PSSetShaderResources(0, 1, &none);
        ID3D11RenderTargetView* noTarget = nullptr;
        m_ctx->OMSetRenderTargets(1, &noTarget, nullptr);
        m_ctx1->SwapDeviceContextState(previous, nullptr);
        SafeRelease(previous);
        // Copy into the next staging texture; read the oldest that the GPU has finished.
        const UINT n = static_cast<UINT>(std::size(m_measureRead));
        m_ctx->CopyResource(m_measureRead[m_measureNext % n], m_measure);
        ++m_measureNext;
        if (m_measureNext < n) return false;
        ID3D11Texture2D* oldest = m_measureRead[m_measureNext % n];
        if (FAILED(m_ctx->Map(oldest, 0, D3D11_MAP_READ, D3D11_MAP_FLAG_DO_NOT_WAIT, &mapped))) return false;
        memcpy(bins, mapped.pData, sizeof(float) * 2 * core::kAblBins);
        m_ctx->Unmap(oldest, 0);
        return true;
    }

    void CaptureRefresh(const wchar_t* path) override {
        if (!m_back) return;
        if (dxgiFormat != DXGI_FORMAT_B8G8R8A8_UNORM && dxgiFormat != DXGI_FORMAT_R8G8B8A8_UNORM && dxgiFormat != DXGI_FORMAT_B8G8R8A8_UNORM_SRGB && dxgiFormat != DXGI_FORMAT_R8G8B8A8_UNORM_SRGB) return;
        D3D11_TEXTURE2D_DESC desc{};
        m_back->GetDesc(&desc);
        desc.BindFlags = 0; desc.MiscFlags = 0; desc.Usage = D3D11_USAGE_STAGING; desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        ID3D11Texture2D* staging = nullptr;
        if (FAILED(m_dev->CreateTexture2D(&desc, nullptr, &staging))) return;
        m_ctx->CopyResource(staging, m_back);
        D3D11_MAPPED_SUBRESOURCE mapped{};
        if (SUCCEEDED(m_ctx->Map(staging, 0, D3D11_MAP_READ, 0, &mapped))) {
            WriteBmp(path, static_cast<const uint8_t*>(mapped.pData), mapped.RowPitch, desc.Width, desc.Height,
                     dxgiFormat == DXGI_FORMAT_B8G8R8A8_UNORM || dxgiFormat == DXGI_FORMAT_B8G8R8A8_UNORM_SRGB);
            m_ctx->Unmap(staging, 0);
        }
        staging->Release();
    }

    void EndFrame() override { ReleaseFrame(); }

private:
    void ReleaseFrame() { SafeRelease(m_rtv); SafeRelease(m_back); }
    bool EnsureMeasure() {
        if (m_measure) return true;
        if (m_measureFailed) return false;
        D3D11_TEXTURE2D_DESC d{};
        d.Width = core::kAblBins; d.Height = 1; d.MipLevels = 1; d.ArraySize = 1;
        d.Format = DXGI_FORMAT_R32G32_FLOAT; d.SampleDesc.Count = 1; d.Usage = D3D11_USAGE_DEFAULT; d.BindFlags = D3D11_BIND_RENDER_TARGET;
        bool ok = SUCCEEDED(m_dev->CreateTexture2D(&d, nullptr, &m_measure)) && SUCCEEDED(m_dev->CreateRenderTargetView(m_measure, nullptr, &m_measureRtv));
        d.Usage = D3D11_USAGE_STAGING; d.BindFlags = 0; d.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        for (auto*& r : m_measureRead) ok = ok && SUCCEEDED(m_dev->CreateTexture2D(&d, nullptr, &r));
        if (!ok) {
            m_measureFailed = true;
            SafeRelease(m_measureRtv); SafeRelease(m_measure);
            for (auto*& r : m_measureRead) SafeRelease(r);
        }
        return ok;
    }
    void ReleaseRing() { for (int i = 0; i < 3; ++i) { SafeRelease(m_srv[i]); SafeRelease(m_ring[i]); } m_ringCount = 0; }

    ID3D11Device* m_dev = nullptr;
    ID3D11Device1* m_dev1 = nullptr;
    ID3D11DeviceContext* m_ctx = nullptr;
    ID3D11DeviceContext1* m_ctx1 = nullptr;
    ID3DDeviceContextState* m_state = nullptr;
    ID3D11VertexShader* m_vs = nullptr;
    ID3D11PixelShader* m_ps = nullptr;
    ID3D11Buffer* m_cb = nullptr;
    ID3D11Texture2D* m_ring[3]{};
    ID3D11ShaderResourceView* m_srv[3]{};
    int m_ringCount = 0;
    ID3D11Texture2D* m_back = nullptr;
    ID3D11RenderTargetView* m_rtv = nullptr;
    ID3D11PixelShader* m_ms = nullptr;          // Bright-scene guard (1.33).
    ID3D11Texture2D* m_measure = nullptr;
    ID3D11RenderTargetView* m_measureRtv = nullptr;
    ID3D11Texture2D* m_measureRead[3]{};
    UINT m_measureNext = 0;
    bool m_measureFailed = false;
};

// ---------------------------------------------------------------------------
// Direct3D 12
// ---------------------------------------------------------------------------

thread_local ID3D12CommandQueue* t_lastQueue = nullptr;

D3D12_RESOURCE_BARRIER Transition(ID3D12Resource* resource, D3D12_RESOURCE_STATES before, D3D12_RESOURCE_STATES after) {
    D3D12_RESOURCE_BARRIER b{};
    b.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    b.Transition.pResource = resource;
    b.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
    b.Transition.StateBefore = before;
    b.Transition.StateAfter = after;
    return b;
}

// Descriptor heap starts, written so they compile the same on every compiler
// (some headers declare these struct returns differently).
D3D12_CPU_DESCRIPTOR_HANDLE CpuStart(ID3D12DescriptorHeap* heap) {
#if defined(_MSC_VER)
    return heap->GetCPUDescriptorHandleForHeapStart();
#else
    D3D12_CPU_DESCRIPTOR_HANDLE handle{};
    heap->GetCPUDescriptorHandleForHeapStart(&handle);
    return handle;
#endif
}
D3D12_GPU_DESCRIPTOR_HANDLE GpuStart(ID3D12DescriptorHeap* heap) {
#if defined(_MSC_VER)
    return heap->GetGPUDescriptorHandleForHeapStart();
#else
    D3D12_GPU_DESCRIPTOR_HANDLE handle{};
    heap->GetGPUDescriptorHandleForHeapStart(&handle);
    return handle;
#endif
}

class D3D12Engine final : public Engine {
public:
    ~D3D12Engine() override {
        WaitIdle();
        ReleaseRing();
        SafeRelease(m_back);
        for (auto& c : m_cmds) { SafeRelease(c.list); SafeRelease(c.allocator); }
        SafeRelease(m_pso); SafeRelease(m_root); SafeRelease(m_srvHeap); SafeRelease(m_rtvHeap); SafeRelease(m_fence);
        SafeRelease(m_msPso); SafeRelease(m_msBlob); SafeRelease(m_measure); SafeRelease(m_measureHeap);
        for (auto& r : m_measureRead) SafeRelease(r.buffer);
        if (m_event) CloseHandle(m_event);
        SafeRelease(m_swapChain3); SafeRelease(m_queue); SafeRelease(m_dev);
    }

    bool Init(IDXGISwapChain* swapChain) {
        api = core::kMotionApiD3D12;
        ID3D12CommandQueue* queue = nullptr;
        if (FAILED(swapChain->GetDevice(__uuidof(ID3D12CommandQueue), reinterpret_cast<void**>(&queue))) || !queue) {
            queue = t_lastQueue;
            if (queue) queue->AddRef();
        }
        if (!queue) { hr = E_NOINTERFACE; return false; }
        m_queue = queue;
        const D3D12_COMMAND_QUEUE_DESC qd = Desc(m_queue);
        if (qd.Type != D3D12_COMMAND_LIST_TYPE_DIRECT) { hr = E_NOINTERFACE; return false; }
        if (FAILED(hr = m_queue->GetDevice(__uuidof(ID3D12Device), reinterpret_cast<void**>(&m_dev)))) return false;
        if (FAILED(hr = swapChain->QueryInterface(__uuidof(IDXGISwapChain3), reinterpret_cast<void**>(&m_swapChain3)))) return false;
        if (FAILED(hr = m_dev->CreateFence(0, D3D12_FENCE_FLAG_NONE, __uuidof(ID3D12Fence), reinterpret_cast<void**>(&m_fence)))) return false;
        m_event = CreateEventW(nullptr, FALSE, FALSE, nullptr);
        for (auto& c : m_cmds) {
            if (FAILED(hr = m_dev->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, __uuidof(ID3D12CommandAllocator), reinterpret_cast<void**>(&c.allocator)))) return false;
            if (FAILED(hr = m_dev->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, c.allocator, nullptr, __uuidof(ID3D12GraphicsCommandList), reinterpret_cast<void**>(&c.list)))) return false;
            c.list->Close();
        }
        D3D12_DESCRIPTOR_HEAP_DESC srvHeap{D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV, 9, D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE, 0};
        D3D12_DESCRIPTOR_HEAP_DESC rtvHeap{D3D12_DESCRIPTOR_HEAP_TYPE_RTV, kRtvSlots, D3D12_DESCRIPTOR_HEAP_FLAG_NONE, 0};
        if (FAILED(hr = m_dev->CreateDescriptorHeap(&srvHeap, __uuidof(ID3D12DescriptorHeap), reinterpret_cast<void**>(&m_srvHeap)))) return false;
        if (FAILED(hr = m_dev->CreateDescriptorHeap(&rtvHeap, __uuidof(ID3D12DescriptorHeap), reinterpret_cast<void**>(&m_rtvHeap)))) return false;
        m_srvStep = m_dev->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
        m_rtvStep = m_dev->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_RTV);
        // Root signature: 12 constants (b0) and a table of three textures (t0-t2).
        using SerializeFn = HRESULT(WINAPI*)(const D3D12_ROOT_SIGNATURE_DESC*, D3D_ROOT_SIGNATURE_VERSION, ID3DBlob**, ID3DBlob**);
        HMODULE d3d12 = GetModuleHandleW(L"d3d12.dll");
        auto serialize = d3d12 ? reinterpret_cast<SerializeFn>(GetProcAddress(d3d12, "D3D12SerializeRootSignature")) : nullptr;
        if (!serialize) { hr = E_NOINTERFACE; return false; }
        D3D12_DESCRIPTOR_RANGE range{D3D12_DESCRIPTOR_RANGE_TYPE_SRV, 3, 0, 0, D3D12_DESCRIPTOR_RANGE_OFFSET_APPEND};
        D3D12_ROOT_PARAMETER params[2]{};
        params[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
        params[0].Constants.Num32BitValues = sizeof(Params) / 4;
        params[0].ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
        params[1].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
        params[1].DescriptorTable.NumDescriptorRanges = 1;
        params[1].DescriptorTable.pDescriptorRanges = &range;
        params[1].ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
        D3D12_ROOT_SIGNATURE_DESC rootDesc{2, params, 0, nullptr, D3D12_ROOT_SIGNATURE_FLAG_NONE};
        ID3DBlob* blob = nullptr;
        ID3DBlob* errors = nullptr;
        hr = serialize(&rootDesc, D3D_ROOT_SIGNATURE_VERSION_1, &blob, &errors);
        SafeRelease(errors);
        if (FAILED(hr)) return false;
        hr = m_dev->CreateRootSignature(0, blob->GetBufferPointer(), blob->GetBufferSize(), __uuidof(ID3D12RootSignature), reinterpret_cast<void**>(&m_root));
        SafeRelease(blob);
        if (FAILED(hr)) return false;
        if (FAILED(hr = CompileMotionShader("VS", "vs_5_0", &m_vsBlob)) || FAILED(hr = CompileMotionShader("PS", "ps_5_0", &m_psBlob))) return false;
        if (FAILED(CompileMotionShader("MS", "ps_5_0", &m_msBlob))) SafeRelease(m_msBlob);   // Optional (bright-scene guard, 1.33).
        return true;
    }

    bool Prepare(IDXGISwapChain* swapChain) override {
        (void)swapChain;
        SafeRelease(m_back);
        const UINT index = m_swapChain3->GetCurrentBackBufferIndex();
        if (FAILED(hr = flatline::sdrhdr::GetRealBuffer(m_swapChain3, index, __uuidof(ID3D12Resource), reinterpret_cast<void**>(&m_back))) || !m_back) return false;   // 1.43: not the SDR to HDR stand-in.
        const D3D12_RESOURCE_DESC desc = ResourceDesc(m_back);
        DXGI_FORMAT typeless{}, view{};
        if (desc.SampleDesc.Count != 1 || !FormatFamily(desc.Format, typeless, view)) { hr = DXGI_ERROR_UNSUPPORTED; return false; }
        if (static_cast<UINT>(desc.Width) != width || desc.Height != height || desc.Format != dxgiFormat || !m_ring[0] || m_ringCount < ringSlots) {
            const int count = static_cast<UINT>(desc.Width) == width && desc.Height == height && desc.Format == dxgiFormat ? std::max(m_ringCount, ringSlots) : ringSlots;
            WaitIdle();
            ReleaseRing();
            SafeRelease(m_pso);
            width = static_cast<UINT>(desc.Width); height = desc.Height; dxgiFormat = desc.Format;
            D3D12_HEAP_PROPERTIES heap{D3D12_HEAP_TYPE_DEFAULT, D3D12_CPU_PAGE_PROPERTY_UNKNOWN, D3D12_MEMORY_POOL_UNKNOWN, 0, 0};
            D3D12_RESOURCE_DESC ring{};
            ring.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
            ring.Width = width; ring.Height = height; ring.DepthOrArraySize = 1; ring.MipLevels = 1;
            ring.Format = typeless; ring.SampleDesc.Count = 1; ring.Layout = D3D12_TEXTURE_LAYOUT_UNKNOWN;
            D3D12_SHADER_RESOURCE_VIEW_DESC srv{};
            srv.Format = view; srv.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
            srv.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
            srv.Texture2D.MipLevels = 1;
            for (int i = 0; i < count; ++i)
                if (FAILED(hr = m_dev->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &ring, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, nullptr,
                                                                 __uuidof(ID3D12Resource), reinterpret_cast<void**>(&m_ring[i])))) { ReleaseRing(); return false; }
            // Three tables, one per slot holding frame c: (k, k+1, k+2) is the ring's order (see the frame loop).
            const D3D12_CPU_DESCRIPTOR_HANDLE start = CpuStart(m_srvHeap);
            for (int table = 0; table < 3; ++table)
                for (int i = 0; i < 3; ++i)
                    m_dev->CreateShaderResourceView(m_ring[(table + i) % 3] ? m_ring[(table + i) % 3] : m_ring[0], &srv, D3D12_CPU_DESCRIPTOR_HANDLE{start.ptr + static_cast<SIZE_T>(table * 3 + i) * m_srvStep});
            // Pipeline for this back buffer format.
            D3D12_GRAPHICS_PIPELINE_STATE_DESC pso{};
            pso.pRootSignature = m_root;
            pso.VS = {m_vsBlob->GetBufferPointer(), m_vsBlob->GetBufferSize()};
            pso.PS = {m_psBlob->GetBufferPointer(), m_psBlob->GetBufferSize()};
            pso.BlendState.RenderTarget[0].RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL;
            pso.SampleMask = 0xFFFFFFFFu;
            pso.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID;
            pso.RasterizerState.CullMode = D3D12_CULL_MODE_NONE;
            pso.RasterizerState.DepthClipEnable = TRUE;
            pso.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
            pso.NumRenderTargets = 1;
            pso.RTVFormats[0] = view;   // Flip-model buffers are never _SRGB: write the raw values.
            pso.SampleDesc.Count = 1;
            if (FAILED(hr = m_dev->CreateGraphicsPipelineState(&pso, __uuidof(ID3D12PipelineState), reinterpret_cast<void**>(&m_pso)))) return false;
            m_view = view;
        }
        m_rtv = D3D12_CPU_DESCRIPTOR_HANDLE{CpuStart(m_rtvHeap).ptr + static_cast<SIZE_T>(m_rtvNext++ % kRtvSlots) * m_rtvStep};
        D3D12_RENDER_TARGET_VIEW_DESC rtv{};
        rtv.Format = m_view;
        rtv.ViewDimension = D3D12_RTV_DIMENSION_TEXTURE2D;
        m_dev->CreateRenderTargetView(m_back, &rtv, m_rtv);
        return true;
    }

    void CopyFrame(int slot) override {
        auto* list = Begin();
        if (!list) return;
        D3D12_RESOURCE_BARRIER before[2]{Transition(m_back, D3D12_RESOURCE_STATE_PRESENT, D3D12_RESOURCE_STATE_COPY_SOURCE),
                                         Transition(m_ring[slot], D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_COPY_DEST)};
        list->ResourceBarrier(2, before);
        list->CopyResource(m_ring[slot], m_back);
        D3D12_RESOURCE_BARRIER after[2]{Transition(m_back, D3D12_RESOURCE_STATE_COPY_SOURCE, D3D12_RESOURCE_STATE_PRESENT),
                                        Transition(m_ring[slot], D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE)};
        list->ResourceBarrier(2, after);
        Submit(list);
    }

    void Draw(const Params& params, const int slots[3]) override {
        auto* list = Begin();
        if (!list) return;
        const int table = slots[0];   // slots are (k, k+1, k+2) mod 3.
        D3D12_RESOURCE_BARRIER toTarget = Transition(m_back, D3D12_RESOURCE_STATE_PRESENT, D3D12_RESOURCE_STATE_RENDER_TARGET);
        list->ResourceBarrier(1, &toTarget);
        list->SetGraphicsRootSignature(m_root);
        ID3D12DescriptorHeap* heaps[]{m_srvHeap};
        list->SetDescriptorHeaps(1, heaps);
        list->SetGraphicsRoot32BitConstants(0, sizeof(Params) / 4, &params, 0);
        list->SetGraphicsRootDescriptorTable(1, D3D12_GPU_DESCRIPTOR_HANDLE{GpuStart(m_srvHeap).ptr + static_cast<UINT64>(table * 3) * m_srvStep});
        D3D12_VIEWPORT viewport{0, 0, static_cast<float>(width), static_cast<float>(height), 0, 1};
        D3D12_RECT scissor{0, 0, static_cast<LONG>(width), static_cast<LONG>(height)};
        list->RSSetViewports(1, &viewport);
        list->RSSetScissorRects(1, &scissor);
        list->OMSetRenderTargets(1, &m_rtv, FALSE, nullptr);
        list->SetPipelineState(m_pso);
        list->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        list->DrawInstanced(3, 1, 0, 0);
        D3D12_RESOURCE_BARRIER toPresent = Transition(m_back, D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_PRESENT);
        list->ResourceBarrier(1, &toPresent);
        Submit(list);
    }

    void Clear() override {
        auto* list = Begin();
        if (!list) return;
        D3D12_RESOURCE_BARRIER toTarget = Transition(m_back, D3D12_RESOURCE_STATE_PRESENT, D3D12_RESOURCE_STATE_RENDER_TARGET);
        list->ResourceBarrier(1, &toTarget);
        const float black[4]{0, 0, 0, 1};
        list->ClearRenderTargetView(m_rtv, black, 0, nullptr);
        D3D12_RESOURCE_BARRIER toPresent = Transition(m_back, D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_PRESENT);
        list->ResourceBarrier(1, &toPresent);
        Submit(list);
    }

    bool Measure(const Params& params, int slot, float* bins) override {
        if (!m_msBlob || !m_ring[slot] || !EnsureMeasure()) return false;
        auto* list = Begin();
        if (!list) return false;
        const UINT n = static_cast<UINT>(std::size(m_measureRead));
        MeasureRead& target = m_measureRead[m_measureNext % n];
        // The table whose first entry is `slot` (see Prepare: table k starts with ring k).
        list->SetGraphicsRootSignature(m_root);
        ID3D12DescriptorHeap* heaps[]{m_srvHeap};
        list->SetDescriptorHeaps(1, heaps);
        list->SetGraphicsRoot32BitConstants(0, sizeof(Params) / 4, &params, 0);
        list->SetGraphicsRootDescriptorTable(1, D3D12_GPU_DESCRIPTOR_HANDLE{GpuStart(m_srvHeap).ptr + static_cast<UINT64>(slot * 3) * m_srvStep});
        D3D12_VIEWPORT viewport{0, 0, static_cast<float>(core::kAblBins), 1, 0, 1};
        D3D12_RECT scissor{0, 0, core::kAblBins, 1};
        list->RSSetViewports(1, &viewport);
        list->RSSetScissorRects(1, &scissor);
        const D3D12_CPU_DESCRIPTOR_HANDLE rtv = CpuStart(m_measureHeap);
        list->OMSetRenderTargets(1, &rtv, FALSE, nullptr);
        list->SetPipelineState(m_msPso);
        list->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        list->DrawInstanced(3, 1, 0, 0);
        D3D12_RESOURCE_BARRIER b = Transition(m_measure, D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_COPY_SOURCE);
        list->ResourceBarrier(1, &b);
        D3D12_TEXTURE_COPY_LOCATION dst{};
        dst.pResource = target.buffer; dst.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT; dst.PlacedFootprint = m_measureFootprint;
        D3D12_TEXTURE_COPY_LOCATION src{};
        src.pResource = m_measure; src.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX; src.SubresourceIndex = 0;
        list->CopyTextureRegion(&dst, 0, 0, 0, &src, nullptr);
        b = Transition(m_measure, D3D12_RESOURCE_STATE_COPY_SOURCE, D3D12_RESOURCE_STATE_RENDER_TARGET);
        list->ResourceBarrier(1, &b);
        Submit(list);
        target.fence = m_fenceValue;
        ++m_measureNext;
        // Read the newest finished measurement older than this one.
        bool got = false;
        for (UINT back = 1; back < n && !got; ++back) {
            MeasureRead& r = m_measureRead[(m_measureNext - 1 - back + n * 4) % n];
            if (!r.fence || r.fence <= m_measureSeen || m_fence->GetCompletedValue() < r.fence) continue;
            void* data = nullptr;
            D3D12_RANGE range{0, sizeof(float) * 2 * core::kAblBins};
            if (SUCCEEDED(r.buffer->Map(0, &range, &data)) && data) {
                memcpy(bins, data, sizeof(float) * 2 * core::kAblBins);
                D3D12_RANGE none{0, 0};
                r.buffer->Unmap(0, &none);
                m_measureSeen = r.fence;
                got = true;
            }
        }
        return got;
    }

    void CaptureRefresh(const wchar_t* path) override {
        if (dxgiFormat != DXGI_FORMAT_B8G8R8A8_UNORM && dxgiFormat != DXGI_FORMAT_R8G8B8A8_UNORM) return;
        const D3D12_RESOURCE_DESC desc = ResourceDesc(m_back);
        D3D12_PLACED_SUBRESOURCE_FOOTPRINT footprint{};
        UINT rows = 0;
        UINT64 rowBytes = 0, total = 0;
        m_dev->GetCopyableFootprints(&desc, 0, 1, 0, &footprint, &rows, &rowBytes, &total);
        D3D12_HEAP_PROPERTIES heap{D3D12_HEAP_TYPE_READBACK, D3D12_CPU_PAGE_PROPERTY_UNKNOWN, D3D12_MEMORY_POOL_UNKNOWN, 0, 0};
        D3D12_RESOURCE_DESC buffer{};
        buffer.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
        buffer.Width = total; buffer.Height = 1; buffer.DepthOrArraySize = 1; buffer.MipLevels = 1;
        buffer.SampleDesc.Count = 1; buffer.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
        ID3D12Resource* readback = nullptr;
        if (FAILED(m_dev->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &buffer, D3D12_RESOURCE_STATE_COPY_DEST, nullptr, __uuidof(ID3D12Resource), reinterpret_cast<void**>(&readback)))) return;
        auto* list = Begin();
        if (list) {
            D3D12_RESOURCE_BARRIER b = Transition(m_back, D3D12_RESOURCE_STATE_PRESENT, D3D12_RESOURCE_STATE_COPY_SOURCE);
            list->ResourceBarrier(1, &b);
            D3D12_TEXTURE_COPY_LOCATION dst{};
            dst.pResource = readback; dst.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT; dst.PlacedFootprint = footprint;
            D3D12_TEXTURE_COPY_LOCATION src{};
            src.pResource = m_back; src.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX; src.SubresourceIndex = 0;
            list->CopyTextureRegion(&dst, 0, 0, 0, &src, nullptr);
            b = Transition(m_back, D3D12_RESOURCE_STATE_COPY_SOURCE, D3D12_RESOURCE_STATE_PRESENT);
            list->ResourceBarrier(1, &b);
            Submit(list);
            WaitIdle();
            void* data = nullptr;
            if (SUCCEEDED(readback->Map(0, nullptr, &data))) {
                WriteBmp(path, static_cast<const uint8_t*>(data), footprint.Footprint.RowPitch, width, height, dxgiFormat == DXGI_FORMAT_B8G8R8A8_UNORM);
                readback->Unmap(0, nullptr);
            }
        }
        readback->Release();
    }

    void EndFrame() override { SafeRelease(m_back); }

private:
    static constexpr UINT kRtvSlots = 16;
    struct Cmd { ID3D12CommandAllocator* allocator = nullptr; ID3D12GraphicsCommandList* list = nullptr; UINT64 fence = 0; };

    static D3D12_COMMAND_QUEUE_DESC Desc(ID3D12CommandQueue* queue) {
#if defined(_MSC_VER)
        return queue->GetDesc();
#else
        D3D12_COMMAND_QUEUE_DESC d{};
        queue->GetDesc(&d);
        return d;
#endif
    }
    static D3D12_RESOURCE_DESC ResourceDesc(ID3D12Resource* resource) {
#if defined(_MSC_VER)
        return resource->GetDesc();
#else
        D3D12_RESOURCE_DESC d{};
        resource->GetDesc(&d);
        return d;
#endif
    }

    ID3D12GraphicsCommandList* Begin() {
        Cmd& c = m_cmds[m_next % std::size(m_cmds)];
        if (m_fence->GetCompletedValue() < c.fence) {
            m_fence->SetEventOnCompletion(c.fence, m_event);
            WaitForSingleObject(m_event, 1000);
        }
        if (FAILED(c.allocator->Reset()) || FAILED(c.list->Reset(c.allocator, nullptr))) return nullptr;
        return c.list;
    }

    void Submit(ID3D12GraphicsCommandList* list) {
        Cmd& c = m_cmds[m_next % std::size(m_cmds)];
        ++m_next;
        if (FAILED(list->Close())) return;
        ID3D12CommandList* lists[]{list};
        m_queue->ExecuteCommandLists(1, lists);
        c.fence = ++m_fenceValue;
        m_queue->Signal(m_fence, c.fence);
    }

    void WaitIdle() {
        if (!m_fence || !m_queue || !m_fenceValue) return;
        if (m_fence->GetCompletedValue() >= m_fenceValue) return;
        m_fence->SetEventOnCompletion(m_fenceValue, m_event);
        WaitForSingleObject(m_event, 2000);
    }

    void ReleaseRing() { for (auto*& r : m_ring) SafeRelease(r); m_ringCount = 0; }

    // The bright-scene guard's 16 x 1 target, its pipeline and three readback buffers (1.33).
    bool EnsureMeasure() {
        if (m_msPso) return true;
        if (m_measureFailed) return false;
        m_measureFailed = true;   // Until everything below worked.
        D3D12_HEAP_PROPERTIES heap{D3D12_HEAP_TYPE_DEFAULT, D3D12_CPU_PAGE_PROPERTY_UNKNOWN, D3D12_MEMORY_POOL_UNKNOWN, 0, 0};
        D3D12_RESOURCE_DESC tex{};
        tex.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
        tex.Width = core::kAblBins; tex.Height = 1; tex.DepthOrArraySize = 1; tex.MipLevels = 1;
        tex.Format = DXGI_FORMAT_R32G32_FLOAT; tex.SampleDesc.Count = 1; tex.Flags = D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;
        if (FAILED(m_dev->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &tex, D3D12_RESOURCE_STATE_RENDER_TARGET, nullptr,
                                                  __uuidof(ID3D12Resource), reinterpret_cast<void**>(&m_measure)))) return false;
        D3D12_DESCRIPTOR_HEAP_DESC rtvHeap{D3D12_DESCRIPTOR_HEAP_TYPE_RTV, 1, D3D12_DESCRIPTOR_HEAP_FLAG_NONE, 0};
        if (FAILED(m_dev->CreateDescriptorHeap(&rtvHeap, __uuidof(ID3D12DescriptorHeap), reinterpret_cast<void**>(&m_measureHeap)))) return false;
        m_dev->CreateRenderTargetView(m_measure, nullptr, CpuStart(m_measureHeap));
        UINT rows = 0;
        UINT64 rowBytes = 0, total = 0;
        m_dev->GetCopyableFootprints(&tex, 0, 1, 0, &m_measureFootprint, &rows, &rowBytes, &total);
        D3D12_HEAP_PROPERTIES readHeap{D3D12_HEAP_TYPE_READBACK, D3D12_CPU_PAGE_PROPERTY_UNKNOWN, D3D12_MEMORY_POOL_UNKNOWN, 0, 0};
        D3D12_RESOURCE_DESC buffer{};
        buffer.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
        buffer.Width = total; buffer.Height = 1; buffer.DepthOrArraySize = 1; buffer.MipLevels = 1;
        buffer.SampleDesc.Count = 1; buffer.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
        for (auto& r : m_measureRead)
            if (FAILED(m_dev->CreateCommittedResource(&readHeap, D3D12_HEAP_FLAG_NONE, &buffer, D3D12_RESOURCE_STATE_COPY_DEST, nullptr,
                                                      __uuidof(ID3D12Resource), reinterpret_cast<void**>(&r.buffer)))) return false;
        D3D12_GRAPHICS_PIPELINE_STATE_DESC pso{};
        pso.pRootSignature = m_root;
        pso.VS = {m_vsBlob->GetBufferPointer(), m_vsBlob->GetBufferSize()};
        pso.PS = {m_msBlob->GetBufferPointer(), m_msBlob->GetBufferSize()};
        pso.BlendState.RenderTarget[0].RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL;
        pso.SampleMask = 0xFFFFFFFFu;
        pso.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID;
        pso.RasterizerState.CullMode = D3D12_CULL_MODE_NONE;
        pso.RasterizerState.DepthClipEnable = TRUE;
        pso.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
        pso.NumRenderTargets = 1;
        pso.RTVFormats[0] = DXGI_FORMAT_R32G32_FLOAT;
        pso.SampleDesc.Count = 1;
        if (FAILED(m_dev->CreateGraphicsPipelineState(&pso, __uuidof(ID3D12PipelineState), reinterpret_cast<void**>(&m_msPso)))) return false;
        m_measureFailed = false;
        return true;
    }

    ID3D12Device* m_dev = nullptr;
    ID3D12CommandQueue* m_queue = nullptr;
    IDXGISwapChain3* m_swapChain3 = nullptr;
    ID3D12Fence* m_fence = nullptr;
    HANDLE m_event = nullptr;
    UINT64 m_fenceValue = 0;
    Cmd m_cmds[8];
    UINT m_next = 0;
    ID3D12DescriptorHeap* m_srvHeap = nullptr;
    ID3D12DescriptorHeap* m_rtvHeap = nullptr;
    UINT m_srvStep = 0, m_rtvStep = 0, m_rtvNext = 0;
    ID3D12RootSignature* m_root = nullptr;
    ID3D12PipelineState* m_pso = nullptr;
    ID3DBlob* m_vsBlob = nullptr;
    ID3DBlob* m_psBlob = nullptr;
    DXGI_FORMAT m_view = DXGI_FORMAT_UNKNOWN;
    ID3D12Resource* m_ring[3]{};
    int m_ringCount = 0;
    ID3D12Resource* m_back = nullptr;
    D3D12_CPU_DESCRIPTOR_HANDLE m_rtv{};
    // Bright-scene guard (1.33).
    struct MeasureRead { ID3D12Resource* buffer = nullptr; UINT64 fence = 0; };
    ID3DBlob* m_msBlob = nullptr;
    ID3D12PipelineState* m_msPso = nullptr;
    ID3D12Resource* m_measure = nullptr;
    ID3D12DescriptorHeap* m_measureHeap = nullptr;
    D3D12_PLACED_SUBRESOURCE_FOOTPRINT m_measureFootprint{};
    MeasureRead m_measureRead[3];
    UINT m_measureNext = 0;
    UINT64 m_measureSeen = 0;
    bool m_measureFailed = false;
};


HRESULT CallPresent(IDXGISwapChain* swapChain, UINT flags, const DXGI_PRESENT_PARAMETERS* parameters, PresentFn present, Present1Fn present1) {
    if (present1) {
        DXGI_PRESENT_PARAMETERS none{};
        return present1(static_cast<IDXGISwapChain1*>(swapChain), 1, flags, parameters ? parameters : &none);
    }
    return present(swapChain, 1, flags);
}

void ReadOutput(Engine& engine) {
    ReadChainOutput(engine.chain, engine.dxgiFormat, engine.encoding, engine.peakNits, engine.fullFrameNits);
    engine.colorSpace = flatline::pacer::ColorSpaceOf(engine.chain);
}

bool Engine::Begin(int index) {
    (void)index;
    if (!Prepare(chain)) {
        error = static_cast<int32_t>(hr);
        errorUnsupported = hr == DXGI_ERROR_UNSUPPORTED || hr == E_NOINTERFACE;
        return false;
    }
    format = static_cast<uint32_t>(dxgiFormat);
    srgbView = IsSrgb(dxgiFormat);
    // The display is read again when the game changes its color space or moves
    // to another monitor, and after a display or HDR change (the factory is no longer current).
    const uint32_t serial = flatline::pacer::ColorSpaceSerial();
    HWND window = nullptr;
    if (IDXGISwapChain1* chain1 = nullptr; SUCCEEDED(chain->QueryInterface(__uuidof(IDXGISwapChain1), reinterpret_cast<void**>(&chain1))) && chain1) {
        chain1->GetHwnd(&window);
        chain1->Release();
    }
    const HMONITOR monitor = window ? MonitorFromWindow(window, MONITOR_DEFAULTTONEAREST) : nullptr;
    bool reread = !outputRead || serial != colorSpaceSerial || monitor != outputMonitor || dxgiFormat != outputFormat;
    if (!reread && ++outputChecks >= 120) {   // About twice a second: is the factory still current?
        outputChecks = 0;
        IDXGIFactory1* factory = nullptr;
        if (SUCCEEDED(chain->GetParent(__uuidof(IDXGIFactory1), reinterpret_cast<void**>(&factory))) && factory) {
            reread = !factory->IsCurrent();
            factory->Release();
        }
    }
    if (reread) {
        outputRead = true;
        colorSpaceSerial = serial;
        outputMonitor = monitor;
        outputFormat = dxgiFormat;
        ReadOutput(*this);
    }
    return true;
}

bool Engine::Present(int index) {
    const UINT keep = flags & ~(DXGI_PRESENT_ALLOW_TEARING | DXGI_PRESENT_DO_NOT_WAIT | DXGI_PRESENT_RESTART);
    result = CallPresent(chain, index == 0 ? keep : 0, index == 0 ? parameters : nullptr, present, present1);
    return SUCCEEDED(result) && result != DXGI_STATUS_OCCLUDED;
}

Engine* g_engine = nullptr;
void* g_swapChain = nullptr;

void DestroyEngine() {
    delete g_engine;
    g_engine = nullptr;
}

// 1.42: the swap chain the fixes for HDR games couldn't start on (motion clarity
// off), so they aren't tried again every frame. Cleared when the fixes go off.
void* g_gradeFailed = nullptr;

// The engine that draws the fixes for HDR games on this swap chain. A failure
// shows on the HDR tab and isn't tried again every frame.
Engine* EnsureEngine(IDXGISwapChain* swapChain) {
    if (g_swapChain != swapChain) {
        DestroyEngine();
        g_swapChain = swapChain;
    }
    if (g_gradeFailed == swapChain) return nullptr;
    if (!g_engine) {
        HRESULT hr = S_OK;
        Engine* created = nullptr;
        ID3D11Device* d11 = nullptr;
        if (SUCCEEDED(swapChain->GetDevice(__uuidof(ID3D11Device), reinterpret_cast<void**>(&d11))) && d11) {
            d11->Release();
            auto* engine = new D3D11Engine();
            if (engine->Init(swapChain)) created = engine;
            else { hr = engine->hr; delete engine; }
        } else {
            auto* engine = new D3D12Engine();
            if (engine->Init(swapChain)) created = engine;
            else { hr = engine->hr; delete engine; }
        }
        if (!created) {
            const bool unsupported = hr == E_NOINTERFACE || hr == DXGI_ERROR_UNSUPPORTED || hr == E_NOTIMPL;
            g_gradeFailed = swapChain;
            WriteHdrFixState(unsupported ? core::kHdrFixUnsupported : core::kHdrFixFailed);
            return nullptr;
        }
        DXGI_SWAP_CHAIN_DESC desc{};
        swapChain->GetDesc(&desc);
        created->window = desc.OutputWindow;
        g_engine = created;
    }
    return g_engine;
}

} // namespace

// 1.41: a 10-bit buffer is HDR10 only with the PQ color space the game set
// (many Unreal Engine games draw SDR into 10-bit buffers); core/hdr.h.
void ReadChainOutput(IDXGISwapChain* chain, DXGI_FORMAT format, int& encoding, double& peakNits, double& fullFrameNits) {
    encoding = 0;
    peakNits = 0;
    fullFrameNits = 0;
    IDXGIOutput* output = nullptr;
    IDXGIOutput6* output6 = nullptr;
    DXGI_OUTPUT_DESC1 desc{};
    bool haveDesc = false;
    if (SUCCEEDED(chain->GetContainingOutput(&output)) && output) {
        if (SUCCEEDED(output->QueryInterface(__uuidof(IDXGIOutput6), reinterpret_cast<void**>(&output6))) && output6)
            haveDesc = SUCCEEDED(output6->GetDesc1(&desc));
    }
    if (output6) output6->Release();
    if (output) output->Release();
    const bool hdrDisplay = haveDesc && desc.ColorSpace == DXGI_COLOR_SPACE_RGB_FULL_G2084_NONE_P2020;
    encoding = spikebuster::core::MotionEncodingFor(spikebuster::core::DxgiHdrSignal(static_cast<uint32_t>(format), flatline::pacer::ColorSpaceOf(chain), hdrDisplay));
    if (encoding) peakNits = haveDesc && desc.MaxLuminance >= 200.0f ? desc.MaxLuminance : 800.0;
    fullFrameNits = encoding && haveDesc ? desc.MaxFullFrameLuminance : 0.0;
}

void NoteQueue(ID3D12CommandQueue* queue) { t_lastQueue = queue; }
ID3D12CommandQueue* LastQueue() { return t_lastQueue; }

namespace {
bool g_presenterUsed = false;   // A frame went to the presenter since motion clarity was last off.
}

// Motion clarity was turned off (the game's next frame after it, on any API):
// the presenter is gone before that frame shows, and the state says off again.
void EndMotion() {
    if (Enabled()) return;
    auto* b = HostInfo().block;
    if (g_presenterUsed) {
        g_presenterUsed = false;
        presenter::Stop();
        Reset();
    }
    if (b && b->motionState != static_cast<int32_t>(core::MotionState::Off)) {
        SetState(core::MotionState::Off);
        b->motionWait = static_cast<int32_t>(core::MotionWait::None);   // Off is no reason to wait (1.63); what was seen stays.
    }
}

bool Present(IDXGISwapChain* swapChain, UINT syncInterval, UINT flags, const DXGI_PRESENT_PARAMETERS* parameters,
             PresentFn present, Present1Fn present1, HRESULT& result) {
    // Motion clarity: the frame goes to the presenter, which draws the fixes for
    // HDR games with it. While it isn't running (starting, the game's window not
    // in front, not supported here) the frame is presented as usual, below.
    if (Enabled()) {
        g_presenterUsed = true;
        // DO_NOT_WAIT may be refused and sent again: the frame would be handed over
        // twice. A game that presents that way runs as usual, and the Motion tab says so.
        if (flags & DXGI_PRESENT_DO_NOT_WAIT) NoteUnsupported(core::kMotionApiNone, core::kMotionErrorFormat);
        else if (presenter::Submit(swapChain, syncInterval, flags, parameters, present, present1, result)) return true;
    }
    if (HdrFixWanted()) {
        // 1.42: the fixes are drawn into the game's frame and it is presented as
        // the game asked (VRR, tearing and its own sync interval kept).
        // DO_NOT_WAIT may be refused and sent again: grading it twice would apply the fixes twice.
        if (flags & (DXGI_PRESENT_DO_NOT_WAIT | DXGI_PRESENT_TEST)) return false;
        Engine* engine = EnsureEngine(swapChain);
        if (!engine) return false;   // EnsureEngine wrote why.
        engine->chain = swapChain;
        GradeFrame(*engine);
        return false;   // The caller presents the frame.
    }
    g_gradeFailed = nullptr;
    WriteHdrFixState(core::kHdrFixOff);
    if (g_engine || g_swapChain) { DestroyEngine(); g_swapChain = nullptr; }
    return false;
}

} // namespace flatline::motion
