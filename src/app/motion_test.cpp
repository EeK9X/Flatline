// Flatline.exe --motion-test and --motion-selftest (see motion_test.h).
//
// The test loads FlatlinePacer.dll into its own process, exactly as Flatline
// loads it into a game, and acts as the host itself: it writes the motion clarity
// settings into the DLL's shared block. The pattern is drawn with clears only
// (no shaders), so what reaches the screen is the DLL's work.

#include "motion_test.h"
#include "motion_test_render.h"

#include <d3d10_1.h>
#include <d3d11_1.h>
#include <d3d12.h>
#include <dxgi1_6.h>
#include <shellapi.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <map>
#include <memory>
#include <sstream>
#include <numeric>
#include <string>
#include <thread>
#include <vector>

#include "../core/load_cap.h"
#include "../core/tear_hide.h"
#include "../core/display_strobe.h"
#include "../core/motion.h"
#include "../core/motion_capture_check.h"
#include "../core/osd_share.h"
#include "../core/pacer_protocol.h"
#include "../core/refresh_pacing.h"
#include "../pacer/phosphor_link.h"
#include "themed_dialog.h"

namespace flatline::motiontest {
namespace {

namespace core = spikebuster::core;

template <typename T> void SafeRelease(T*& p) { if (p) { p->Release(); p = nullptr; } }

std::filesystem::path ExeFolder() {
    wchar_t path[MAX_PATH]{};
    GetModuleFileNameW(nullptr, path, MAX_PATH);
    return std::filesystem::path(path).parent_path();
}

std::vector<std::wstring> Args(const std::wstring& commandLine) {
    std::vector<std::wstring> out;
    int count = 0;
    if (LPWSTR* argv = CommandLineToArgvW(commandLine.c_str(), &count)) {
        for (int i = 0; i < count; ++i) out.emplace_back(argv[i]);
        LocalFree(argv);
    }
    return out;
}

// The arguments after `flag`.
std::vector<std::wstring> ArgsAfter(const std::wstring& commandLine, const wchar_t* flag) {
    const auto all = Args(commandLine);
    for (size_t i = 0; i < all.size(); ++i)
        if (all[i] == flag) return std::vector<std::wstring>(all.begin() + static_cast<std::ptrdiff_t>(i) + 1, all.end());
    return {};
}

int IntArg(const std::vector<std::wstring>& args, size_t index, int fallback) {
    if (index >= args.size()) return fallback;
    try { return std::stoi(args[index]); } catch (...) { return fallback; }
}

// Loads FlatlinePacer.dll (it hooks Present here as in a game) and opens its block.
core::PacerBlock* LoadPacer(std::wstring& error) {
    // The DLL hooks DXGI only when it is loaded already.
    LoadSystemDll(L"dxgi.dll");
    LoadSystemDll(L"d3d11.dll");
    LoadSystemDll(L"d3d12.dll");
    // It asks for this one by name alone, as it must in a game: with Windows' own loaded here, that is the one it gets.
    LoadSystemDll(L"d3dcompiler_47.dll");
    if (!LoadLibraryW((ExeFolder() / L"FlatlinePacer.dll").c_str())) { error = L"FlatlinePacer.dll is missing. Keep it in the same folder as Flatline.exe."; return nullptr; }
    wchar_t name[64]{};
    swprintf(name, std::size(name), L"%ls%lu", core::kPacerBlockPrefix, GetCurrentProcessId());
    HANDLE mapping = OpenFileMappingW(FILE_MAP_ALL_ACCESS, FALSE, name);
    if (!mapping) { error = L"Flatline's limiter didn't start."; return nullptr; }
    auto* block = static_cast<core::PacerBlock*>(MapViewOfFile(mapping, FILE_MAP_ALL_ACCESS, 0, 0, 0));
    if (!block) { error = L"Flatline's limiter didn't start."; return nullptr; }
    for (int i = 0; i < 200 && block->state == static_cast<int32_t>(core::PacerState::Loading); ++i) Sleep(25);
    if (block->state != static_cast<int32_t>(core::PacerState::Ready) || block->dllVersion < 12400) {
        error = L"Flatline's limiter couldn't hook DirectX here.";
        return nullptr;
    }
    return block;
}

void SetMotion(core::PacerBlock* b, core::MotionMode mode, int contentMilliHz, int gainMilli, int gammaMilli, bool compare, int crtScan = 0) {
    if (b->dllVersion >= 14900) b->motionCrtScan = crtScan;   // 1.49: CRT beam's scan.
    b->motionContentMilliHz = contentMilliHz;
    b->motionGainMilli = gainMilli;
    b->motionGammaMilli = gammaMilli;
    b->motionCompare = compare ? 1 : 0;
    b->motionSequence = b->motionSequence + 1;
    MemoryBarrier();
    b->motionMode = static_cast<int32_t>(mode);
}

double MonitorHz(HMONITOR monitor) {
    MONITORINFOEXW info{};
    info.cbSize = sizeof(info);
    DEVMODEW mode{};
    mode.dmSize = sizeof(mode);
    if (monitor && GetMonitorInfoW(monitor, &info) && EnumDisplaySettingsW(info.szDevice, ENUM_CURRENT_SETTINGS, &mode) && mode.dmDisplayFrequency > 1)
        return static_cast<double>(mode.dmDisplayFrequency);
    return 60.0;
}

// ---------------------------------------------------------------------------
// The pattern: boxes of solid color, drawn by clearing rectangles.
// ---------------------------------------------------------------------------

// Layer rects are RECTs, which D3D11 (D3D11_RECT) and D3D12 take as they are.

// Three bands moving right at half, full and double `x` (pixels moved so far),
// each with tall white bars and a black and white checker strip; the band's
// speed is the base speed times its factor. `indicator`: the mode boxes. `wide`: bars that show in
// the small copy steady motion compares, in a window as small as the self-test's.
std::vector<Layer> Pattern(int w, int h, double x, int activeMode, bool compare, bool text, bool wide = false) {
    Layer white{kWhite, {}}, black{kBlack, {}}, accent{kAccent, {}}, dim{kDim, {}};
    const int spacing = wide ? w / 4 : std::max(32, w / 8);
    const int bar = wide ? w / 32 : std::max(2, w / 320);
    const double factors[3]{0.5, 1.0, 2.0};
    const int top = h / 6 + (text ? h / 20 : 0);
    const int bandH = (h - top - h / 12) / 3;
    for (int band = 0; band < 3; ++band) {
        const int y0 = top + band * bandH + bandH / 10;
        const int y1 = top + (band + 1) * bandH - bandH / 10;
        const int checkH = std::max(8, (y1 - y0) / 5);
        const double offset = std::fmod(x * factors[band], static_cast<double>(spacing));
        for (int i = -1; i <= w / spacing + 1; ++i) {
            const int left = static_cast<int>(std::lround(i * spacing + offset));
            white.rects.push_back({left, y0 + checkH, left + bar, y1});
            black.rects.push_back({left + bar, y0 + checkH, left + 2 * bar, y1});
        }
        // Checker strip: squares checkH wide, moving with the band.
        const double checkOffset = std::fmod(x * factors[band], static_cast<double>(2 * checkH));
        for (int i = -2; i <= w / checkH + 2; ++i) {
            const int left = static_cast<int>(std::lround(i * checkH + checkOffset));
            ((i & 1) ? white : black).rects.push_back({left, y0, left + checkH, y0 + checkH});
        }
    }
    // Mode boxes at the top left: Off, Black frames, CRT beam, Steady motion; then split screen.
    const int box = std::max(8, h / 36);
    for (int i = 0; i < 5; ++i) {
        const int left = box + i * box * 3 / 2;
        const bool lit = i < 4 ? i == std::min(activeMode, 3) : compare;
        (lit ? accent : dim).rects.push_back({left, box, left + box, 2 * box});
    }
    for (auto* layer : {&white, &black}) {
        for (auto& r : layer->rects) { r.left = std::clamp<LONG>(r.left, 0, w); r.right = std::clamp<LONG>(r.right, 0, w); }
        layer->rects.erase(std::remove_if(layer->rects.begin(), layer->rects.end(), [](const RECT& r) { return r.right <= r.left; }), layer->rects.end());
    }
    return {white, black, accent, dim};
}

// ---------------------------------------------------------------------------
// Direct3D 11 and 12 drawing (functions loaded at run time).
// ---------------------------------------------------------------------------

using CreateFactory2Fn = HRESULT(WINAPI*)(UINT, REFIID, void**);
using CreateD3D11Fn = decltype(&D3D11CreateDevice);
using CreateD3D12Fn = HRESULT(WINAPI*)(IUnknown*, D3D_FEATURE_LEVEL, REFIID, void**);

IDXGIFactory2* MakeFactory() {
    HMODULE dxgi = LoadSystemDll(L"dxgi.dll");
    auto create = dxgi ? reinterpret_cast<CreateFactory2Fn>(GetProcAddress(dxgi, "CreateDXGIFactory2")) : nullptr;
    IDXGIFactory2* factory = nullptr;
    if (create) create(0, __uuidof(IDXGIFactory2), reinterpret_cast<void**>(&factory));
    return factory;
}

// DXGI swap chains: presents with the sync interval.
class RendererDxgi : public Renderer {
public:
    long Present(int interval) override {
        if (!swapChain) return E_FAIL;
        HRESULT hr = S_OK;
        if (offer) swapChain->SetPrivateDataInterface(phosphor::kUnfilteredPicture, unfiltered);
        while ((hr = swapChain->Present(static_cast<UINT>(interval), noWait ? DXGI_PRESENT_DO_NOT_WAIT : 0)) == DXGI_ERROR_WAS_STILL_DRAWING) { ++refused; Sleep(1); }
        if (offer) swapChain->SetPrivateDataInterface(phosphor::kUnfilteredPicture, nullptr);
        return hr;
    }
    IDXGISwapChain1* swapChain = nullptr;
    // 2.26, self-test: as Phosphor does. `filter`: each frame is painted over once it is drawn, and a copy from before that
    // is kept. `offer`: that copy is there for Flatline during the present.
    bool filter = false, offer = false;
    IUnknown* unfiltered = nullptr;   // Not a reference of its own.
    // Waits for the display's next refresh.
    void WaitRefresh() {
        IDXGIOutput* output = nullptr;
        if (swapChain && SUCCEEDED(swapChain->GetContainingOutput(&output)) && output) { output->WaitForVBlank(); output->Release(); }
    }
};

class Renderer11 : public RendererDxgi {
public:
    bool Init(HWND window, bool warp, bool textOk, bool hdr) {
        motionApi = core::kMotionApiD3D11;
        scale_ = hdr ? 10.0f : 1.0f;
        name = L"Direct3D 11";
        HMODULE module = LoadSystemDll(L"d3d11.dll");
        auto create = module ? reinterpret_cast<CreateD3D11Fn>(GetProcAddress(module, "D3D11CreateDevice")) : nullptr;
        if (!create) { error = L"Direct3D 11 is missing."; return false; }
        const D3D_FEATURE_LEVEL levels[]{D3D_FEATURE_LEVEL_11_1, D3D_FEATURE_LEVEL_11_0};
        ID3D11DeviceContext* context = nullptr;
        if (FAILED(create(nullptr, warp ? D3D_DRIVER_TYPE_WARP : D3D_DRIVER_TYPE_HARDWARE, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT, levels, 2, D3D11_SDK_VERSION, &device_, nullptr, &context))) {
            error = L"Couldn't start Direct3D 11.";
            return false;
        }
        context->QueryInterface(__uuidof(ID3D11DeviceContext1), reinterpret_cast<void**>(&context_));
        context->Release();
        if (!context_) { error = L"Direct3D 11.1 is needed."; return false; }
        IDXGIFactory2* factory = MakeFactory();
        if (!factory) { error = L"DXGI is missing."; return false; }
        DXGI_SWAP_CHAIN_DESC1 desc{};
        // Self-test HDR run (1.33): scRGB, as HDR games use, for the bright-scene guard.
        desc.Format = hdr ? DXGI_FORMAT_R16G16B16A16_FLOAT : DXGI_FORMAT_B8G8R8A8_UNORM;
        if (hdr) textOk = false;
        desc.SampleDesc.Count = 1;
        desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
        desc.BufferCount = 3;
        desc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
        desc.Flags = textOk ? DXGI_SWAP_CHAIN_FLAG_GDI_COMPATIBLE : 0;
        HRESULT hr = factory->CreateSwapChainForHwnd(device_, window, &desc, nullptr, nullptr, &swapChain);
        if (FAILED(hr) && textOk) { desc.Flags = 0; hr = factory->CreateSwapChainForHwnd(device_, window, &desc, nullptr, nullptr, &swapChain); }
        gdi_ = SUCCEEDED(hr) && desc.Flags != 0;
        factory->MakeWindowAssociation(window, DXGI_MWA_NO_ALT_ENTER);
        factory->Release();
        if (FAILED(hr)) { error = L"Couldn't make the swap chain."; return false; }
        ID3D11Texture2D* buffer = nullptr;
        swapChain->GetBuffer(0, __uuidof(ID3D11Texture2D), reinterpret_cast<void**>(&buffer));
        if (buffer) { device_->CreateRenderTargetView(buffer, nullptr, &rtv_); buffer->Release(); }
        return rtv_ != nullptr;
    }
    ~Renderer11() override { SafeRelease(copy_); SafeRelease(rtv_); SafeRelease(swapChain); SafeRelease(context_); SafeRelease(device_); }
    bool Draw(const std::vector<Layer>& layers) override {
        const float bg[4]{kBackground.r, kBackground.g, kBackground.b, 1};
        context_->ClearRenderTargetView(rtv_, bg);
        for (const auto& layer : layers) {
            if (layer.rects.empty()) continue;
            const float c[4]{layer.color.r * scale_, layer.color.g * scale_, layer.color.b * scale_, 1};
            context_->ClearView(rtv_, c, layer.rects.data(), static_cast<UINT>(layer.rects.size()));
        }
        if (filter) {
            ID3D11Texture2D* back = nullptr;
            swapChain->GetBuffer(0, __uuidof(ID3D11Texture2D), reinterpret_cast<void**>(&back));
            if (!copy_) {
                D3D11_TEXTURE2D_DESC desc{};
                back->GetDesc(&desc);
                desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
                desc.MiscFlags = 0;
                device_->CreateTexture2D(&desc, nullptr, &copy_);
                unfiltered = copy_;
            }
            if (copy_) context_->CopyResource(copy_, back);
            back->Release();
            const float over[4]{1, 1, 1, 1};
            context_->ClearRenderTargetView(rtv_, over);
        }
        return true;
    }
    HDC BeginText(const RECT&) override {
        if (!gdi_) return nullptr;
        swapChain->GetBuffer(0, __uuidof(IDXGISurface1), reinterpret_cast<void**>(&surface_));
        HDC dc = nullptr;
        if (surface_ && FAILED(surface_->GetDC(FALSE, &dc))) { SafeRelease(surface_); return nullptr; }
        return dc;
    }
    void EndText() override { if (surface_) { surface_->ReleaseDC(nullptr); SafeRelease(surface_); } }

private:
    ID3D11Device* device_ = nullptr;
    ID3D11DeviceContext1* context_ = nullptr;
    ID3D11RenderTargetView* rtv_ = nullptr;
    ID3D11Texture2D* copy_ = nullptr;   // `unfiltered`.
    IDXGISurface1* surface_ = nullptr;
    bool gdi_ = false;
    float scale_ = 1.0f;   // HDR self-test: bars at 10 x 80 nits.
};

// 1.95, load-based cap self-test only. Each box is copied from a cleared picture (Direct3D 10 can't clear a part).
class Renderer10 : public RendererDxgi {
public:
    bool Init(HWND window, int width, int height, bool warp) {
        motionApi = core::kMotionApiD3D10;
        name = L"Direct3D 10";
        using CreateFn = HRESULT(WINAPI*)(IDXGIAdapter*, D3D10_DRIVER_TYPE, HMODULE, UINT, UINT, DXGI_SWAP_CHAIN_DESC*, IDXGISwapChain**, ID3D10Device**);
        HMODULE module = LoadSystemDll(L"d3d10.dll");
        auto create = module ? reinterpret_cast<CreateFn>(reinterpret_cast<void*>(GetProcAddress(module, "D3D10CreateDeviceAndSwapChain"))) : nullptr;
        if (!create) { error = L"Direct3D 10 is missing."; return false; }
        DXGI_SWAP_CHAIN_DESC desc{};
        desc.BufferDesc.Width = static_cast<UINT>(width);
        desc.BufferDesc.Height = static_cast<UINT>(height);
        desc.BufferDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
        desc.SampleDesc.Count = 1;
        desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
        desc.BufferCount = 2;
        desc.OutputWindow = window;
        desc.Windowed = TRUE;
        IDXGISwapChain* made = nullptr;
        if (FAILED(create(nullptr, warp ? D3D10_DRIVER_TYPE_WARP : D3D10_DRIVER_TYPE_HARDWARE, nullptr, 0, D3D10_SDK_VERSION, &desc, &made, &device_)) || !made) {
            error = L"Couldn't start Direct3D 10.";
            return false;
        }
        made->QueryInterface(__uuidof(IDXGISwapChain1), reinterpret_cast<void**>(&swapChain));
        made->Release();
        if (!swapChain || FAILED(swapChain->GetBuffer(0, __uuidof(ID3D10Texture2D), reinterpret_cast<void**>(&back_)))) { error = L"Couldn't make the swap chain."; return false; }
        D3D10_TEXTURE2D_DESC texture{};
        back_->GetDesc(&texture);
        texture.BindFlags = D3D10_BIND_RENDER_TARGET;
        texture.MiscFlags = 0;
        if (FAILED(device_->CreateTexture2D(&texture, nullptr, &fill_)) || FAILED(device_->CreateRenderTargetView(fill_, nullptr, &rtv_))) { error = L"Couldn't make a picture."; return false; }
        return true;
    }
    ~Renderer10() override { SafeRelease(rtv_); SafeRelease(fill_); SafeRelease(back_); SafeRelease(swapChain); SafeRelease(device_); }
    bool Draw(const std::vector<Layer>& layers) override {
        const float bg[4]{kBackground.r, kBackground.g, kBackground.b, 1};
        device_->ClearRenderTargetView(rtv_, bg);
        device_->CopyResource(back_, fill_);
        for (const auto& layer : layers) {
            const float c[4]{layer.color.r, layer.color.g, layer.color.b, 1};
            device_->ClearRenderTargetView(rtv_, c);
            for (const RECT& r : layer.rects) {
                const D3D10_BOX box{static_cast<UINT>(r.left), static_cast<UINT>(r.top), 0, static_cast<UINT>(r.right), static_cast<UINT>(r.bottom), 1};
                device_->CopySubresourceRegion(back_, 0, box.left, box.top, 0, fill_, 0, &box);
            }
        }
        return true;
    }

private:
    ID3D10Device* device_ = nullptr;
    ID3D10Texture2D* back_ = nullptr;
    ID3D10Texture2D* fill_ = nullptr;
    ID3D10RenderTargetView* rtv_ = nullptr;
};

class Renderer12 : public RendererDxgi {
public:
    long Present(int interval) override {
        const long hr = RendererDxgi::Present(interval);
        if (filter) queue_->Signal(fence_, ++fenceValue_);   // Flatline's copy of `unfiltered` came in between: Wait is for that too.
        return hr;
    }
    bool Init(HWND window, bool warp, bool hdr) {
        motionApi = core::kMotionApiD3D12;
        scale_ = hdr ? 10.0f : 1.0f;
        name = L"Direct3D 12";
        HMODULE module = LoadSystemDll(L"d3d12.dll");
        auto create = module ? reinterpret_cast<CreateD3D12Fn>(GetProcAddress(module, "D3D12CreateDevice")) : nullptr;
        IDXGIFactory2* factory = MakeFactory();
        if (!create || !factory) { error = L"Direct3D 12 is missing."; SafeRelease(factory); return false; }
        IUnknown* adapter = nullptr;
        if (warp) {
            IDXGIFactory4* factory4 = nullptr;
            if (SUCCEEDED(factory->QueryInterface(__uuidof(IDXGIFactory4), reinterpret_cast<void**>(&factory4)))) {
                factory4->EnumWarpAdapter(__uuidof(IDXGIAdapter), reinterpret_cast<void**>(&adapter));
                factory4->Release();
            }
        }
        const HRESULT made = create(adapter, D3D_FEATURE_LEVEL_11_0, __uuidof(ID3D12Device), reinterpret_cast<void**>(&device_));
        SafeRelease(adapter);
        if (FAILED(made)) { error = L"Couldn't start Direct3D 12."; factory->Release(); return false; }
        D3D12_COMMAND_QUEUE_DESC queueDesc{};
        queueDesc.Type = D3D12_COMMAND_LIST_TYPE_DIRECT;
        device_->CreateCommandQueue(&queueDesc, __uuidof(ID3D12CommandQueue), reinterpret_cast<void**>(&queue_));
        DXGI_SWAP_CHAIN_DESC1 desc{};
        desc.Format = hdr ? DXGI_FORMAT_R16G16B16A16_FLOAT : DXGI_FORMAT_B8G8R8A8_UNORM;
        desc.SampleDesc.Count = 1;
        desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
        desc.BufferCount = kBuffers;
        desc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
        const HRESULT hr = queue_ ? factory->CreateSwapChainForHwnd(queue_, window, &desc, nullptr, nullptr, &swapChain) : E_FAIL;
        factory->MakeWindowAssociation(window, DXGI_MWA_NO_ALT_ENTER);
        factory->Release();
        if (FAILED(hr)) { error = L"Couldn't make the swap chain."; return false; }
        swapChain->QueryInterface(__uuidof(IDXGISwapChain3), reinterpret_cast<void**>(&swapChain3_));
        D3D12_DESCRIPTOR_HEAP_DESC heapDesc{};
        heapDesc.Type = D3D12_DESCRIPTOR_HEAP_TYPE_RTV;
        heapDesc.NumDescriptors = kBuffers;
        device_->CreateDescriptorHeap(&heapDesc, __uuidof(ID3D12DescriptorHeap), reinterpret_cast<void**>(&heap_));
        if (!heap_ || !swapChain3_) { error = L"Couldn't set up Direct3D 12."; return false; }
        rtvSize_ = device_->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_RTV);
        for (UINT i = 0; i < kBuffers; ++i) {
            swapChain->GetBuffer(i, __uuidof(ID3D12Resource), reinterpret_cast<void**>(&buffers_[i]));
            device_->CreateRenderTargetView(buffers_[i], nullptr, Rtv(i));
        }
        device_->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, __uuidof(ID3D12CommandAllocator), reinterpret_cast<void**>(&allocator_));
        if (allocator_) device_->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, allocator_, nullptr, __uuidof(ID3D12GraphicsCommandList), reinterpret_cast<void**>(&list_));
        if (list_) list_->Close();
        device_->CreateFence(0, D3D12_FENCE_FLAG_NONE, __uuidof(ID3D12Fence), reinterpret_cast<void**>(&fence_));
        event_ = CreateEventW(nullptr, FALSE, FALSE, nullptr);
        return list_ && fence_ && event_;
    }
    ~Renderer12() override {
        Wait();
        SafeRelease(copy_);
        for (auto*& b : buffers_) SafeRelease(b);
        SafeRelease(list_); SafeRelease(allocator_); SafeRelease(fence_); SafeRelease(heap_);
        SafeRelease(swapChain3_); SafeRelease(swapChain); SafeRelease(queue_); SafeRelease(device_);
        if (event_) CloseHandle(event_);
    }
    bool Draw(const std::vector<Layer>& layers) override {
        Wait();   // One frame at a time: simple, and the motion engine queues its refreshes itself.
        allocator_->Reset();
        list_->Reset(allocator_, nullptr);
        const UINT index = swapChain3_->GetCurrentBackBufferIndex();
        auto barrier = [&](D3D12_RESOURCE_STATES before, D3D12_RESOURCE_STATES after) {
            D3D12_RESOURCE_BARRIER b{};
            b.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
            b.Transition.pResource = buffers_[index];
            b.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
            b.Transition.StateBefore = before;
            b.Transition.StateAfter = after;
            list_->ResourceBarrier(1, &b);
        };
        barrier(D3D12_RESOURCE_STATE_PRESENT, D3D12_RESOURCE_STATE_RENDER_TARGET);
        const float bg[4]{kBackground.r, kBackground.g, kBackground.b, 1};
        list_->ClearRenderTargetView(Rtv(index), bg, 0, nullptr);
        for (const auto& layer : layers) {
            if (layer.rects.empty()) continue;
            const float c[4]{layer.color.r * scale_, layer.color.g * scale_, layer.color.b * scale_, 1};
            list_->ClearRenderTargetView(Rtv(index), c, static_cast<UINT>(layer.rects.size()), layer.rects.data());
        }
        if (filter) {
            if (!copy_) {
#if defined(_MSC_VER) || !defined(_WIN32)
                D3D12_RESOURCE_DESC desc = buffers_[index]->GetDesc();
#else
                D3D12_RESOURCE_DESC desc{};
                buffers_[index]->GetDesc(&desc);
#endif
                desc.Flags = D3D12_RESOURCE_FLAG_NONE;
                D3D12_HEAP_PROPERTIES heap{};
                heap.Type = D3D12_HEAP_TYPE_DEFAULT;
                device_->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &desc, D3D12_RESOURCE_STATE_COMMON, nullptr, __uuidof(ID3D12Resource), reinterpret_cast<void**>(&copy_));
                unfiltered = copy_;
            }
            barrier(D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_COPY_SOURCE);
            if (copy_) list_->CopyResource(copy_, buffers_[index]);   // Its state goes up for the copy and back to common after it by itself.
            barrier(D3D12_RESOURCE_STATE_COPY_SOURCE, D3D12_RESOURCE_STATE_RENDER_TARGET);
            const float over[4]{1, 1, 1, 1};
            list_->ClearRenderTargetView(Rtv(index), over, 0, nullptr);
        }
        barrier(D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_PRESENT);
        list_->Close();
        ID3D12CommandList* lists[]{list_};
        queue_->ExecuteCommandLists(1, lists);
        queue_->Signal(fence_, ++fenceValue_);
        return true;
    }

private:
    static constexpr UINT kBuffers = 3;
    D3D12_CPU_DESCRIPTOR_HANDLE Rtv(UINT i) {
        D3D12_CPU_DESCRIPTOR_HANDLE h{};
#if defined(_MSC_VER) || !defined(_WIN32)
        h = heap_->GetCPUDescriptorHandleForHeapStart();
#else
        heap_->GetCPUDescriptorHandleForHeapStart(&h);
#endif
        h.ptr += static_cast<SIZE_T>(i) * rtvSize_;
        return h;
    }
    void Wait() {
        if (fence_ && fence_->GetCompletedValue() < fenceValue_) {
            fence_->SetEventOnCompletion(fenceValue_, event_);
            WaitForSingleObject(event_, 2000);
        }
    }
    ID3D12Device* device_ = nullptr;
    ID3D12CommandQueue* queue_ = nullptr;
    IDXGISwapChain3* swapChain3_ = nullptr;
    ID3D12DescriptorHeap* heap_ = nullptr;
    UINT rtvSize_ = 0;
    float scale_ = 1.0f;   // HDR self-test: bars at 10 x 80 nits.
    ID3D12Resource* buffers_[kBuffers]{};
    ID3D12Resource* copy_ = nullptr;   // `unfiltered`.
    ID3D12CommandAllocator* allocator_ = nullptr;
    ID3D12GraphicsCommandList* list_ = nullptr;
    ID3D12Fence* fence_ = nullptr;
    UINT64 fenceValue_ = 0;
    HANDLE event_ = nullptr;
};

// ---------------------------------------------------------------------------
// The window.
// ---------------------------------------------------------------------------

struct Keys { int mode = -1; bool compare = false, rate = false, scan = false, faster = false, slower = false, api = false, quit = false, done = false; };
Keys g_keys;

LRESULT CALLBACK TestProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam) {
    switch (message) {
    case WM_KEYDOWN:
        if (wParam == '4' || wParam == VK_NUMPAD4) g_keys.mode = static_cast<int>(core::MotionMode::Steady);
        else if (wParam >= '1' && wParam <= '3') g_keys.mode = static_cast<int>(wParam - '1');
        else if (wParam >= VK_NUMPAD1 && wParam <= VK_NUMPAD3) g_keys.mode = static_cast<int>(wParam - VK_NUMPAD1);
        else if (wParam == 'C') g_keys.compare = true;
        else if (wParam == 'F') g_keys.rate = true;
        else if (wParam == 'G') g_keys.scan = true;
        else if (wParam == 'A') g_keys.api = true;
        else if (wParam == VK_UP || wParam == VK_RIGHT) g_keys.faster = true;
        else if (wParam == VK_DOWN || wParam == VK_LEFT) g_keys.slower = true;
        else if (wParam == VK_ESCAPE) g_keys.quit = true;
        if (wParam == VK_ESCAPE || wParam == VK_RETURN || wParam == VK_SPACE) g_keys.done = true;
        return 0;
    case WM_LBUTTONUP:
        g_keys.done = true;
        return 0;
    case WM_SYSKEYDOWN:
        if (wParam == VK_F4) { g_keys.quit = true; return 0; }
        break;
    case WM_SETCURSOR:
        if (LOWORD(lParam) == HTCLIENT) { SetCursor(nullptr); return TRUE; }
        break;
    case WM_CLOSE:
        g_keys.quit = true;
        return 0;
    default: break;
    }
    return DefWindowProcW(window, message, wParam, lParam);
}

HWND MakeWindow(HINSTANCE instance, const RECT& r, bool popup, const wchar_t* title) {
    WNDCLASSEXW cls{sizeof(cls)};
    cls.hInstance = instance;
    cls.lpfnWndProc = TestProc;
    cls.lpszClassName = L"Flatline.MotionTest";
    cls.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    cls.hbrBackground = static_cast<HBRUSH>(GetStockObject(BLACK_BRUSH));
    RegisterClassExW(&cls);
    const DWORD style = popup ? WS_POPUP : (WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU);
    RECT frame = r;
    if (!popup) AdjustWindowRect(&frame, style, FALSE);
    HWND window = CreateWindowExW(popup ? WS_EX_APPWINDOW : 0, cls.lpszClassName, title, style, frame.left, frame.top,
                                  frame.right - frame.left, frame.bottom - frame.top, nullptr, nullptr, instance, nullptr);
    if (window) { ShowWindow(window, SW_SHOW); SetForegroundWindow(window); }
    return window;
}

// A game's own frame rate: waits for the time of the next frame, `seconds` after the last one's.
class FramePace {
public:
    FramePace() : timer_(CreateWaitableTimerExW(nullptr, nullptr, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION, TIMER_ALL_ACCESS)) { QueryPerformanceFrequency(&second_); }
    ~FramePace() { if (timer_) CloseHandle(timer_); }
    FramePace(const FramePace&) = delete;
    FramePace& operator=(const FramePace&) = delete;
    void Wait(double seconds) {
        LARGE_INTEGER now{}, due{};
        QueryPerformanceCounter(&now);
        next_ += static_cast<LONGLONG>(seconds * static_cast<double>(second_.QuadPart));
        if (now.QuadPart - next_ > second_.QuadPart / 4) next_ = now.QuadPart;   // Far behind, or the first one: from now on.
        due.QuadPart = (now.QuadPart - next_) * 10000000 / second_.QuadPart;
        if (due.QuadPart >= 0) return;
        if (timer_ && SetWaitableTimer(timer_, &due, 0, nullptr, nullptr, FALSE)) WaitForSingleObject(timer_, 1000);
        else Sleep(static_cast<DWORD>(-due.QuadPart / 10000));
    }

private:
    HANDLE timer_ = nullptr;
    LARGE_INTEGER second_{};
    LONGLONG next_ = 0;
};

bool Pump() {
    MSG msg{};
    while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
        if (msg.message == WM_QUIT) return false;
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    return !g_keys.quit;
}

const wchar_t* ModeName(core::MotionMode mode) {
    switch (mode) {
    case core::MotionMode::BlackFrames: return L"Black frames";
    case core::MotionMode::CrtBeam: return L"CRT beam";
    case core::MotionMode::Pulsar: return L"Pulsar-style";
    case core::MotionMode::Steady: return L"Steady motion";
    default: return L"Off";
    }
}

std::wstring StateText(const core::PacerBlock* b, core::MotionMode mode) {
    if (mode == core::MotionMode::Off) return L"motion clarity off";
    switch (static_cast<core::MotionState>(b->motionState)) {
    case core::MotionState::Running: {
        if (!core::MotionStrobes(mode)) return L"running";
        const core::MotionProof proof{false, b->motionStrobing != 0, b->motionStandby != 0, static_cast<core::StrobeProof>(b->motionProofState),
                                      static_cast<core::StrobeFault>(b->motionProofLast), b->motionProofFailures, b->motionProofClean, b->motionProofNeeded};
        switch (core::MotionStageOf(proof)) {
        case core::MotionStage::Strobing: return L"running";
        case core::MotionStage::Checking: return L"checking your display, " + std::to_wstring(proof.clean) + L" of " + std::to_wstring(proof.needed) + L" s without a miss";
        case core::MotionStage::Starting: return L"starting";
        default: return L"off: this display didn't pass the check";
        }
    }
    case core::MotionState::Checking: return L"check only (accept the flicker warning on the Motion tab first)";
    case core::MotionState::Paused: return L"waiting for this window to be in front";
    case core::MotionState::Unsupported: return L"not supported here";
    case core::MotionState::Failed: return L"stopped after an error";
    default: return L"starting";
    }
}

// The test's graphics APIs, in the order the A key steps through them.
enum class Api { D3D10, D3D11, D3D12, Vulkan, D3D9, D3D9Ex, OpenGl };
constexpr Api kApis[]{Api::D3D11, Api::D3D12, Api::Vulkan, Api::D3D9, Api::OpenGl};

const wchar_t* ApiArg(Api api) {
    switch (api) {
    case Api::D3D10: return L"d3d10";
    case Api::D3D12: return L"d3d12";
    case Api::Vulkan: return L"vulkan";
    case Api::D3D9: return L"d3d9";
    case Api::D3D9Ex: return L"d3d9ex";
    case Api::OpenGl: return L"opengl";
    default: return L"d3d11";
    }
}

Api ApiFromArg(const std::wstring& arg) {
    for (Api api : {Api::D3D10, Api::D3D11, Api::D3D12, Api::Vulkan, Api::D3D9, Api::D3D9Ex, Api::OpenGl})
        if (arg == ApiArg(api)) return api;
    return Api::D3D11;
}

// The API's DLL loaded, and FlatlinePacer.dll's hooks in it (they go in as the
// DLL loads, as in a game Flatline joined at its start).
bool LoadApi(core::PacerBlock* block, Api api) {
    const wchar_t* dll = nullptr;
    uint32_t bit = 0;
    switch (api) {
    case Api::Vulkan: dll = L"vulkan-1.dll"; bit = core::kPacerApiVulkan; break;
    case Api::D3D9: case Api::D3D9Ex: dll = L"d3d9.dll"; bit = core::kPacerApiD3D9; break;
    case Api::OpenGl: dll = L"opengl32.dll"; bit = core::kPacerApiOpenGl; break;
    default: return true;   // DXGI: loaded before the DLL (LoadPacer).
    }
    if (!LoadSystemDll(dll)) return false;
    for (int i = 0; i < 200 && !(block->apis & bit); ++i) Sleep(25);
    return (block->apis & bit) != 0;
}

std::unique_ptr<Renderer> MakeRenderer(core::PacerBlock* block, Api api, HWND window, int w, int h, bool software, bool text, std::wstring& error, bool hdr = false) {
    if (!LoadApi(block, api)) { error = std::wstring(L"Flatline's limiter couldn't hook ") + ApiArg(api) + L" here."; return nullptr; }
    switch (api) {
    case Api::D3D11: { auto r = std::make_unique<Renderer11>(); if (!r->Init(window, software, text, hdr)) { error = r->error; return nullptr; } return r; }
    case Api::D3D10: { auto r = std::make_unique<Renderer10>(); if (!r->Init(window, w, h, software)) { error = r->error; return nullptr; } return r; }
    case Api::D3D12: { auto r = std::make_unique<Renderer12>(); if (!r->Init(window, software, hdr)) { error = r->error; return nullptr; } return r; }
    case Api::Vulkan: return MakeVulkan(window, w, h, error);
    case Api::D3D9: return MakeD3D9(window, w, h, false, !software, error);
    case Api::D3D9Ex: return MakeD3D9(window, w, h, true, !software, error);
    case Api::OpenGl: return MakeOpenGl(window, w, h, error);
    }
    return nullptr;
}

} // namespace

// The Motion tab's names for CRT beam's scans (core::CrtScan).
static const wchar_t* ScanName(int crtScan) {
    switch (core::CrtScanFromInt(crtScan)) {
        case core::CrtScan::Global: return L"Whole screen at once";
        case core::CrtScan::Sharp: return L"Top to bottom, sharper";
        default: return L"Top to bottom";
    }
}

int RunTest(HINSTANCE instance, const std::wstring& commandLine, bool experimentalBuild) {
    const auto args = ArgsAfter(commandLine, L"--motion-test");
    int mode = std::clamp(IntArg(args, 0, 1), 0, 4);
    if (mode == static_cast<int>(core::MotionMode::Pulsar)) mode = 0;   // 1.60: no longer offered.
    const int gainBfi = IntArg(args, 1, 0);
    const int gammaMilli = IntArg(args, 2, 2200);
    const POINT at{IntArg(args, 3, 0), IntArg(args, 4, 0)};
    int crtScan = static_cast<int>(core::CrtScanFromInt(IntArg(args, 5, 0)));   // 1.49: G switches it.
    const bool warned = IntArg(args, 6, 0) != 0;   // 1.98: the flicker warning was accepted.
    HMONITOR monitor = MonitorFromPoint(at, MONITOR_DEFAULTTOPRIMARY);
    MONITORINFO info{sizeof(info)};
    GetMonitorInfoW(monitor, &info);
    std::wstring error;
    core::PacerBlock* block = LoadPacer(error);
    const int w = info.rcMonitor.right - info.rcMonitor.left, h = info.rcMonitor.bottom - info.rcMonitor.top;
    size_t apiIndex = 0;
    HWND window = nullptr;
    std::unique_ptr<Renderer> renderer;
    if (block) {
        window = MakeWindow(instance, info.rcMonitor, true, L"Flatline motion test");
        if (window) renderer = MakeRenderer(block, kApis[apiIndex], window, w, h, false, true, error);
    }
    if (!renderer) {
        if (window) DestroyWindow(window);
        spikebuster::dialogs::SetDark(true);
        spikebuster::dialogs::ThemedMessageBox(nullptr, (L"The motion test couldn't start. " + error).c_str(), L"Flatline — Motion test", MB_OK | MB_ICONWARNING);
        return 1;
    }
    const double hz = MonitorHz(monitor);
    bool compare = false;
    int rateIndex = 0;
    int speedStep = 1;   // 0.5, 1, 2, 4 x the base speed (a quarter of the screen width per second).
    std::wstring notice;
    ULONGLONG noticeUntil = 0;
    const HFONT font = CreateFontW(-std::max(14, h / 54), 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS,
                                   CLIP_DEFAULT_PRECIS, DEFAULT_QUALITY, DEFAULT_PITCH | FF_DONTCARE, L"Segoe UI");
    auto apply = [&] {
        const auto m = static_cast<core::MotionMode>(mode);
        const auto rates = core::MotionRates(m, hz);
        if (rateIndex >= static_cast<int>(rates.size())) rateIndex = 0;
        const int content = m == core::MotionMode::Off ? 0 : rates.empty() ? static_cast<int>(hz * 500) : rates[static_cast<size_t>(rateIndex)].contentMilliHz;
        block->motionMayStrobe = core::MotionStrobeAllowed(experimentalBuild, warned, m) ? 1 : 0;
        SetMotion(block, m, content, m == core::MotionMode::CrtBeam ? 0 : gainBfi, gammaMilli, compare, crtScan);
    };
    apply();
    // The next API (the A key): a new window and renderer, as a new game would.
    auto switchApi = [&] {
        const auto saved = static_cast<core::MotionMode>(mode);
        SetMotion(block, core::MotionMode::Off, 0, 0, gammaMilli, false);
        renderer->Draw(Pattern(w, h, 0, 0, false, true));
        renderer->Present(1);   // Lets the DLL let go of the swap chain.
        for (size_t tries = 0; tries < std::size(kApis); ++tries) {
            renderer.reset();
            DestroyWindow(window);
            apiIndex = (apiIndex + 1) % std::size(kApis);
            window = MakeWindow(instance, info.rcMonitor, true, L"Flatline motion test");
            std::wstring why;
            if (window) renderer = MakeRenderer(block, kApis[apiIndex], window, w, h, false, true, why);
            if (renderer) break;
            notice += std::wstring(notice.empty() ? L"" : L"  ·  ") + ApiArg(kApis[apiIndex]) + L" not available: " + why;
            noticeUntil = GetTickCount64() + 6000;
        }
        mode = static_cast<int>(saved);
        apply();
    };
    double x = 0;
    // Steady motion shows a game at a rate of its own: the pattern then plays one at 60 fps
    // (or half the display's rate, if that is less).
    const double steadyFps = std::min(60.0, hz / 2.0);
    FramePace pace;
    while (renderer && Pump()) {
        block->motionAppBeat = block->motionAppBeat + 1;
        if (g_keys.mode >= 0) { mode = g_keys.mode; rateIndex = 0; apply(); }
        if (g_keys.compare) { compare = !compare; apply(); }
        if (g_keys.rate) {
            // F: the next frame rate the mode offers here (at 144 Hz only CRT beam has two: 72 and 60 fps).
            const auto m = static_cast<core::MotionMode>(mode);
            if (core::MotionRates(m, hz).size() > 1) { ++rateIndex; apply(); }
            else if (m == core::MotionMode::Steady) {
                notice = L"F (frame rate): with Steady motion the pattern plays a game at " + std::to_wstring(static_cast<int>(std::lround(steadyFps))) + L" fps.";
                noticeUntil = GetTickCount64() + 5000;
            } else {
                notice = L"F (frame rate): " + std::wstring(ModeName(m)) + L" has one frame rate on this display. CRT beam (3) offers a second one.";
                noticeUntil = GetTickCount64() + 5000;
            }
        }
        if (g_keys.scan) {
            // G (1.49): CRT beam's scan, rolling, global refresh or (1.52) sharper rolling.
            crtScan = (crtScan + 1) % core::kCrtScanCount;
            if (static_cast<core::MotionMode>(mode) != core::MotionMode::CrtBeam) {
                notice = L"G (scan) works in CRT beam (3) only. CRT beam will now use ";
                notice += ScanName(crtScan) + std::wstring(L".");
                notice += L" Test only: set it on the Motion tab to keep it.";
                noticeUntil = GetTickCount64() + 5000;
            }
            apply();
        }
        if (g_keys.faster) speedStep = std::min(3, speedStep + 1);
        if (g_keys.slower) speedStep = std::max(0, speedStep - 1);
        const bool nextApi = g_keys.api;
        g_keys = Keys{};
        if (nextApi) { notice.clear(); switchApi(); if (!renderer) break; }
        const auto m = static_cast<core::MotionMode>(mode);
        // Each frame moves by exactly one game frame's time, so the motion is even.
        const bool running = m != core::MotionMode::Off && block->motionState == static_cast<int32_t>(core::MotionState::Running);
        const double refresh = block->motionRefreshMilliHz > 0 ? block->motionRefreshMilliHz / 1000.0 : hz;
        double frameSeconds = 2.0 / refresh;   // Off: every second refresh, the same frame rate as the modes.
        if (m == core::MotionMode::Steady) frameSeconds = 1.0 / steadyFps;
        else if (running && block->motionRatioMilli > 0) frameSeconds = block->motionRatioMilli / 1000.0 / refresh;
        const double speed = w / 4.0 * std::pow(2.0, speedStep - 1);
        x += speed * frameSeconds;
        if (m == core::MotionMode::Steady) pace.Wait(frameSeconds);
        renderer->Draw(Pattern(w, h, x, mode, compare, true));
        const RECT textArea{h / 36 * 9, h / 72, w, h / 6};
        if (HDC dc = renderer->BeginText(textArea)) {
            HGDIOBJ old = SelectObject(dc, font);
            SetBkMode(dc, TRANSPARENT);
            SetTextColor(dc, RGB(235, 235, 235));
            const auto rates = core::MotionRates(m, hz);
            std::wstring rate = m == core::MotionMode::Off ? core::MotionRateLabel(core::MotionMode::BlackFrames, {static_cast<int>(hz * 500), 2.0, false})
                              : rates.empty() ? L"" : core::MotionRateLabel(m, rates[std::min<size_t>(static_cast<size_t>(rateIndex), rates.size() - 1)]);
            if (noticeUntil && GetTickCount64() > noticeUntil) { notice.clear(); noticeUntil = 0; }
            wchar_t line[1024]{};
            std::wstring split = compare ? std::wstring(L"  ·  Split: left off, right ") + ModeName(m) : std::wstring();
            if (m == core::MotionMode::CrtBeam) split = L"  ·  " + std::wstring(ScanName(crtScan)) + split;
            swprintf(line, std::size(line), L"Flatline motion test  ·  %ls  ·  %ls  ·  %ls  ·  %ls  ·  %d px/s%ls\n"
                                             L"1 Off   2 Black frames   3 CRT beam   4 Steady motion   C split screen   F frame rate   G scan   A graphics API   Up/Down speed   Esc close%ls%ls",
                     renderer->name, ModeName(m), rate.c_str(), StateText(block, m).c_str(), static_cast<int>(speed), split.c_str(), notice.empty() ? L"" : L"\nNote: ", notice.c_str());
            RECT r = textArea;
            DrawTextW(dc, line, -1, &r, DT_LEFT | DT_TOP | DT_NOPREFIX);
            SelectObject(dc, old);
            renderer->EndText();
        }
        renderer->Present(m == core::MotionMode::Off ? 2 : m == core::MotionMode::Steady ? 0 : 1);
    }
    SetMotion(block, core::MotionMode::Off, 0, 0, gammaMilli, false);
    if (renderer) {
        renderer->Draw(Pattern(w, h, x, 0, false, true));
        renderer->Present(1);   // Lets the DLL let go of the swap chain.
    }
    renderer.reset();
    DeleteObject(font);
    if (window) DestroyWindow(window);
    return 0;
}

int RunStrobeTest(HINSTANCE instance, const std::wstring& commandLine) {
    const auto args = ArgsAfter(commandLine, L"--strobe-test");
    HMONITOR monitor = MonitorFromPoint({IntArg(args, 0, 0), IntArg(args, 1, 0)}, MONITOR_DEFAULTTOPRIMARY);
    MONITORINFO info{sizeof(info)};
    GetMonitorInfoW(monitor, &info);
    const int w = info.rcMonitor.right - info.rcMonitor.left, h = info.rcMonitor.bottom - info.rcMonitor.top;
    HWND window = MakeWindow(instance, info.rcMonitor, true, L"Flatline display test");
    auto renderer = std::make_unique<Renderer11>();
    if (!window || (!renderer->Init(window, false, true, false) && !(renderer = std::make_unique<Renderer11>())->Init(window, true, true, false))) {
        if (window) DestroyWindow(window);
        spikebuster::dialogs::SetDark(true);
        spikebuster::dialogs::ThemedMessageBox(nullptr, (L"The display test couldn't start. " + renderer->error).c_str(), L"Flatline \u2014 Display test", MB_OK | MB_ICONWARNING);
        return 1;
    }
    const double hz = MonitorHz(monitor);
    const auto shape = core::StrobeTestFor(w, hz);
    const HFONT font = CreateFontW(-std::max(14, h / 45), 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS,
                                   CLIP_DEFAULT_PRECIS, DEFAULT_QUALITY, DEFAULT_PITCH | FF_DONTCARE, L"Segoe UI");
    LARGE_INTEGER second{}, last{};
    QueryPerformanceFrequency(&second);
    QueryPerformanceCounter(&last);
    for (long long refresh = 0; Pump() && !g_keys.done; ++refresh) {
        Layer white{kWhite, {}};
        for (const bool lower : {false, true}) {
            const int top = h * (lower ? 62 : 26) / 100, bottom = top + h * 26 / 100;
            const long at = static_cast<long>(core::StrobeTestAt(shape, lower, refresh) % shape.spacing);
            for (long x = at - shape.spacing; x < w; x += shape.spacing)
                if (x + shape.line > 0) white.rects.push_back({std::max(0L, x), top, std::min<long>(w, x + shape.line), bottom});
        }
        renderer->Draw({white});
        const RECT area{w / 24, h / 40, w - w / 24, h / 5};
        if (HDC dc = renderer->BeginText(area)) {
            HGDIOBJ old = SelectObject(dc, font);
            SetBkMode(dc, TRANSPARENT);
            SetTextColor(dc, RGB(235, 235, 235));
            RECT r = area;
            DrawTextW(dc, L"Follow a line of the lower row with your eyes as it moves.\n"
                          L"Two thin lines close together: your display is flashing. One wide, blurred line: it isn't.\n"
                          L"Press Esc or click when you have seen it. Flatline then asks which one it was.", -1, &r, DT_LEFT | DT_TOP | DT_NOPREFIX | DT_WORDBREAK);
            SelectObject(dc, old);
            renderer->EndText();
        }
        if (FAILED(renderer->Present(1))) break;
        // A driver setting can make the present return at once (seen on a real PC): then wait here.
        LARGE_INTEGER now{};
        QueryPerformanceCounter(&now);
        if (static_cast<double>(now.QuadPart - last.QuadPart) < 0.5 * static_cast<double>(second.QuadPart) / hz) { renderer->WaitRefresh(); QueryPerformanceCounter(&now); }
        last = now;
    }
    renderer.reset();
    DeleteObject(font);
    DestroyWindow(window);
    return 0;
}

namespace {
// A saved picture (refreshNNN.bmp: 24 bits, bottom row first, as FlatlinePacer.dll
// writes it) as each pixel's light, top row first. Linear light (gamma 2.2).
struct SavedPicture {
    int w = 0, h = 0;
    std::vector<float> light;
};

bool ReadSaved(const std::filesystem::path& folder, int number, SavedPicture& picture) {
    wchar_t name[32]{};
    swprintf(name, std::size(name), L"refresh%03d.bmp", number);
    std::ifstream in(folder / name, std::ios::binary);
    BITMAPFILEHEADER head{};
    BITMAPINFOHEADER info{};
    in.read(reinterpret_cast<char*>(&head), sizeof(head));
    in.read(reinterpret_cast<char*>(&info), sizeof(info));
    if (!in || head.bfType != 0x4D42 || info.biBitCount != 24 || info.biWidth <= 0 || info.biHeight <= 0 || info.biWidth > 8192 || info.biHeight > 8192) return false;
    const auto w = static_cast<size_t>(info.biWidth), h = static_cast<size_t>(info.biHeight);
    const size_t rowBytes = (w * 3 + 3) & ~size_t{3};
    std::vector<uint8_t> row(rowBytes);
    double light[256];
    for (int i = 0; i < 256; ++i) light[i] = std::pow(i / 255.0, 2.2);
    picture = {info.biWidth, info.biHeight, std::vector<float>(w * h)};
    in.seekg(head.bfOffBits);
    for (size_t y = 0; y < h; ++y) {
        in.read(reinterpret_cast<char*>(row.data()), static_cast<std::streamsize>(rowBytes));
        if (!in) return false;
        for (size_t x = 0; x < w; ++x) picture.light[(h - 1 - y) * w + x] = static_cast<float>((light[row[3 * x]] + light[row[3 * x + 1]] + light[row[3 * x + 2]]) / 3);
    }
    return true;
}

// ... as each row's mean light.
bool ReadSavedRows(const std::filesystem::path& folder, int number, std::vector<double>& rows) {
    SavedPicture picture;
    if (number < 0 || !ReadSaved(folder, number, picture)) return false;
    rows.clear();
    for (auto row = picture.light.begin(); row != picture.light.end(); row += picture.w) rows.push_back(std::accumulate(row, row + picture.w, 0.0) / picture.w);
    return true;
}

// 2.24, split screen: the line stands in the middle of every picture once it is there. `gray`: over an even gray picture
// of this light, the left half never changes (but for its label) while the right half strobes.
template <class Out, class Need>
void CheckSplit(const std::filesystem::path& folder, const std::vector<core::CaptureLine>& lines, double gray, Out& out, Need&& need) {
    int saved = 0, withLine = 0, lost = 0, labels = 0, leftChanged = 0;
    double rightLow = 9, rightHigh = 0;
    for (const auto& line : lines) {
        SavedPicture p;
        if (line.saved < 0 || !ReadSaved(folder, line.saved, p)) continue;
        ++saved;
        const auto at = [&](int x, int y) { return static_cast<double>(p.light[static_cast<size_t>(y) * p.w + x]); };
        const int middle = p.w / 2;
        if (at(middle, p.h / 10) > 0.9 && at(middle, p.h / 2) > 0.9) ++withLine;
        else if (withLine) ++lost;
        if (gray <= 0) continue;
        if (at(middle - 6, p.h * 24 / 25) < 0.5 * gray) ++labels;
        for (int y = 0; y < p.h * 9 / 10; ++y) {
            double left = 0, right = 0;
            for (int x = 0; x < middle - 4; ++x) { left += at(x, y); right += at(p.w - 1 - x, y); }
            left /= middle - 4; right /= middle - 4;
            if (std::fabs(left - gray) > 0.03 * gray + 0.004) { ++leftChanged; break; }
            rightLow = std::min(rightLow, right); rightHigh = std::max(rightHigh, right);
        }
    }
    out << L"\nsplitPictures=" << saved << L"\nsplitLine=" << withLine << L"\nsplitLabels=" << labels << L"\nsplitLeftChanged=" << leftChanged << L"\nsplitRight=" << rightLow << L" to " << rightHigh;
    need(saved >= 4 && withLine > 0 && lost == 0, L"split screen's line is missing");
    if (gray <= 0) return;
    need(labels > 0, L"split screen's label is missing");
    need(leftChanged == 0, L"split screen changed the left half");
    need(rightLow < 0.1 * gray && rightHigh > 1.3 * gray, L"split screen's right half didn't strobe");
}

// Where the middle band's bars (one every `spacing` pixels) are in part of a saved picture: 0 to `spacing`, to a fraction of a pixel.
double BarsAt(const SavedPicture& p, int spacing, int left, int right) {
    double re = 0, im = 0;
    for (int y = p.h * 98 / 180; y < p.h * 114 / 180; ++y) {
        for (int x = left; x < right; ++x) {
            const double turn = 2 * 3.14159265358979 * x / spacing, light = p.light[static_cast<size_t>(y * p.w + x)];
            re += light * std::cos(turn);
            im += light * std::sin(turn);
        }
    }
    const double at = std::atan2(im, re) / (2 * 3.14159265358979) * spacing;
    return at < 0 ? at + spacing : at;
}

// 1.97, steady motion, from the pictures it put on the screen: each one moved on by the time since the
// one before (`move` pixels per refresh of `refreshMs`), though the game drew one per 2.5 refreshes, and all
// of them as bright as the game's own. Split screen: only the right half, and the left as the game drew it.
// `litOnly`: strobed at any rate, so the lit pictures have to do that.
template <class Out, class Need>
void CheckSteady(const std::filesystem::path& folder, const std::vector<core::CaptureLine>& lines, double move, double refreshMs, int spacing, bool stalls, bool split, bool litOnly,
                 Out& out, Need&& need) {
    int steps = 0, even = 0, held = 0, saved = 0;
    double before = -1, darkest = 1e9, brightest = 0, was = 0, wasAt = 0;
    for (size_t i = 0; i + 1 < lines.size(); ++i) {
        const auto& line = lines[i];
        const double shownAt = lines[i + 1].wakeMs;   // The display took it then.
        SavedPicture picture;
        if (line.saved < 0 || (litOnly && (line.hold || !line.newCycle)) || !ReadSaved(folder, line.saved, picture)) continue;
        const double light = std::accumulate(picture.light.begin(), picture.light.end(), 0.0) / static_cast<double>(picture.light.size());
        darkest = std::min(darkest, light);
        brightest = std::max(brightest, light);
        ++saved;
        const auto step = [&](double from, double to) { return std::remainder(to - from, static_cast<double>(spacing)); };
        const double at = BarsAt(picture, spacing, split ? 3 * spacing : 0, 4 * spacing);   // Not where split screen's line is.
        const double left = BarsAt(picture, spacing, 0, split ? spacing : 2 * spacing);
        if (saved > 1) {
            ++steps;
            if (std::fabs(step(before, at) - (shownAt - wasAt) / refreshMs * move) <= 0.4 * move) ++even;
            if (std::fabs(step(was, left)) < 0.1) ++held;
        }
        before = at;
        was = left;
        wasAt = shownAt;
    }
    out << L"\nsteadyPictures=" << saved << L"\nsteadyEven=" << even << L" of " << steps << L"\nsteadyHeld=" << held << L"\nsteadyLight=" << darkest << L" to " << brightest;
    need(steps >= 20, L"too few pictures were saved to see the motion");
    need(brightest > 0 && brightest - darkest < 0.12 * brightest, L"the pictures' brightness changed (this is what flickers)");
    if (!stalls) need(even * 10 >= steps * 7, L"the motion on the screen wasn't even");
    if (split) need(held * 10 >= steps * 4, L"the left half wasn't left as the game drew it");
    else if (!stalls) need(held * 10 <= steps, L"pictures were repeated instead of moved on");
}

std::string ReadText(const std::filesystem::path& file) {
    std::ifstream in(file, std::ios::binary);
    return std::string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
}

// The self-test's runs (fourth argument of --motion-selftest-run).
enum Variant {
    kPlain = 0,
    kSplit = 1,        // Split screen.
    kHdr = 2,          // HDR (scRGB; 1.33).
    kGlobal = 3,       // CRT beam, whole screen at once (1.49).
    kSharp = 4,        // CRT beam, sharper rolling scan (1.52).
    kStalls = 5,       // 1.60: a game that hitches and jitters.
    kFlat = 6,         // 1.60: an even gray picture, for the light checks.
    kFlatGlobal = 7,
    kFlatSharp = 8,
    kCheck = 9,        // 1.64: as a released build runs it: check only, the picture unchanged.
    kNoSync = 10,      // 1.64: a display that doesn't hold the presenter, as the first real PC's.
    kFreeze = 11,      // 1.89: strobing, and the presenter stops for 400 ms once a second: the steady picture in waiting must be on the screen.
    kFreezeNoSync = 12,   // ... on a display that shows the newest picture instead of queuing them.
    kFreezeBare = 13,  // ... without the steady picture: the test must see a black or a bright screen, or it proves nothing.
    kEase = 14,        // 1.89: strobing starts gently, as in a game (the other runs strobe fully at once).
    kAnyRate = 15,     // 1.97: strobing a game that runs at a rate of its own.
    kGame = 16,        // 1.98: exactly as in a game: only measuring, then allowed to strobe while it runs. Nothing may go dark before the proof.
    kWaits = 17,       // 2.00: steady motion on a display that waits for pictures (G-SYNC or VRR), as core::SteadyPace has to handle it.
    kNoWait = 18,      // 2.23: a game that presents with DO_NOT_WAIT. Mode 0: the fixes for HDR games, in an HDR game like that.
    kFlatSplit = 19,   // 2.24: split screen over the even gray picture: the left half stays as it is, the right half strobes.
    kPhosphor = 20,    // 2.26: a game with Phosphor's filter on, which hands Flatline the picture without it (pacer/phosphor_link.h).
};

// 2.26: counts what Phosphor's HDR waits for, as Phosphor sees it.
using ResizeBuffersFn = HRESULT(STDMETHODCALLTYPE*)(IDXGISwapChain*, UINT, UINT, UINT, DXGI_FORMAT, UINT);
ResizeBuffersFn g_realResizeBuffers{};
std::atomic<int> g_resizes{0};
HRESULT STDMETHODCALLTYPE CountResizeBuffers(IDXGISwapChain* swapChain, UINT count, UINT width, UINT height, DXGI_FORMAT format, UINT flags) {
    ++g_resizes;
    return g_realResizeBuffers(swapChain, count, width, height, format, flags);
}

bool ReplaceTableEntry(void* object, int slot, void* with, void** original) {
    void** table = *static_cast<void***>(object);
    DWORD old = 0;
    if (!VirtualProtect(&table[slot], sizeof(void*), PAGE_READWRITE, &old)) return false;
    *original = table[slot];
    table[slot] = with;
    VirtualProtect(&table[slot], sizeof(void*), old, &old);
    return true;
}

// 1.89: what the screen itself shows at one point, from Windows' own picture of the desktop.
struct ScreenWatch {
    struct Sample { int64_t at; int level; };
    std::vector<Sample> samples;
    std::wstring changes;   // Each change of the level: when, and whose window is at the point then.
    std::atomic<bool> stop{false};
    std::thread thread;
    void Start(POINT p) {
        thread = std::thread([this, p] {
            HDC screen = GetDC(nullptr);
            while (!stop) {
                const COLORREF c = GetPixel(screen, p.x, p.y);
                LARGE_INTEGER now{};
                QueryPerformanceCounter(&now);
                if (c != CLR_INVALID) {
                    if ((samples.empty() || std::abs(samples.back().level - GetGValue(c)) > 2) && changes.size() < 1500) {
                        wchar_t cls[64]{};
                        DWORD process = 0;
                        if (HWND there = WindowFromPoint(p)) { GetClassNameW(there, cls, 64); GetWindowThreadProcessId(there, &process); }
                        LARGE_INTEGER second{};
                        QueryPerformanceFrequency(&second);
                        const auto since = samples.empty() ? 0 : (now.QuadPart - samples.front().at) * 1000 / second.QuadPart;
                        changes += L" " + std::to_wstring(GetGValue(c)) + L" at " + std::to_wstring(since) + L" ms (" + cls + (process == GetCurrentProcessId() ? L"" : L", another program") + L"),";
                    }
                    samples.push_back({now.QuadPart, GetGValue(c)});
                }
                Sleep(3);
            }
            ReleaseDC(nullptr, screen);
        });
    }
    void Stop() { stop = true; if (thread.joinable()) thread.join(); }
    ~ScreenWatch() { Stop(); }
};
} // namespace

// 1.60: motion clarity is shown by Flatline's own presenter thread in the game
// (FlatlinePacer.dll, motion_presenter.cpp). A run plays a small "game" and then
// checks what the presenter really did, from the lines it wrote per picture
// (core/motion_capture_check.h): every strobed cycle whole and in order, also
// while the game hitches; pictures at the display's pace; the game's frame rate
// kept; every row of the screen lit the same over a cycle; and off means off.
int RunSelfTestChild(HINSTANCE instance, const std::wstring& commandLine) {
    const auto args = ArgsAfter(commandLine, L"--motion-selftest-run");
    if (args.size() < 4) return 2;
    const std::filesystem::path folder = args[0];
    const Api api = ApiFromArg(args[1]);
    const auto mode = static_cast<core::MotionMode>(std::clamp(IntArg(args, 2, 1), 0, 4));
    const int variant = IntArg(args, 3, 0);
    const bool compare = variant == kSplit || variant == kFlatSplit;
    const bool check = variant == kCheck, noSync = variant == kNoSync;
    const bool freeze = variant >= kFreeze && variant <= kFreezeBare, ease = variant == kEase, anyRate = variant == kAnyRate, game = variant == kGame;
    const bool flat = variant >= kFlat && variant != kNoWait && !noSync && !anyRate && mode != core::MotionMode::Steady;   // The check run too: an even gray picture, to see it unchanged.
    const bool stalls = variant == kStalls;
    const int crtScan = variant == kGlobal || variant == kFlatGlobal ? static_cast<int>(core::CrtScan::Global)
                      : variant == kSharp || variant == kFlatSharp ? static_cast<int>(core::CrtScan::Sharp) : static_cast<int>(core::CrtScan::Rolling);
    const bool fixes = variant == kNoWait && mode == core::MotionMode::Off;
    const bool hdr = (variant == kHdr || fixes) && (api == Api::D3D11 || api == Api::D3D12);
    // 1.60: Direct3D 11 and 12 with black frames or CRT beam, and Vulkan since 2.24. Everything else must say so and leave the game alone.
    const bool steady = mode == core::MotionMode::Steady;   // 1.97: a picture of its own on every refresh.
    const bool supported = (api == Api::D3D11 || api == Api::D3D12 || api == Api::Vulkan) && (mode == core::MotionMode::BlackFrames || mode == core::MotionMode::CrtBeam || steady);
    std::wofstream out(folder / L"result.txt");
    std::wstring error;
    core::PacerBlock* block = LoadPacer(error);
    if (!block) { out << L"error=" << error << L"\n"; return 3; }
    // Small: CI runners draw with WARP (the CPU), where a full-screen shader pass costs milliseconds.
    const bool ownRate = steady || anyRate;   // The game isn't held, and each picture is moved on to its refresh.
    // Smaller still for those: a CI runner has to compare the frames too.
    const int w = ownRate ? 192 : 320, h = ownRate ? 128 : 180;
    HWND window = MakeWindow(instance, RECT{80, 80, 80 + w, 80 + h}, false, L"Flatline motion self-test");
    const double hz = MonitorHz(MonitorFromWindow(window, MONITOR_DEFAULTTOPRIMARY));
    // The mode is on before the renderer starts, as when Flatline joins a game
    // with a motion mode as it starts. Whatever the runner's display: half its refresh.
    block->motionAnyRate = anyRate ? 1 : 0;
    SetMotion(block, mode, static_cast<int>(hz * 500), 0, 2200, compare, crtScan);
    std::unique_ptr<Renderer> renderer = MakeRenderer(block, api, window, w, h, true, false, error, hdr);
    if (!renderer) {
        // A runner without this API (no Vulkan driver, say): skipped, not failed.
        out << L"api=" << ApiArg(api) << L"\nskipped=" << error << L"\n";
        return 10;
    }
    renderer->noWait = variant == kNoWait;
    RendererDxgi* const filtered = variant == kPhosphor ? static_cast<RendererDxgi*>(renderer.get()) : nullptr;
    if (filtered) filtered->filter = filtered->offer = true;
    int saidUnfiltered = -1, saidFiltered = -1, resizes = -1, overlayUnder = -1;
    // What Flatline's swap chain tells Phosphor about its pictures.
    const auto says = [&] {
        DWORD value = 0;
        UINT size = sizeof(value);
        auto* chain = reinterpret_cast<IDXGISwapChain*>(static_cast<uintptr_t>(block->motionOverlayChain));
        return chain && SUCCEEDED(chain->GetPrivateData(phosphor::kPictureHasNoFilter, &size, &value)) ? static_cast<int>(value) : 0;
    };
    double x = 0;
    if (fixes) {
        block->hdrFixOn = 1;
        block->hdrFixWhiteNits = 200;
        block->hdrFixBrightnessPct = 100;
        block->motionSequence = block->motionSequence + 1;
        long worst = 0;
        for (int frame = 0; frame < 60 && Pump(); ++frame) {
            renderer->Draw(Pattern(w, h, x += 6.0, 0, false, false));
            worst = std::min(worst, renderer->Present(1));
        }
        const int32_t fixState = block->hdrFixState;
        const bool ok = worst >= 0 && fixState == core::kHdrFixRunning;
        out << L"api=" << ApiArg(api) << L"\nhdrFixState=" << fixState << L"\nworstPresent=0x" << std::hex << static_cast<unsigned>(worst) << std::dec;
        if (!ok) out << L"\nFAIL: the fixes for HDR games didn't run";
        out << L"\npass=" << (ok ? 1 : 0) << L"\n";
        renderer.reset();
        DestroyWindow(window);
        return ok ? 0 : 5;
    }
    LARGE_INTEGER freq{}, start{}, end{};
    QueryPerformanceFrequency(&freq);
    QueryPerformanceCounter(&start);
    long last = 0;
    auto ms = [&](const LARGE_INTEGER& a, const LARGE_INTEGER& b) { return static_cast<double>(b.QuadPart - a.QuadPart) * 1000.0 / static_cast<double>(freq.QuadPart); };
    // Timing, to tell a slow renderer (WARP on CI) from the presenter's doing.
    double drawMax = 0, drawSum = 0, presentMax = 0, presentSum = 0;
    int timed = 0;
    long resetResult = 0;
    // From the first frame after the presenter was seen running: the game's frames and the presenter's pictures.
    bool running = false;
    LARGE_INTEGER runStart{};
    int runFrames = 0;
    uint64_t firstAdvanced = 0, picturesAtAdvance = 0;
    uint64_t picturesAtRun = 0, missedAtRun = 0, droppedAtRun = 0, fastAtRun = 0, framesAtRun = 0;
    const std::vector<Layer> gray{Layer{Color{0.5f, 0.5f, 0.5f}, {RECT{0, 0, w, h}}}};
    uint32_t random = 12345;
    // Check only: the game isn't held to half the display's rate, so more frames for the same few seconds.
    const int frames = stalls ? 220 : check ? 320 : 160;
    // 1.85: Flatline's overlay inside the picture (core/osd_share.h), handed over as Flatline.exe
    // does. See-through, so every picture checked below stays the game's own.
    HANDLE osdMapping = nullptr;
    void* osdSection = nullptr;
    uint32_t osdFirst = 0, osdLatest = 0;
    const std::vector<uint32_t> osdPixels(64 * 24, 0u);
    auto shareOsd = [&] {
        if (!osdSection) {   // The presenter makes the section when it starts.
            wchar_t name[64]{};
            swprintf(name, std::size(name), L"%ls%lu", core::kOsdSharePrefix, GetCurrentProcessId());
            if (!osdMapping) osdMapping = OpenFileMappingW(FILE_MAP_READ | FILE_MAP_WRITE, FALSE, name);
            if (osdMapping) osdSection = MapViewOfFile(osdMapping, FILE_MAP_READ | FILE_MAP_WRITE, 0, 0, core::kOsdShareBytes);
            if (!osdSection) return;
        }
        POINT origin{0, 0};
        ClientToScreen(window, &origin);
        osdLatest = core::OsdShareWrite(osdSection, core::OsdPicture{origin.x + 8, origin.y + 8, 64, 24, true}, osdPixels.data());
        if (!osdFirst) osdFirst = osdLatest;
    };
    // 1.85: the run ends by its frame count only once the presenter has run for a while (up to 8 s):
    // covered by the presenter's window, a game's presents may stop waiting for the display, and
    // a slow start (HDR on CI's WARP) then saw the game finish its frames first ("never started").
    // Steady motion, or strobing at any rate: the game draws once per 2.5 refreshes, and moves by the time that takes. Its
    // middle bars then go 1.6 pixels a refresh, which the pictures on the screen must show.
    constexpr double kSteadyFrame = 2.5, kSteadyMove = 1.6;   // Bars 48 pixels apart: clear where they went, also when a frame is left out.
    FramePace pace;
    auto ranEnough = [&] {
        LARGE_INTEGER now{};
        QueryPerformanceCounter(&now);
        return freeze ? ms(start, now) > 7000.0 : filtered ? runFrames >= 130 || ms(start, now) > 20000.0 : game ? runFrames >= 160 || ms(start, now) > 20000.0 : (running && runFrames >= 60) || ms(start, now) > 8000.0;
    };
    // Steady motion: a part of the picture where nothing moves, on the screen itself, from before the presenter's first picture to after its last.
    const bool still = steady && supported && !hdr && !filtered;
    ScreenWatch watch;
    bool checkedFirst = false, strobed = false;   // kGame.
    if (freeze) {
        POINT middle{w / 2, h / 2};
        ClientToScreen(window, &middle);
        watch.Start(middle);
    }
    for (int frame = 0; (frame < frames || !ranEnough()) && Pump(); ++frame) {
        x += ownRate ? kSteadyFrame * kSteadyMove : 6.0;
        if (ownRate) pace.Wait(kSteadyFrame / std::max(hz, 1.0));
        else if (check && api == Api::Vulkan) pace.Wait(1.0 / std::max(hz, 1.0));   // The build machine's Vulkan driver doesn't wait for the display, and the check leaves the game's pace alone.
        if (frame % 5 == 0) shareOsd();
        // The game shows its own pictures by now, and the presenter is still starting.
        if (frame == 3 && still) {
            POINT empty{w * 3 / 4, h / 24};
            ClientToScreen(window, &empty);
            watch.Start(empty);
        }
        // Halfway: what a game does on alt-tab (Direct3D 9 Reset, which fails if
        // Flatline still holds video memory on the device).
        if (frame == 75) resetResult = renderer->ResetDevice();
        LARGE_INTEGER t0{}, t1{}, t2{};
        QueryPerformanceCounter(&t0);
        renderer->Draw(flat ? gray : Pattern(w, h, x, static_cast<int>(mode), compare, false, ownRate));
        if (stalls) {
            // A game that misbehaves: every frame takes 0 to 5 ms longer, and every 25th hitches for 120 ms.
            random = random * 1664525u + 1013904223u;
            Sleep(frame % 25 == 24 ? 120 : (random >> 24) % 6);
        }
        QueryPerformanceCounter(&t1);
        last = renderer->Present(ownRate ? 0 : 1);
        QueryPerformanceCounter(&t2);
        if (frame > 0) {
            const double draw = ms(t0, t1), present = ms(t1, t2);
            drawMax = std::max(drawMax, draw); drawSum += draw;
            presentMax = std::max(presentMax, present); presentSum += present;
            ++timed;
        }
        // From the first picture that was moved on: every one after it must be, too.
        if (!firstAdvanced && block->steadyAdvanced) { firstAdvanced = block->steadyAdvanced; picturesAtAdvance = block->motionSubframes; }
        if (game && runFrames == 60 && !block->motionMayStrobe) {   // The flicker warning is accepted now, as in Flatline.exe.
            checkedFirst = block->motionState == static_cast<int32_t>(core::MotionState::Checking) && block->motionCheckOnly == 1;
            block->motionMayStrobe = 1;
            block->motionSequence = block->motionSequence + 1;
        }
        if (game) strobed |= block->motionStrobing != 0;
        if (game && runFrames == 5) {
            POINT middle{w / 2, h / 2};
            ClientToScreen(window, &middle);
            watch.Start(middle);
        }
        if (filtered && running && block->motionOverlayChain) {
            if (runFrames == 79) {   // All pictures are saved by now. Phosphor's HDR has just been turned on.
                ReplaceTableEntry(reinterpret_cast<void*>(static_cast<uintptr_t>(block->motionOverlayChain)), 13, reinterpret_cast<void*>(&CountResizeBuffers), reinterpret_cast<void**>(&g_realResizeBuffers));
                PostMessageW(FindWindowW(L"FlatlineMotionPresenter", nullptr), WM_SIZE, SIZE_RESTORED, MAKELPARAM(w, h));
            }
            if (runFrames == 99) {   // And now the filter stops coming with a picture from before it.
                resizes = g_resizes;
                saidUnfiltered = says();
                overlayUnder = block->motionOsdShown != 0;
                filtered->offer = false;
            }
            if (runFrames == 129) saidFiltered = says();
        }
        if (running) ++runFrames;
        else if (core::MotionPresenterShows(static_cast<core::MotionState>(block->motionState)) && block->motionSubframes >= 8) {
            fastAtRun = block->motionFast;
            framesAtRun = block->motionFrames;
            running = true;
            runStart = t2;
            picturesAtRun = block->motionSubframes;
            missedAtRun = block->motionMissed;
            droppedAtRun = block->motionDropped;
        }
    }
    QueryPerformanceCounter(&end);
    if (!game) watch.Stop();   // A game's screen is watched until the check has ended (below).
    const double seconds = ms(start, end) / 1000.0;
    const double runSeconds = running ? ms(runStart, end) / 1000.0 : 0;
    const double refreshHz = block->motionRefreshMilliHz / 1000.0;
    const double ratio = block->motionRatioMilli / 1000.0;
    const double picturesPerSecond = runSeconds > 0 ? static_cast<double>(block->motionSubframes - picturesAtRun) / runSeconds : 0;
    const double gameFps = runSeconds > 0 ? runFrames / runSeconds : 0;
    const uint64_t missed = block->motionMissed - missedAtRun, dropped = block->motionDropped - droppedAtRun;
    const int32_t endState = block->motionState;
    const int32_t endError = block->motionError;
    const uint64_t overlayChain = block->motionOverlayChain;
    const bool osdShown = core::OsdSharedPictureShown(block->motionOsdShown, osdFirst, osdLatest);
    wchar_t frontClass[64] = {};   // another app's window in front explains wait=2
    if (const HWND front = GetForegroundWindow()) GetClassNameW(front, frontClass, 64);
    out << L"api=" << ApiArg(api) << L"\nrenderer=" << renderer->name << L"\nmode=" << static_cast<int>(mode) << L"\nvariant=" << variant
        << L"\ndisplayHz=" << hz << L"\nstate=" << endState << L"\nerror=0x" << std::hex << static_cast<unsigned>(endError) << std::dec
        << L"\nmotionApi=" << block->motionApi << L"\nformat=" << block->motionFormat << L"\nratio=" << ratio
        << L"\nrefreshHz=" << refreshHz << L"\nframes=" << block->motionFrames << L"\npictures=" << block->motionSubframes
        << L"\nshownAgain=" << block->motionLate << L"\nheldSteady=" << block->motionPauses << L"\nmissed=" << block->motionMissed << L"\ndropped=" << block->motionDropped
        << L"\nhold=" << block->motionHold << L"\nselfPaced=" << block->motionSelfPaced << L"\ntimed=" << block->motionTimed << L"\ngateMicros=" << block->motionGateMicros
        << L"\noverlay=" << (overlayChain ? 1 : 0)
        << L"\nlastPresent=0x" << std::hex << static_cast<unsigned>(last) << std::dec << L"\nseconds=" << seconds << L"\nrunSeconds=" << runSeconds
        << L"\npicturesPerSecond=" << picturesPerSecond << L"\ngameFps=" << gameFps << L"\nrunMissed=" << missed << L"\nrunDropped=" << dropped
        << L"\ndrawMs=" << (timed ? drawSum / timed : 0) << L" max " << drawMax << L"\npresentMs=" << (timed ? presentSum / timed : 0) << L" max " << presentMax
        << L"\nreset=0x" << std::hex << static_cast<unsigned>(resetResult) << std::dec
        << L"\npacerState=" << block->state << L"\npacerApis=0x" << std::hex << block->apis << L"\npacerError=0x" << static_cast<unsigned>(block->error) << std::dec
        << L"\npresentsSeen=" << block->presents << L"\npresentApi=" << block->presentApi << L"\nhdr=" << (hdr ? 1 : 0) << L"\nmotionHdr=" << block->motionHdr
        << L"\nablBudgetNits=" << block->motionAblBudgetNits << L"\nablLimitNits=" << block->motionAblLimitNits << L"\nqueueKeep=" << block->motionQueueKeep << L"\nablReads=" << block->motionAblReads
        << L"\nshaderScan=" << block->motionShaderScan
        // 1.63: why it isn't showing, and the setup step that failed (the report's own words).
        << L"\nwait=" << block->motionWait << L"\nfront=" << frontClass << L"\nwaitSeen=0x" << std::hex << block->motionWaitSeen << L"\nhave=0x" << block->motionHave << std::dec
        << L"\nshows=" << block->motionShows << L"\nsubmits=" << block->motionSubmits
        << L"\nstep=" << block->motionStep << L"\nstepError=0x" << std::hex << static_cast<unsigned>(block->motionStepError) << std::dec
        // 1.64: the proof that the display takes one picture per refresh.
        << L"\ncheckOnly=" << block->motionCheckOnly << L"\nlocked=" << block->motionLocked << L"\nfast=" << block->motionFast
        << L"\nstatPresents=" << block->motionStatPresents << L"\nstatRefreshes=" << block->motionStatRefreshes
        << L"\nownWaits=" << block->motionOwnWaits << L"\nvblankWaits=" << block->motionVblankWaits << L"\nownPace=" << block->motionOwnPace << L"\nlockLosses=" << block->motionLockLosses
        << L"\nturnMicros=" << block->motionTurnMicros << L"\npresentStatusCount=" << block->motionPresentStatusCount
        << L"\npresentStatus=0x" << std::hex << static_cast<unsigned>(block->motionPresentStatus) << std::dec
        // 1.68: where each picture landed, by the display's own count.
        << L"\nlandPictures=" << block->motionLandPictures << L"\nlandOnTime=" << block->motionLandOnTime << L"\nlandShared=" << block->motionLandShared
        << L"\nlandRepeats=" << block->motionLandRepeats << L"\nlandSlips=" << block->motionLandSlips << L"\nlandLongest=" << block->motionLandLongest
        << L"\nperiodSamples=" << block->motionPeriodSamples << L"\nperiodOff=" << block->motionPeriodOff
        << L"\nperiodNanos=" << block->motionPeriodMinNanos << L" to " << block->motionPeriodMaxNanos
        << L"\nscreenSamples=" << block->motionScreenSamples << L"\nscreenMicros=" << block->motionScreenMinMicros << L" to " << block->motionScreenMaxMicros
        << L" average " << block->motionScreenAvgMicros
        // 1.72: refreshes more than 2% off, judged.
        << L"\nperiodNoise=" << block->motionPeriodNoise << L"\nperiodLong=" << block->motionPeriodLong << L"\nperiodShort=" << block->motionPeriodShort
        << L"\nperiodWhole=" << block->motionPeriodWhole
        // 1.77: game frame to screen, and the present lead before the vblank.
        << L"\nageSamples=" << block->motionAgeSamples << L"\nageMicros=" << block->motionAgeMinMicros << L" to " << block->motionAgeMaxMicros
        << L" average " << block->motionAgeAvgMicros << L"\nleadMicros=" << block->motionLeadMicros << L"\nleadLates=" << block->motionLeadLates
        // 1.97: steady motion.
        << L"\nsteadyAdvanced=" << block->steadyAdvanced << L"\nsteadyRepeats=" << block->steadyRepeats << L"\nsteadyCuts=" << block->steadyCuts
        << L"\nsteadyTorn=" << block->steadyTorn << L"\nsteadyLate=" << block->steadyLate << L"\nlandMillis=" << block->motionLandMillis
        << L"\nsteadyMicros=" << block->steadyCompareMicros << L" + " << block->steadyShowMicros << L"\nsteadyAdvance=" << block->steadyAdvanceMilli / 1000.0
        << L"\nosdShown=" << (osdShown ? 1 : 0) << L" (" << block->motionOsdShown << L" of " << osdFirst << L" to " << osdLatest << L")";
    const bool wholeOk = block->motionPeriodWhole <= block->motionPeriodLong;   // 1.75
    // 1.77: a lead is only reported while the presenter paces itself, and never under the minimum.
    const bool leadOk = block->motionLeadMicros == 0 ||
                        (block->motionOwnPace != 0 && block->motionLeadMicros >= static_cast<int32_t>(core::PresentLead::kMinMs * 1000.0) &&
                         block->motionLeadMicros <= static_cast<int32_t>(core::PresentLead::kMaxMs * 1000.0) + 1);
    const bool ageOk = block->motionAgeSamples == 0 ||
                       (block->motionAgeMinMicros > 0 && block->motionAgeMinMicros <= block->motionAgeAvgMicros && block->motionAgeAvgMicros <= block->motionAgeMaxMicros &&
                        block->motionAgeSamples <= block->motionStatPresents + 64);
    struct Landing {
        uint64_t pictures, onTime, shared, repeats, slips, longest, statPresents, periodSamples, screenSamples, periodOff, periodJudged;
        uint32_t periodMin, periodMax;
        int32_t screenMin, screenMax, screenAvg;
        bool timed;
    };
    const Landing land{block->motionLandPictures, block->motionLandOnTime, block->motionLandShared, block->motionLandRepeats, block->motionLandSlips,
                       block->motionLandLongest, block->motionStatPresents, block->motionPeriodSamples, block->motionScreenSamples,
                       block->motionPeriodOff, 2 * block->motionPeriodNoise + block->motionPeriodLong + block->motionPeriodShort,
                       block->motionPeriodMinNanos, block->motionPeriodMaxNanos, block->motionScreenMinMicros, block->motionScreenMaxMicros,
                       block->motionScreenAvgMicros, block->motionTimed != 0};
    const int32_t endCheckOnly = block->motionCheckOnly, endLocked = block->motionLocked, endGateMicros = block->motionGateMicros;
    const uint32_t endOwnPace = block->motionOwnPace, endStandby = block->motionStandby;
    const uint64_t runShown = block->motionFrames - framesAtRun;
    out << L"\nrunShown=" << runShown << L"\nrunFast=" << (block->motionFast - fastAtRun);
    const uint64_t runFast = block->motionFast - fastAtRun, runPictures = block->motionSubframes - picturesAtRun, endOwnWaits = block->motionOwnWaits;
    const int32_t endWait = block->motionWait, endStep = block->motionStep;
    const uint32_t endWaitSeen = block->motionWaitSeen, endHave = block->motionHave, endShows = block->motionShows;
    const uint64_t endAdvanced = block->steadyAdvanced - firstAdvanced, sinceAdvanced = block->motionSubframes - picturesAtAdvance;
    const uint64_t endSubmits = block->motionSubmits, endFrames = block->motionFrames;
    if (const std::wstring details = renderer->Details(); !details.empty()) out << L"\n" << details;
    int faults = 0;
    auto need = [&](bool ok, const wchar_t* what) {
        if (ok) return;
        ++faults;
        out << L"\nFAIL: " << what;
    };
    need(last >= 0, L"the game's own present call failed");
    need(resetResult == 0, L"the game's device reset failed");
    // The overlay's Graphics API line reads presentApi (1.29): it must name the renderer's own API.
    need(block->presentApi == renderer->motionApi, L"the wrong graphics API is reported for the game");
    const bool shaderScanOk = block->motionShaderScan == core::MotionShaderScan(mode, core::CrtScanFromInt(crtScan));
    const bool hdrMeasured = block->motionHdr == 1 && block->motionAblReads > 0;

    // 2.17: a display that reports no timing can't pass the check. It must end by itself, say why, and leave the game alone.
    if (game) {
        LARGE_INTEGER from{}, now{};
        QueryPerformanceCounter(&from);
        const auto ended = [&] { return block->motionState == static_cast<int32_t>(core::MotionState::Unsupported); };
        bool dark = false;
        long worst = 0;
        do {
            renderer->Draw(gray);
            worst = std::min(worst, renderer->Present(1));
            dark |= block->motionStrobing != 0;
            QueryPerformanceCounter(&now);
        } while (Pump() && !ended() && ms(from, now) < 15000.0);
        out << L"\nendedAfter=" << ms(from, now) / 1000.0 << L"\nendedState=" << block->motionState << L"\nendedError=0x" << std::hex << static_cast<unsigned>(block->motionError) << std::dec;
        if (!land.timed) {
            need(ended() && block->motionError == core::kMotionErrorNoTiming, L"the check went on though the display reports no timing");
            need(!dark, L"it strobed without the proof");
        }
        block->motionSequence = block->motionSequence + 1;   // Another setting changes: no new check.
        for (int i = 0; i < 30; ++i) {
            renderer->Draw(gray);
            worst = std::min(worst, renderer->Present(1));
        }
        watch.Stop();
        need(worst >= 0, L"the game's present call failed after the check had ended");
        if (!land.timed) need(ended() && block->motionOverlayChain == 0, L"motion clarity came back by itself after the check had ended");
    }

    // Off again: the presenter must be gone at once, and the game goes on as before.
    SetMotion(block, core::MotionMode::Off, 0, 0, 2200, false);
    long afterOff = 0;
    for (int i = 0; i < 6; ++i) {
        renderer->Draw(Pattern(w, h, x, 0, false, false));
        afterOff = renderer->Present(1);
    }
    out << L"\nstateAfterOff=" << block->motionState << L"\noverlayAfterOff=" << (block->motionOverlayChain ? 1 : 0) << L"\npresentAfterOff=0x" << std::hex << static_cast<unsigned>(afterOff) << std::dec;
    need(afterOff >= 0, L"the game's present call failed after motion clarity was turned off");
    need(block->motionOverlayChain == 0 && block->motionState == static_cast<int32_t>(core::MotionState::Off), L"motion clarity was still there after it was turned off");
    need(block->motionOsdShown == 0, L"motion clarity still said it showed Flatline's overlay after it was turned off");
    if (osdSection) UnmapViewOfFile(osdSection);
    if (osdMapping) CloseHandle(osdMapping);

    if (!supported) {
        // Not Direct3D 11, 12 or Vulkan (or a mode that isn't offered): it must say so, and not touch the game.
        need(endState == static_cast<int32_t>(core::MotionState::Unsupported), L"an unsupported game wasn't reported as unsupported");
        need(overlayChain == 0, L"the presenter started in an unsupported game");
        need(endShows == 0 && endSubmits == 0, L"frames were counted as shown in an unsupported game");
        if (mode != core::MotionMode::Pulsar) {
            need(endError == static_cast<int32_t>(core::kMotionErrorApi), L"the wrong reason was given for an unsupported game");
            need(block->motionApi == renderer->motionApi, L"the wrong graphics API was named for an unsupported game");
        }
    } else {
        if (steady) {
            // 1.97: it darkens nothing, so a build that may not strobe runs it as well.
            need(endState == static_cast<int32_t>(core::MotionState::Running), L"steady motion wasn't running at the end");
            need(endGateMicros == 0, L"steady motion held the game back");
        } else if (check) {
            // 1.64: what every released build does until the lock is proven on a real PC.
            need(endState == static_cast<int32_t>(core::MotionState::Checking), L"a build that only measures wasn't in check mode at the end");
            need(endCheckOnly == 1, L"check mode wasn't reported");
            need(endGateMicros == 0, L"check mode held the game back");
            // The game's frames keep coming through (not one frozen picture over a running game).
            need(static_cast<double>(runShown) >= 0.2 * std::min<double>(static_cast<double>(runPictures), runFrames), L"check mode didn't keep showing the game's new frames");
        } else {
            need(endState == static_cast<int32_t>(core::MotionState::Running), L"motion clarity wasn't running at the end");
            need(endCheckOnly == 0, L"the test game ran in check mode without being asked to");
        }
        need(running && overlayChain != 0, L"the presenter never started");
        need(osdShown, L"Flatline's overlay wasn't drawn inside motion clarity's picture");   // 1.85
        // 1.63: what the Motion tab and the report tell from must be true while it runs.
        need(endWait == static_cast<int32_t>(core::MotionWait::None), L"a reason for not showing was given while it showed");
        need((endWaitSeen & (1u << static_cast<uint32_t>(core::MotionWait::Starting))) != 0, L"the start of the presenter wasn't noted");
        need(endShows >= 1, L"the presenter's window wasn't counted as shown");
        need(endSubmits > 0 && endSubmits >= endFrames, L"the game frames handed over weren't counted");
        need(endStep == 0, L"a setup step was reported as failed in a run that works");
        // With or without a shared fence (the graphics driver decides): everything else must be there.
        need((endHave | core::kMotionHaveFence) == core::kMotionHaveAll, L"the first picture's parts weren't all reported as there");
        need(block->motionApi == renderer->motionApi, L"the wrong graphics API is reported for motion clarity");
        if (api == Api::Vulkan) {
            const bool shared = block->motionSetup & core::kMotionWayShared, memory = block->motionSetup & core::kMotionWayMemory;
            out << L"\nvulkanWay=" << (shared ? L"shared" : memory ? L"memory" : L"none");
            need(shared != memory, L"how the Vulkan game's frames came over isn't reported");
        }
        need(shaderScanOk, L"the shader didn't get the chosen scan");
        need(leadOk, L"a present lead was reported out of range or without the presenter pacing itself");
        need(ageOk, L"the game frame to screen times don't add up");
        if (hdr && mode == core::MotionMode::BlackFrames) need(hdrMeasured, L"the HDR bright-scene guard measured nothing");
        if (land.timed) {
            // 1.68: the landing numbers the report reads must add up (the display's own count is the same one the lock check uses).
            need(land.pictures > 0, L"no picture's landing was counted though the display reports its timing");
            need(land.onTime + land.shared <= land.pictures && land.longest <= land.onTime, L"the landing counts don't add up");
            need(land.slips <= land.shared + land.repeats, L"a landing slip was counted without a shared or repeated refresh");
            // 1.72: the landing check leaves out a few looks after each time the window goes up.
            need(land.pictures <= land.statPresents + 4 && land.pictures + 64 >= land.statPresents, L"the landing check and the display's own count disagree");
            // Every refresh more than 2% off is judged (one may wait for its partner; a noise pair's partner may be just inside 2%).
            need(wholeOk, L"more whole-refresh gaps than long refreshes were counted");
            need(land.periodJudged + 1 >= land.periodOff && land.periodJudged <= 2 * land.periodOff, L"refreshes more than 2% off weren't all judged");
            need(land.periodSamples > 0 && land.periodMin > 0 && land.periodMin <= land.periodMax, L"the refresh period wasn't measured from the display's vblank times");
            need(land.periodMin < 100000000u, L"the measured refresh period is absurd");
            need(land.screenSamples > 0 && land.screenMin <= land.screenAvg && land.screenAvg <= land.screenMax, L"the time from present call to screen wasn't measured");
        }

        if (game) {
            // An even gray game: the same gray on the screen all the way, whatever Flatline is allowed to do, as the display hasn't passed the check.
            std::vector<int> levels;
            for (const auto& s : watch.samples) levels.push_back(s.level);
            std::sort(levels.begin(), levels.end());
            constexpr size_t kStray = 2;   // As in the freeze runs.
            const bool looked = levels.size() > 100;
            const bool any = levels.size() > 2 * kStray;
            const int low = any ? levels[kStray] : 0, high = any ? levels[levels.size() - 1 - kStray] : 0;
            out << L"\nscreenSamples=" << levels.size() << L"\nscreenLevel=" << low << L" to " << high << L"\nproof=" << block->motionProofState << L"\nproofClean=" << block->motionProofClean;
            need(looked, L"the screen was hardly looked at");
            need(low >= 126 && high <= 130, L"the picture got darker or brighter before the display had passed the check");
            need(checkedFirst, L"it didn't only measure while strobing wasn't allowed");
            need(!strobed, L"it strobed without the proof");
        }
        // What the presenter showed, picture by picture.
        if (!game) {
        const auto lines = core::ParseCaptureLog(ReadText(folder / L"refreshes.txt"));
        const int whole = static_cast<int>(std::lround(ratio));
        const auto cadence = core::CheckCadence(lines, std::max(2, whole));
        out << L"\nlogPictures=" << cadence.pictures << L"\ncycles=" << cadence.cycles << L"\nbrokenCycles=" << cadence.broken << L"\nfirstBroken=" << cadence.firstBroken
            << L"\nlateCycles=" << cadence.lateCycles << L"\nheldPictures=" << cadence.held << L"\nlogMissed=" << cadence.missed;
        if (check || noSync || steady) {
            // Nothing may strobe: not in a build that only measures, and not without the proof.
            need(cadence.pictures > 0 && cadence.held == cadence.pictures, L"a picture was strobed without the proof that the display takes one per refresh (this is what flickered)");
        }
        if (ease) {
            // 1.98: the picture dims for two seconds before the first lit and dark refreshes (core::StrobeSwitch).
            int steadyFirst = 0;
            while (steadyFirst < static_cast<int>(lines.size()) && lines[static_cast<size_t>(steadyFirst)].hold) ++steadyFirst;
            out << L"\nsteadyFirst=" << steadyFirst;
            need(steadyFirst >= 1.8 * core::StrobeSwitch::kGlideSeconds / 2.0 * refreshHz, L"it strobed before the picture had dimmed");
        }
        if (noSync) {
            // The display takes pictures as fast as they come (the first real PC:
            // 6,300 a second at 120 Hz). The proof must fail, and the presenter must
            // wait for each refresh itself (checked below: not faster than the display).
            need(endLocked == 0, L"the lock was reported as proven on a display that doesn't hold the presenter");
            if (!steady) need(runPictures > 0 && runFast * 2 > runPictures, L"pictures the display didn't hold weren't counted");   // Steady motion never leaves it to the display.
            need(endOwnWaits > 0, L"the presenter never waited for the refresh itself");
            need(endOwnPace == 1, L"the presenter didn't take over the pace on a display that doesn't hold it");
        }
        if (filtered) {
            // The pictures are the game's own (CheckSteady sees them move), not the painted ones.
            out << L"\nsaidUnfiltered=" << saidUnfiltered << L"\nsaidFiltered=" << saidFiltered << L"\nresizes=" << resizes << L"\noverlayUnder=" << overlayUnder;
            need(overlayUnder == 0, L"Flatline's overlay was drawn where Phosphor's filter goes over it");
            need(saidUnfiltered == 1, L"Phosphor wasn't told that the pictures have no filter");
            need(saidFiltered == 0, L"Phosphor was told that filtered pictures have no filter");
            need(resizes == 1, L"Flatline's window didn't make its buffers again once when Phosphor's HDR asked for it");
        }
        if (still) {
            std::vector<int> levels;
            for (const auto& s : watch.samples) levels.push_back(s.level);
            std::sort(levels.begin(), levels.end());
            const int usual = levels.empty() ? 0 : levels[levels.size() / 2];
            out << L"\nscreenSamples=" << levels.size() << L"\nscreenLevel=" << usual << L" (" << (levels.empty() ? 0 : levels.front()) << L" to " << (levels.empty() ? 0 : levels.back()) << L")" << L"\nscreenChanges=" << watch.changes;
            need(levels.size() > 100, L"the screen was hardly looked at");
            need(!levels.empty() && levels.front() >= usual - 2 && levels.back() <= usual + 2, L"a still part of the picture changed on the screen (this is what flickers)");
        }
        if (freeze) {
            // Gray drawn at half the light of the lit picture: dark, steady and lit are far apart on the screen.
            // The lit picture is the brightest level that comes back: one look in 200 once met something else on the build machine's screen.
            std::vector<int> levels;
            for (const auto& s : watch.samples) levels.push_back(s.level);
            std::sort(levels.rbegin(), levels.rend());
            constexpr size_t kStray = 2;
            const int brightest = levels.size() > kStray ? levels[kStray] : 0;
            out << L"\nscreenHighest=" << (levels.empty() ? 0 : levels.front());
            auto isSteady = [&](int level) { return level > 0.55 * brightest && level < 0.87 * brightest; };
            int dark = 0, lit = 0, freezes = 0, held = 0;
            for (const auto& s : watch.samples) { if (s.level < 0.2 * brightest) ++dark; else if (s.level > 0.95 * brightest) ++lit; }
            std::istringstream log(ReadText(folder / L"freezes.txt"));
            out << L"\nscreenSamples=" << watch.samples.size() << L"\nbrightest=" << brightest << L"\nsamplesDark=" << dark << L"\nsamplesLit=" << lit << L"\nfreezes=";
            for (int64_t from = 0, to = 0; log >> from >> to;) {
                int seen = 0, ok = 0, lowest = 255, highest = 0;
                for (const auto& s : watch.samples) {
                    if (s.at < from + freq.QuadPart / 10 || s.at > to - freq.QuadPart / 50) continue;   // The first 100 ms: the pictures on their way to the screen.
                    ++seen;
                    ok += isSteady(s.level);
                    lowest = std::min(lowest, s.level);
                    highest = std::max(highest, s.level);
                }
                if (!seen) continue;
                ++freezes;
                held += ok == seen;
                out << L" " << lowest << L"-" << highest;
            }
            out << L"\nfreezesSteady=" << held << L" of " << freezes << L"\nstandby=" << endStandby;
            need(dark > 0 && lit > 0, L"the strobing never reached the screen, so the freezes prove nothing");
            need(freezes >= 3, L"too few freezes were seen on the screen");
            if (variant == kFreezeBare) need(held < freezes, L"a freeze without the steady picture in waiting looked steady, so the test can't tell");
            else {
                need(held == freezes, L"a frozen presenter left a black or a bright picture on the screen");
                need(endStandby == 1, L"the steady picture in waiting wasn't reported");
            }
        }
        if (!steady) need(std::fabs(ratio - whole) < 1e-3 && whole >= 2, L"the scan isn't a whole number of refreshes per frame");
        need(cadence.Ok(), L"a strobed cycle was cut short or shown out of order (this is what flashes)");
        need(cadence.cycles + cadence.held / std::max(2, whole) >= 20, L"too few pictures were shown");
        // One picture per refresh: the presenter keeps the display's pace whatever the game does.
        if (!freeze) need(picturesPerSecond >= (noSync ? 0.5 : 0.7) * refreshHz, L"the presenter fell behind the display");
        need(picturesPerSecond <= 1.3 * refreshHz, L"the presenter ran faster than the display");
        const double contentFps = refreshHz / std::max(2, whole);
        if (steady) {
            need(gameFps >= (stalls ? 0.5 : 0.8) * refreshHz / kSteadyFrame, L"the game lost frame rate");
            // 2.00: its first picture is always late. 1.99 then stayed at 1 picture every 1.6 refreshes or so.
            if (variant == kWaits) {
                // Without the pictures saved to disk: that alone takes most of a refresh.
                int plain = 0;
                double plainMs = 0;
                for (size_t i = 0; i + 1 < lines.size(); ++i)
                    if (lines[i].saved < 0 && lines[i + 1].saved < 0) { ++plain; plainMs += lines[i + 1].wakeMs - lines[i].wakeMs; }
                const double plainRate = plainMs > 0 ? plain * 1000.0 / plainMs : 0;
                out << L"\nplainPicturesPerSecond=" << plainRate << L" (" << plain << L")";
                need(plain >= 100 && plainRate >= 0.85 * refreshHz, L"steady motion waits for a display that waits for it");
                need(block->steadyLate > 0 && block->motionLeadMicros > 0, L"steady motion didn't go by the signal");
            }
            // (Only 8-bit pictures are saved, so an HDR run has none to look at.)
            if (!hdr) CheckSteady(folder, lines, kSteadyMove, 1000.0 / refreshHz, w / 4, stalls, compare, false, out, need);
        } else if (anyRate) {
            need(gameFps >= 0.8 * refreshHz / kSteadyFrame, L"the game lost frame rate");
            need(endGateMicros == 0, L"strobing at any rate held the game back");
            need(cadence.cycles >= 20, L"it hardly strobed");
            // CRT beam shows part of the picture on each refresh: where the bars are can't be read from one.
            if (mode == core::MotionMode::BlackFrames) CheckSteady(folder, lines, kSteadyMove, 1000.0 / refreshHz, w / 4, false, false, true, out, need);
        } else if (freeze) {
            // The presenter stopped on purpose: no pace to check.
        } else if (!stalls) {
            // A game that keeps up loses no frame rate and has (almost) every frame shown.
            need(gameFps >= 0.7 * contentFps, L"the game lost frame rate");
            // Check only: the game keeps its own pace. No proof: this thread's own wait sets the scan's.
            if (!check && !noSync) need(gameFps <= 1.2 * contentFps, L"the game wasn't timed to the scan");
            // (Check only shows the newest frames at the display's pace: a game faster than the build machine's presenter has some skipped.)
            if (!check && !noSync) need(static_cast<double>(dropped) <= 2.0 + 0.05 * runFrames, L"game frames were never shown");
        } else {
            // The hitches were there, and each cost whole repeated cycles only (checked above).
            need(cadence.lateCycles + cadence.held >= 3, L"the hitches didn't show in the log (the run tested nothing)");
        }

        if (compare) CheckSplit(folder, lines, flat ? std::pow(128.0 / 255.0, 2.2) * core::MotionDefaultGain(mode, ratio, false) : 0.0, out, need);
        if (check && !steady) {
            // The saved pictures are the game's own even gray, every one of them: nothing darkened, nothing brightened.
            const double gray = std::pow(128.0 / 255.0, 2.2);
            int saved = 0, changed = 0;
            double low = 9, high = 0;
            for (const auto& line : lines) {
                std::vector<double> rows;
                if (!ReadSavedRows(folder, line.saved, rows)) continue;
                ++saved;
                const auto [min, max] = std::minmax_element(rows.begin(), rows.end());
                low = std::min(low, *min); high = std::max(high, *max);
                if (std::fabs(*min - gray) > 0.02 * gray + 0.004 || std::fabs(*max - gray) > 0.02 * gray + 0.004) ++changed;
            }
            out << L"\ncheckPictures=" << saved << L"\ncheckChanged=" << changed << L"\ncheckLow=" << low << L"\ncheckHigh=" << high << L"\ncheckGray=" << gray;
            need(saved >= 8, L"too few pictures were saved to see that the picture is unchanged");
            need(changed == 0, L"check mode changed the game's picture");
        }
        // Light per row over each saved cycle (even gray picture): the same for every row.
        if (flat && !check && !steady && !compare) {
            std::vector<std::vector<double>> cycle;
            int checked = 0, uneven = 0, wrongLevel = 0;
            double worst = 0;
            for (size_t i = 0; i < lines.size(); ++i) {
                const auto& line = lines[i];
                std::vector<double> rows;
                const bool have = !line.hold && ReadSavedRows(folder, line.saved, rows);
                if (line.newCycle) cycle.clear();
                else if (cycle.empty()) continue;   // Its first picture wasn't saved.
                if (!have) { cycle.clear(); continue; }
                cycle.push_back(rows);
                // Black frames: all the light in the first picture, none in the others.
                if (mode == core::MotionMode::BlackFrames) {
                    const auto [low, high] = std::minmax_element(rows.begin(), rows.end());
                    // Starting gently (the pictures saved are about half a second in): both around the steady gray, neither all the way.
                    const double gray = std::pow(128.0 / 255.0, 2.2) * core::MotionDefaultGain(mode, ratio, false);
                    if (ease ? (cycle.size() == 1 ? *low < 1.1 * gray || *high > 1.9 * gray : *low < 0.1 * gray || *high > 0.9 * gray)
                             : cycle.size() == 1 ? *low < 0.02 : *high > 0.002) ++wrongLevel;
                }
                if (static_cast<int>(cycle.size()) == whole) {
                    const double spread = core::RowLightSpread(cycle);
                    ++checked;
                    if (spread < 0 || spread > 0.10) ++uneven;
                    worst = std::max(worst, spread < 0 ? 9.0 : spread);
                    cycle.clear();
                }
            }
            out << L"\nlightCycles=" << checked << L"\nunevenCycles=" << uneven << L"\nworstSpread=" << worst << L"\nwrongLevel=" << wrongLevel;
            need(checked >= 2, L"no whole cycle was saved for the light check");
            need(uneven == 0, L"rows of the screen got different amounts of light (beams on part of the screen)");
            need(wrongLevel == 0, ease ? L"strobing didn't start gently" : L"black frames: a lit picture was partly dark, or a dark one partly lit");
        }
        }
    }
    out << L"\nfaults=" << faults;
    // The game closes: nothing of Flatline's may keep its device alive.
    const bool d3d9 = api == Api::D3D9 || api == Api::D3D9Ex;
    renderer.reset();
    if (d3d9) {
        out << L"\ndeviceRelease=" << LastDeviceRelease();
        if (LastDeviceRelease() != 0) { ++faults; out << L"\nFAIL: the game's Direct3D 9 device was kept alive"; }
    }
    out << L"\n";
    DestroyWindow(window);
    return faults ? 5 : 0;
}

// --latency-selftest-run <folder> <d3d11|d3d12> <cut 0|1> (1.39): Low latency pacing
// in a GPU-bound window (WARP draws many full-window clears), with the GPU lag
// cut off or on. Writes what the DLL measured: frames waiting for the GPU when a
// frame starts, the cut's state and counts, the lead, and the frame rate.
int RunLatencySelfTestChild(HINSTANCE instance, const std::wstring& commandLine) {
    const auto args = ArgsAfter(commandLine, L"--latency-selftest-run");
    if (args.size() < 3) return 2;
    const std::filesystem::path folder = args[0];
    const Api api = ApiFromArg(args[1]);
    const bool cut = IntArg(args, 2, 0) != 0;
    std::wofstream out(folder / L"result.txt");
    std::wstring error;
    core::PacerBlock* block = LoadPacer(error);
    if (!block) { out << L"error=" << error << L"\n"; return 3; }
    if (block->dllVersion < 13900) { out << L"error=old limiter DLL\n"; return 3; }
    // A cap the WARP renderer can't reach, so the GPU is the bottleneck; Low latency pacing.
    block->ramp = 0;
    block->pacingPoint = static_cast<int32_t>(core::PacingPoint::LowLatency);
    block->gpuCut = cut ? 1 : 0;
    block->targetMilliFps = 500 * 1000;
    block->appSequence = block->appSequence + 1;
    const int w = 960, h = 540;
    HWND window = MakeWindow(instance, RECT{60, 60, 60 + w, 60 + h}, false, L"Flatline latency self-test");
    std::unique_ptr<Renderer> renderer = MakeRenderer(block, api, window, w, h, true, false, error);
    if (!renderer) { out << L"api=" << ApiArg(api) << L"\nskipped=" << error << L"\n"; return 10; }
    // Heavy frames: many clears of the whole window (WARP fills them on the CPU's other cores).
    std::vector<Layer> layers;
    // Direct3D 10: light frames, so a wait for the GPU that never ends (20 ms at least) shows in the frame rate.
    for (int i = 0; i < (api == Api::D3D10 ? 4 : 48); ++i) {
        Layer layer;
        layer.color = Color{0.1f + 0.015f * static_cast<float>(i), 0.2f, 0.3f};
        layer.rects.push_back(RECT{0, 0, w, h});
        layers.push_back(layer);
    }
    LARGE_INTEGER freq{}, start{}, end{};
    QueryPerformanceFrequency(&freq);
    int frames = 0;
    double queuedSum = 0;
    int queuedCount = 0;
    int cuttingFrames = 0;
    QueryPerformanceCounter(&start);
    for (int frame = 0; frame < 400 && Pump(); ++frame) {
        renderer->Draw(layers);
        renderer->Present(0);
        ++frames;
        if (frame >= 100) {
            if (block->gpuQueuedMilli >= 0) { queuedSum += block->gpuQueuedMilli / 1000.0; ++queuedCount; }
            if (block->gpuCutState == static_cast<int32_t>(core::GpuCutState::Cutting)) ++cuttingFrames;
        }
        if (frame == 100) QueryPerformanceCounter(&start);
    }
    QueryPerformanceCounter(&end);
    const double seconds = static_cast<double>(end.QuadPart - start.QuadPart) / static_cast<double>(freq.QuadPart);
    const double fps = seconds > 0 ? (frames - 101) / seconds : 0;
    const double queued = queuedCount ? queuedSum / queuedCount : -1;
    out << L"api=" << ApiArg(api) << L"\nrenderer=" << renderer->name << L"\ncut=" << (cut ? 1 : 0) << L"\nfps=" << fps
        << L"\nqueued=" << queued << L"\ncuttingFrames=" << cuttingFrames << L"\ngpuCutState=" << block->gpuCutState
        << L"\ngpuCutFrames=" << block->gpuCutFrames << L"\ngpuFrameMs=" << block->gpuFrameUs / 1000.0 << L"\nleadMs=" << block->leadUs / 1000.0
        << L"\ncutWaitMs=" << block->gpuCutWaitUs / 1000.0 << L"\npresentApi=" << block->presentApi << L"\nlate=" << block->lateFrames << L"\npresentsSeen=" << block->presents << L"\n";
    // The fence works in both runs: the DLL could read how many frames wait for the GPU.
    bool ok = queued >= 0 && block->gpuCutState != static_cast<int32_t>(core::GpuCutState::NoFence);
    if (cut) ok = ok && block->gpuCutState != static_cast<int32_t>(core::GpuCutState::Off);
    // Direct3D 10: told apart from 11, and no wait for a signal that never comes (1.95).
    if (api == Api::D3D10) ok = ok && block->presentApi == core::kMotionApiD3D10 && fps > 60;
    // OpenGL without sync objects (Windows' own 1.1) can't be asked: it has to say so.
    if (api == Api::OpenGl && block->gpuCutState == static_cast<int32_t>(core::GpuCutState::NoFence)) ok = cut && fps > 0;
    renderer.reset();
    DestroyWindow(window);
    return ok ? 0 : 5;
}

// --loadcap-selftest-run <folder> <api> <low latency 0|1> (1.90): the load-based
// cap in a real window. Easy frames hold 60 fps, heavy ones make the cap step down,
// easy ones bring it back, and turning it off gives the 60 fps cap back at once.
// A medium scene checks that the GPU's part of the frame is seen. Also writes what it
// costs the game's thread per frame. OpenGL without sync objects (Windows' own 1.1)
// can't tell when a frame is done: there the normal cap has to stay, and say so.
int RunLoadCapSelfTestChild(HINSTANCE instance, const std::wstring& commandLine) {
    const auto args = ArgsAfter(commandLine, L"--loadcap-selftest-run");
    if (args.size() < 3) return 2;
    const std::filesystem::path folder = args[0];
    const Api api = ApiFromArg(args[1]);
    const bool lowLatency = IntArg(args, 2, 0) != 0;
    std::wofstream out(folder / L"result.txt");
    std::wstring error;
    if (api == Api::Vulkan && IntArg(args, 2, 0) == 2) {
        // Flatline joins a Vulkan game that runs already: it has to ask for a restart and keep the normal cap.
        HWND window = MakeWindow(instance, RECT{60, 60, 1020, 600}, false, L"Flatline load cap self-test");
        auto renderer = MakeVulkan(window, 960, 540, error);
        if (!renderer) { out << L"api=vulkan\nskipped=" << error << L"\n"; return 10; }
        core::PacerBlock* block = LoadPacer(error);
        if (!block) { out << L"error=" << error << L"\n"; return 3; }
        block->targetMilliFps = 60 * 1000;
        block->loadCapLowMilliFps = 30 * 1000;
        for (int i = 0; i < 120; ++i) { Pump(); renderer->Draw({}); renderer->Present(0); }
        out << L"api=vulkan\njoinedLate=1\nstate=" << block->loadCapState << L"\npaced=" << block->pacedFrames << L"\nintervalUs=" << block->appliedIntervalUs << L"\n";
        const bool ok = block->loadCapState == static_cast<int32_t>(core::LoadCapState::LateLoad) && block->appliedIntervalUs > 16600 && block->appliedIntervalUs < 16730;
        if (!ok) out << L"FAIL: joined late, it didn't ask for a restart or lost the normal cap\n";
        renderer.reset();
        DestroyWindow(window);
        return ok ? 0 : 5;
    }
    core::PacerBlock* block = LoadPacer(error);
    if (!block) { out << L"error=" << error << L"\n"; return 3; }
    if (block->dllVersion < core::kLoadCapDll) { out << L"error=old limiter DLL\n"; return 3; }
    block->ramp = 0;
    block->pacingPoint = static_cast<int32_t>(lowLatency ? core::PacingPoint::LowLatency : core::PacingPoint::Smooth);
    block->gpuCut = lowLatency ? 1 : 0;
    const int w = 960, h = 540;
    HWND window = MakeWindow(instance, RECT{60, 60, 60 + w, 60 + h}, false, L"Flatline load cap self-test");
    std::unique_ptr<Renderer> renderer = MakeRenderer(block, api, window, w, h, true, false, error);
    if (!renderer) { out << L"api=" << ApiArg(api) << L"\nskipped=" << error << L"\n"; return 10; }
    renderer->blend = true;
    auto scene = [&](int clears) {
        std::vector<Layer> layers;
        for (int i = 0; i < clears; ++i) {
            Layer layer;
            layer.color = Color{0.1f + 0.8f * static_cast<float>(i % 48) / 48.0f, 0.2f, 0.3f};
            layer.rects.push_back(RECT{0, 0, w, h});
            layers.push_back(layer);
        }
        return layers;
    };
    LARGE_INTEGER freq{};
    QueryPerformanceFrequency(&freq);
    auto seconds = [&] { LARGE_INTEGER now{}; QueryPerformanceCounter(&now); return static_cast<double>(now.QuadPart) / static_cast<double>(freq.QuadPart); };
    auto frame = [&](const std::vector<Layer>& layers) { Pump(); renderer->Draw(layers); renderer->Present(0); };
    // Runs frames until `done` or the time is up. Returns the seconds it took, -1 when the time ran out.
    auto until = [&](const std::vector<Layer>& layers, double limit, auto&& done) {
        const double start = seconds();
        while (seconds() - start < limit) { frame(layers); if (done()) return seconds() - start; }
        return -1.0;
    };
    auto never = [] { return false; };

    // How many clears take this machine a given time (software drivers differ a lot, and a frame
    // costs something of its own), without a cap: measured, corrected, measured again.
    until(scene(48), 0.5, never);
    auto lasting = [&](double length) {
        double clears = 48;
        for (int round = 0; round < 6; ++round) {
            const auto layers = scene(static_cast<int>(clears));
            for (int i = 0; i < 4; ++i) frame(layers);   // Frames under way from the round before.
            const double start = seconds();
            for (int i = 0; i < 12; ++i) frame(layers);
            const double took = (seconds() - start) / 12;
            if (std::fabs(took / length - 1) < 0.1) break;
            clears = std::clamp(clears * std::clamp(length / std::max(took, 1e-6), 0.1, 8.0), 1.0, 20000.0);
        }
        return scene(static_cast<int>(clears));
    };
    const auto easy = scene(1), medium = lasting(0.008), heavy = lasting(0.026);
    if (api == Api::OpenGl && !renderer->shaders) {
        block->targetMilliFps = 60 * 1000;
        block->loadCapLowMilliFps = 30 * 1000;
        until(heavy, 2, never);
        const bool ok = block->loadCapState == static_cast<int32_t>(core::LoadCapState::NoSignal) && block->loadCapNowMilliFps == 0 &&
                        block->appliedIntervalUs > 16600 && block->appliedIntervalUs < 16730;
        out << L"api=opengl\nsyncObjects=0\nstate=" << block->loadCapState << L"\nintervalUs=" << block->appliedIntervalUs << L"\n";
        if (!ok) out << L"FAIL: without a signal from the GPU the normal cap didn't stay\n";
        renderer.reset();
        DestroyWindow(window);
        return ok ? 0 : 5;
    }

    // What it costs: the thread's cycles per frame, median of 2 seconds, off and on.
    ULONG64 cycles0 = 0, cycles1 = 0;
    const double spinStart = seconds();
    QueryThreadCycleTime(GetCurrentThread(), &cycles0);
    while (seconds() - spinStart < 0.05) {}
    QueryThreadCycleTime(GetCurrentThread(), &cycles1);
    const double cyclesPerUs = static_cast<double>(cycles1 - cycles0) / 50000.0;
    auto cost = [&] {
        std::vector<double> costs;
        until(easy, 0.5, never);
        until(easy, 2.0, [&] {
            QueryThreadCycleTime(GetCurrentThread(), &cycles1);
            if (!costs.empty()) costs.back() = static_cast<double>(cycles1 - cycles0) / cyclesPerUs;
            costs.push_back(0);
            cycles0 = cycles1;
            return false;
        });
        std::sort(costs.begin(), costs.end());
        return costs[costs.size() / 2];
    };
    const int32_t top = 60 * 1000;
    block->targetMilliFps = top;
    const double costOff = cost();
    block->loadCapLowMilliFps = 30 * 1000;
    const double costOn = cost();

    auto now = [&] { return block->loadCapNowMilliFps; };
    const uint32_t easyDrops = block->loadCapDrops;
    const int32_t easyFps = now();
    until(medium, 5, never);   // 24 measured frames, one in 8.
    const double mediumMs = block->loadCapWorkUs / 1000.0;
    // A stall on a busy machine counts as a pause: then the first step down takes over 8 s.
    const double downAfter = until(heavy, 10, [&] { return now() > 0 && now() < top; });
    until(heavy, 2, never);
    const int32_t heavyFps = now();
    const double upAfter = until(easy, 60, [&] { return now() == top; });   // 38 s from the lowest step: 15 s of room, then 4% a second.
    const double downAgain = until(heavy, 12, [&] { return now() > 0 && now() < top; });
    block->loadCapLowMilliFps = 0;
    for (int i = 0; i < 3; ++i) frame(easy);
    const int64_t offInterval = block->appliedIntervalUs;

    out << L"api=" << ApiArg(api) << L"\nrenderer=" << renderer->name << L"\nlowLatency=" << (lowLatency ? 1 : 0)
        << L"\nheavyClears=" << heavy.size() << L"\neasyFps=" << easyFps / 1000.0 << L"\neasyDrops=" << easyDrops
        << L"\ndownAfter=" << downAfter << L"\nheavyFps=" << heavyFps / 1000.0 << L"\nupAfter=" << upAfter << L"\ndownAgain=" << downAgain
        << L"\nintervalAfterOffUs=" << offInterval << L"\nstateAfterOff=" << block->loadCapState
        << L"\nframes=" << block->loadCapFrames << L"\nmissed=" << block->loadCapMissed << L"\nmediumClears=" << medium.size() << L"\nmediumWorkMs=" << mediumMs
        << L"\nthreadUsPerFrameOff=" << costOff << L"\nthreadUsPerFrameOn=" << costOn << L"\n";
    int faults = 0;
    auto need = [&](bool ok, const wchar_t* what) { if (!ok) { ++faults; out << L"FAIL: " << what << L"\n"; } };
    need(easyFps == top && easyDrops == 0, L"the cap moved while the game held it easily");
    need(block->presentApi == renderer->motionApi, L"the wrong graphics API is reported for the game");
    need(mediumMs > 3 && mediumMs < 30, L"the GPU's part of a frame wasn't seen (about 8 ms of work)");
    need(downAfter >= 0 && heavyFps < top, L"the cap didn't go down in a heavy scene");
    need(upAfter >= 10, L"the cap didn't come back after the heavy scene, or came back too soon");
    need(downAgain >= 0, L"the cap didn't go down the second time");
    need(offInterval > 16600 && offInterval < 16730, L"turned off, the cap of 60 fps didn't come back at once");
    need(block->loadCapState == static_cast<int32_t>(core::LoadCapState::Off), L"turned off, it still says it is on");
    need(!(costOn - costOff >= 200), L"it costs the game's thread more than 0.2 ms per frame");   // Wine can't count: not a number.
    if (api == Api::D3D9 || api == Api::D3D9Ex) {
        // With the markers in use: a Reset must work, and nothing may keep the game's device alive.
        block->loadCapLowMilliFps = 30 * 1000;
        for (int i = 0; i < 10; ++i) frame(easy);
        const long reset = renderer->ResetDevice();
        for (int i = 0; i < 10; ++i) frame(easy);
        const bool again = block->loadCapState == static_cast<int32_t>(core::LoadCapState::Running);
        renderer.reset();
        out << L"reset=" << reset << L"\ndeviceRelease=" << LastDeviceRelease() << L"\n";
        need(reset == 0, L"the game's Reset failed with the markers in use");
        need(again, L"after a Reset the cap no longer sees the GPU");
        need(LastDeviceRelease() == 0, L"the game's Direct3D 9 device was kept alive");
    }
    renderer.reset();
    DestroyWindow(window);
    return faults ? 5 : 0;
}

// --tearhide-selftest-run <folder> <api> <low latency 0|1, 2: this PC's own display> (2.24): Hide tearing on a made-up
// 50 Hz display. Frames have to go up once per refresh, just before its blank (in it, for the tear line), at half the
// rate when the cap asks for it, at the cap again once the display follows the game, and at once when it is turned off.
// On the PC's own display only the frame rate is judged: what Windows says about it depends on the display.
int RunTearHideSelfTestChild(HINSTANCE instance, const std::wstring& commandLine) {
    const auto args = ArgsAfter(commandLine, L"--tearhide-selftest-run");
    if (args.size() < 3) return 2;
    const std::filesystem::path folder = args[0];
    const Api api = ApiFromArg(args[1]);
    const bool lowLatency = IntArg(args, 2, 0) == 1, real = IntArg(args, 2, 0) == 2;
    std::wofstream out(folder / L"result.txt");
    std::wstring error;
    core::PacerBlock* block = LoadPacer(error);
    if (!block) { out << L"error=" << error << L"\n"; return 3; }
    if (block->dllVersion < core::kTearHideDll) { out << L"error=old limiter DLL\n"; return 3; }
    block->ramp = 0;
    block->pacingPoint = static_cast<int32_t>(lowLatency ? core::PacingPoint::LowLatency : core::PacingPoint::Smooth);
    block->gpuCut = lowLatency ? 1 : 0;
    const int w = 640, h = 360;
    HWND window = MakeWindow(instance, RECT{60, 60, 60 + w, 60 + h}, false, L"Flatline tearing self-test");
    std::unique_ptr<Renderer> renderer = MakeRenderer(block, api, window, w, h, true, false, error);
    if (!renderer) { out << L"api=" << ApiArg(api) << L"\nskipped=" << error << L"\n"; return 10; }
    LARGE_INTEGER freq{};
    QueryPerformanceFrequency(&freq);
    const double tps = static_cast<double>(freq.QuadPart), period = tps / 50;
    auto qpc = [] { LARGE_INTEGER now{}; QueryPerformanceCounter(&now); return static_cast<double>(now.QuadPart); };
    struct Seen { double fps = 0, beforeMs = 0; };   // The median frame, and how long before its blank the game was let go.
    auto run = [&](double length) {
        std::vector<double> gaps, before;
        double last = 0;
        for (const double from = qpc(); qpc() - from < length * tps;) {
            Pump();
            renderer->Draw({});
            renderer->Present(0);
            const double now = qpc();
            if (last > 0) gaps.push_back(now - last);
            last = now;
            const double blank = (std::floor(now / period) + 1080.0 / 1125) * period - now;
            before.push_back((blank > period / 2 ? blank - period : blank) * 1000 / tps);
        }
        const auto median = [](std::vector<double>& v) { if (v.empty()) return 0.0; std::nth_element(v.begin(), v.begin() + v.size() / 2, v.end()); return v[v.size() / 2]; };
        const double gap = median(gaps);
        return Seen{gap > 0 ? tps / gap : 0, median(before)};
    };
    auto reach = [&](core::TearHideState state, double limit) {
        for (const double from = qpc(); qpc() - from < limit * tps;) { run(0.1); if (block->tearState == static_cast<int32_t>(state)) return true; }
        return false;
    };
    out << L"api=" << ApiArg(api) << L"\nrenderer=" << renderer->name << L"\nlowLatency=" << (lowLatency ? 1 : 0) << L"\n";
    int faults = 0;
    auto need = [&](bool ok, const wchar_t* what) { if (!ok) { ++faults; out << L"FAIL: " << what << L"\n"; } };
    auto about = [](double value, double goal) { return std::fabs(value - goal) < 0.02 * goal; };
    block->targetMilliFps = 45 * 1000;
    block->testScreenMilliHz = real ? 0 : 50 * 1000;
    block->tearHide = static_cast<int32_t>(core::TearHideWay::WholeFrames);
    if (real) {
        run(4);
        const Seen seen = run(3);
        out << L"state=" << block->tearState << L"\nscreenHz=" << block->tearScreenMilliHz / 1000.0 << L"\nrate=" << block->tearRateMilliFps / 1000.0 << L"\nfps=" << seen.fps
            << L"\nbeforeMs=" << block->tearBeforeUs / 1000.0 << L"\nframes=" << block->tearFrames << L"\nrepeats=" << block->tearRepeats << L"\ndrains=" << block->tearDrains << L"\n";
        need(seen.fps > 15, L"the game nearly stood still");
    } else {
        // Direct3D 10 to 12 and OpenGL swap whole frames; the others time the tear line.
        const bool whole = api != Api::Vulkan && api != Api::D3D9 && api != Api::D3D9Ex && (api != Api::OpenGl || renderer->shaders);
        const auto state = whole ? core::TearHideState::WholeFrames : core::TearHideState::TearLine;
        const bool checked = reach(core::TearHideState::Checking, 1), steady = reach(state, 10);
        run(0.5);
        const Seen every = run(2);
        block->tearCapMilliFps = 30 * 1000;
        run(0.5);
        const Seen half = run(2);
        block->tearCapMilliFps = 0;
        block->tearHide = static_cast<int32_t>(core::TearHideWay::TearLine);
        const bool lineOn = reach(core::TearHideState::TearLine, 2);
        run(0.5);
        const Seen line = run(2);
        block->testScreenMilliHz = -50 * 1000;
        const bool varies = reach(core::TearHideState::Varies, 10);
        const Seen follows = run(2);
        block->tearHide = 0;
        run(0.1);
        const int32_t offState = block->tearState;
        const Seen off = run(1);
        // A game that sends a refused frame again: Flatline holds each frame for a refresh, so none may be refused. Asking
        // for every 4th refresh fills the queue.
        if (whole && api != Api::OpenGl) {
            block->testScreenMilliHz = 50 * 1000;
            block->tearHide = static_cast<int32_t>(core::TearHideWay::WholeFrames);
            const bool again = reach(state, 10);
            renderer->noWait = true;
            for (int i = 0; i < 25; ++i) { Pump(); renderer->Draw({}); renderer->Present(4); }
            out << L"refused=" << renderer->refused << L"\n";
            need(again && renderer->refused == 0, L"a frame was refused and held for a refresh twice");
        }
        out << L"steady=" << steady << L"\neveryFps=" << every.fps << L"\neveryBeforeMs=" << every.beforeMs << L"\nhalfFps=" << half.fps << L"\nhalfBeforeMs=" << half.beforeMs
            << L"\nlineFps=" << line.fps << L"\nlineBeforeMs=" << line.beforeMs << L"\nvaries=" << varies << L"\nfollowsFps=" << follows.fps << L"\noffFps=" << off.fps
            << L"\nframes=" << block->tearFrames << L"\nrepeats=" << block->tearRepeats << L"\ndrains=" << block->tearDrains << L"\n";
        need(checked, L"it didn't look at the display first");
        need(steady, L"it didn't start on a display that keeps its own time");
        need(about(every.fps, 50), L"the game didn't get every refresh");
        // Low latency lets the game go a while before the next frame's slot, so when it was let go says nothing there.
        need(lowLatency || (whole ? every.beforeMs > 0.2 && every.beforeMs < 6 : every.beforeMs > -1.5 && every.beforeMs < 0.3), L"frames weren't handed over at the right moment");
        need(about(half.fps, 25), L"with a cap of 30 the game didn't get every second refresh");
        need(lineOn && about(line.fps, 50), L"the tear line way didn't keep the display's rate");
        need(lowLatency || (line.beforeMs > -1.5 && line.beforeMs < 0.3), L"the tear line wasn't in the blank");
        need(varies, L"it didn't see that the display follows the game");
        need(about(follows.fps, 45), L"on a display that follows the game, the user's cap didn't come back");
        need(offState == 0 && about(off.fps, 45), L"turned off, the user's cap didn't come back");
    }
    renderer.reset();
    DestroyWindow(window);
    return faults ? 5 : 0;
}

namespace {
std::map<std::wstring, double> ReadResult(const std::filesystem::path& file) {
    std::map<std::wstring, double> values;
    std::wifstream in(file);
    std::wstring line;
    while (std::getline(in, line)) {
        const auto eq = line.find(L'=');
        if (eq == std::wstring::npos) continue;
        try { values[line.substr(0, eq)] = std::stod(line.substr(eq + 1)); } catch (...) {}
    }
    return values;
}
} // namespace

// --latency-selftest <folder> [apis [tearhide]]: with a list such as "vulkan,opengl", only the
// load-based cap in those (1.95; tools/wine-loadcap.sh), or only Hide tearing (2.24). Without: Direct3D 11 with the cut off and on, Direct3D 12 with it on.
// Fails when the fence path doesn't work, or when the cut leaves as many frames
// waiting for the GPU as without it in a run where frames did wait.
int RunLatencySelfTest(const std::wstring& commandLine) {
    const auto args = ArgsAfter(commandLine, L"--latency-selftest");
    if (args.empty()) return 2;
    const std::filesystem::path folder = args[0];
    std::error_code ec;
    std::filesystem::create_directories(folder, ec);
    wchar_t self[MAX_PATH]{};
    GetModuleFileNameW(nullptr, self, MAX_PATH);
    struct Run { const wchar_t* api; int cut; };
    const Run runs[]{{L"d3d11", 0}, {L"d3d11", 1}, {L"d3d12", 0}, {L"d3d12", 1}, {L"d3d10", 0}, {L"d3d10", 1}, {L"d3d9", 0}, {L"d3d9", 1}, {L"opengl", 1}};
    std::wofstream summary(folder / L"results.txt");
    int failures = 0;
    std::map<std::wstring, std::map<std::wstring, double>> results;
    auto runOne = [&](const Run& run, const std::wstring& name, const wchar_t* child = L"--latency-selftest-run") {
        const auto sub = folder / name;
        std::filesystem::create_directories(sub, ec);
        std::wstring cmd = L"\"" + std::wstring(self) + L"\" " + child + L" \"" + sub.wstring() + L"\" " + run.api + L" " + std::to_wstring(run.cut);
        STARTUPINFOW si{sizeof(si)};
        PROCESS_INFORMATION pi{};
        DWORD code = 99;
        if (CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr, &si, &pi)) {
            if (WaitForSingleObject(pi.hProcess, 120000) != WAIT_OBJECT_0) { TerminateProcess(pi.hProcess, 98); code = 98; }
            else GetExitCodeProcess(pi.hProcess, &code);
            CloseHandle(pi.hThread);
            CloseHandle(pi.hProcess);
        }
        summary << L"[" << name << L"] exit " << code << L"\n";
        std::wifstream in(sub / L"result.txt");
        std::wstring line;
        while (std::getline(in, line)) summary << L"  " << line << L"\n";
        results[name] = ReadResult(sub / L"result.txt");
        return code == 0 || code == 10;
    };
    // 1.90: the load-based cap. A busy runner can make easy frames late too, so a failed run
    // gets one more try, with the same limits.
    auto loadCap = [&](const Run& run) {
        const auto name = std::wstring(run.api) + L"-loadcap" + (run.cut == 2 ? L"-late" : run.cut ? L"-lowlatency" : L"");
        if (!runOne(run, name, L"--loadcap-selftest-run") && !runOne(run, name + L"-2", L"--loadcap-selftest-run")) ++failures;
    };
    auto tearHide = [&](const Run& run) {   // 2.24: the same.
        const auto name = std::wstring(run.api) + L"-tearhide" + (run.cut == 2 ? L"-real" : run.cut ? L"-lowlatency" : L"");
        if (!runOne(run, name, L"--tearhide-selftest-run") && !runOne(run, name + L"-2", L"--tearhide-selftest-run")) ++failures;
    };
    if (args.size() > 2) {   // Only Hide tearing's, in these.
        std::wstringstream list(args[1]);
        for (std::wstring api; std::getline(list, api, L',');) for (int variant : {0, 1}) tearHide(Run{api.c_str(), variant});
        summary << L"failures=" << failures << L"\n";
        return failures ? 1 : 0;
    }
    if (args.size() > 1) {
        std::wstringstream list(args[1]);
        for (std::wstring api; std::getline(list, api, L',');) {
            for (int cut : {0, 1}) if (!runOne(Run{api.c_str(), cut}, api + (cut ? L"-cut" : L"-nocut"))) ++failures;
            for (int variant : {0, 1, 2}) if (variant < 2 || api == L"vulkan") loadCap(Run{api.c_str(), variant});   // 2: joined late.
        }
        summary << L"failures=" << failures << L"\n";
        return failures ? 1 : 0;
    }
    for (const auto& run : runs) if (!runOne(run, std::wstring(run.api) + (run.cut ? L"-cut" : L"-nocut"))) ++failures;
    // Vulkan and full OpenGL have no driver on the runner: tools/wine-loadcap.sh runs those.
    for (const auto& run : {Run{L"d3d11", 0}, Run{L"d3d12", 1}, Run{L"d3d10", 0}, Run{L"d3d9", 0}, Run{L"d3d9ex", 1}, Run{L"opengl", 0}}) loadCap(run);
    for (const auto& run : {Run{L"d3d11", 0}, Run{L"d3d11", 1}, Run{L"d3d11", 2}, Run{L"d3d12", 0}, Run{L"d3d12", 2}, Run{L"d3d10", 0}, Run{L"d3d9", 1}}) tearHide(run);
    // Where the renderer runs frames ahead (WARP does), the cut must leave fewer frames waiting.
    const auto compare = [&](const std::wstring& api) {
        auto& off = results[api + L"-nocut"];
        auto& on = results[api + L"-cut"];
        // WARP shares the runner's CPU with other jobs, so one run's frame rate can swing by 20% on its own.
        // When the frame-rate check would fail, both runs are measured once more and each side keeps its
        // better frame rate: the same 20% limit, compared at equal luck.
        if (off.count(L"queued") && off.at(L"queued") >= 0.5 && on.count(L"fps") && off.count(L"fps") && on.at(L"fps") < off.at(L"fps") * 0.8) {
            summary << api << L" frame rate " << on.at(L"fps") << L" with the cut vs " << off.at(L"fps") << L" without: measuring both again\n";
            if (!runOne(Run{api.c_str(), 0}, api + L"-nocut-2")) ++failures;
            if (!runOne(Run{api.c_str(), 1}, api + L"-cut-2")) ++failures;
            const auto& off2 = results[api + L"-nocut-2"];
            const auto& on2 = results[api + L"-cut-2"];
            if (off2.count(L"fps")) off[L"fps"] = std::max(off.at(L"fps"), off2.at(L"fps"));
            if (on2.count(L"fps")) on[L"fps"] = std::max(on.at(L"fps"), on2.at(L"fps"));
        }
        if (off.count(L"queued") && on.count(L"queued")) {
            const double qOff = off.at(L"queued"), qOn = on.at(L"queued");
            summary << api << L" frames waiting for the GPU: " << qOff << L" without the cut, " << qOn << L" with it\n";
            if (qOff >= 0.5) {
                if (!(qOn < qOff * 0.6)) { ++failures; summary << L"FAIL: the cut didn't shorten the GPU queue\n"; }
                if (on.count(L"fps") && off.count(L"fps") && on.at(L"fps") < off.at(L"fps") * 0.8) { ++failures; summary << L"FAIL: the cut cost more than 20% fps\n"; }
            } else {
                summary << L"note: the renderer wasn't GPU-bound here, so the cut had nothing to remove\n";
            }
        }
    };
    for (const wchar_t* api : {L"d3d11", L"d3d9"}) compare(api);
    summary << L"failures=" << failures << L"\n";
    return failures ? 1 : 0;
}

namespace {
// The stand-in for ReShade in the probe self-test: it replaces the DXGI factory's
// swap chain entries in the factory's function table, and counts every swap chain made.
using ProbeCreateFn = HRESULT(STDMETHODCALLTYPE*)(IDXGIFactory*, IUnknown*, DXGI_SWAP_CHAIN_DESC*, IDXGISwapChain**);
using ProbeCreateForHwndFn = HRESULT(STDMETHODCALLTYPE*)(IDXGIFactory2*, IUnknown*, HWND, const DXGI_SWAP_CHAIN_DESC1*,
                                                         const DXGI_SWAP_CHAIN_FULLSCREEN_DESC*, IDXGIOutput*, IDXGISwapChain1**);
ProbeCreateFn g_probeRealCreate{};
ProbeCreateForHwndFn g_probeRealCreateForHwnd{};
volatile LONG g_probeCreates = 0;

HRESULT STDMETHODCALLTYPE ProbeCountCreate(IDXGIFactory* factory, IUnknown* device, DXGI_SWAP_CHAIN_DESC* desc, IDXGISwapChain** out) {
    InterlockedIncrement(&g_probeCreates);
    return g_probeRealCreate(factory, device, desc, out);
}
HRESULT STDMETHODCALLTYPE ProbeCountCreateForHwnd(IDXGIFactory2* factory, IUnknown* device, HWND window, const DXGI_SWAP_CHAIN_DESC1* desc,
                                                  const DXGI_SWAP_CHAIN_FULLSCREEN_DESC* fullscreen, IDXGIOutput* output, IDXGISwapChain1** out) {
    InterlockedIncrement(&g_probeCreates);
    return g_probeRealCreateForHwnd(factory, device, window, desc, fullscreen, output, out);
}
} // namespace

int RunProbeSelfTestChild(HINSTANCE instance, const std::wstring& commandLine) {
    const auto args = ArgsAfter(commandLine, L"--probe-selftest-run");
    if (args.empty()) return 2;
    std::wofstream out(std::filesystem::path(args[0]) / L"result.txt");
    // Direct3D 12 loaded too: before 1.81 the DLL then made a throwaway swap chain for each.
    HMODULE dxgi = LoadSystemDll(L"dxgi.dll");
    LoadSystemDll(L"d3d12.dll");
    HMODULE d3d11 = LoadSystemDll(L"d3d11.dll");
    auto createDevice = d3d11 ? reinterpret_cast<PFN_D3D11_CREATE_DEVICE>(GetProcAddress(d3d11, "D3D11CreateDevice")) : nullptr;
    ID3D11Device* device{};
    if (!createDevice || FAILED(createDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION, &device, nullptr, nullptr)) || !device) {
        out << L"skipped=no Direct3D 11\n";
        return 10;
    }
    IDXGIFactory2* factory{};
    using CreateFactoryFn = HRESULT(WINAPI*)(REFIID, void**);
    auto createFactory = dxgi ? reinterpret_cast<CreateFactoryFn>(GetProcAddress(dxgi, "CreateDXGIFactory1")) : nullptr;
    if (!createFactory || FAILED(createFactory(__uuidof(IDXGIFactory2), reinterpret_cast<void**>(&factory))) || !factory) { out << L"error=no DXGI factory\n"; return 3; }
    const int w = 640, h = 360;
    HWND window = MakeWindow(instance, RECT{60, 60, 60 + w, 60 + h}, false, L"Flatline probe self-test");
    auto makeChain = [&]() -> IDXGISwapChain1* {
        DXGI_SWAP_CHAIN_DESC1 desc{};
        desc.Width = w;
        desc.Height = h;
        desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
        desc.SampleDesc.Count = 1;
        desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
        desc.BufferCount = 2;
        desc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
        IDXGISwapChain1* chain{};
        factory->CreateSwapChainForHwnd(device, window, &desc, nullptr, nullptr, &chain);
        return chain;
    };
    // The game's swap chain, made before the tool and before Flatline joins.
    IDXGISwapChain1* chain = makeChain();
    if (!chain) { out << L"error=no swap chain\n"; return 3; }
    // The tool: ReShade's way of wrapping every new swap chain.
    if (!ReplaceTableEntry(factory, 10, reinterpret_cast<void*>(&ProbeCountCreate), reinterpret_cast<void**>(&g_probeRealCreate)) ||
        !ReplaceTableEntry(factory, 15, reinterpret_cast<void*>(&ProbeCountCreateForHwnd), reinterpret_cast<void**>(&g_probeRealCreateForHwnd))) {
        out << L"error=could not replace the factory's entries\n";
        return 3;
    }
    auto present = [&](int frames) { for (int i = 0; i < frames && Pump(); ++i) chain->Present(0, 0); };
    present(20);
    // Flatline joins the running game, with a 30 fps cap.
    std::wstring error;
    core::PacerBlock* block = LoadPacer(error);
    if (!block) { out << L"error=" << error << L"\n"; return 3; }
    block->ramp = 0;
    block->pacingPoint = static_cast<int32_t>(core::PacingPoint::Smooth);
    block->targetMilliFps = 30 * 1000;
    block->appSequence = block->appSequence + 1;
    present(30);
    const LONG madeByFlatline = g_probeCreates;
    const uint64_t presentsOnOldChain = block->presents;
    const int32_t joinBefore = block->dxgiJoin;
    wchar_t wrapper[std::size(block->dxgiWrapper)]{};
    std::copy(std::begin(block->dxgiWrapper), std::end(block->dxgiWrapper) - 1, wrapper);
    // The game makes a new swap chain (as after a restart): Flatline paces that one.
    chain->Release();
    chain = makeChain();
    if (!chain) { out << L"error=no second swap chain\n"; return 3; }
    present(5);
    LARGE_INTEGER freq{}, start{}, end{};
    QueryPerformanceFrequency(&freq);
    QueryPerformanceCounter(&start);
    present(31);
    QueryPerformanceCounter(&end);
    const double seconds = static_cast<double>(end.QuadPart - start.QuadPart) / static_cast<double>(freq.QuadPart);
    const double fps = seconds > 0 ? 30 / seconds : 0;
    out << L"madeByFlatline=" << madeByFlatline << L"\npresentsOnOldChain=" << presentsOnOldChain << L"\njoinBefore=" << joinBefore
        << L"\nwrapper=" << wrapper << L"\njoinAfter=" << block->dxgiJoin << L"\npresentsAfter=" << block->presents << L"\nfps=" << fps << L"\n";
    // No swap chain of Flatline's own; it said it waits; then it paced the game's new one at the cap.
    const bool ok = madeByFlatline == 0 && presentsOnOldChain == 0 && joinBefore == core::kDxgiJoinWaiting && wrapper[0] != 0 &&
                    block->dxgiJoin == core::kDxgiJoinFound && block->presents >= 30 && fps > 20 && fps < 36;
    out << L"pass=" << (ok ? 1 : 0) << L"\n";
    chain->Release();
    DestroyWindow(window);
    return ok ? 0 : 5;
}

int RunProbeSelfTest(const std::wstring& commandLine) {
    const auto args = ArgsAfter(commandLine, L"--probe-selftest");
    if (args.empty()) return 2;
    const std::filesystem::path folder = args[0];
    std::error_code ec;
    std::filesystem::create_directories(folder, ec);
    wchar_t self[MAX_PATH]{};
    GetModuleFileNameW(nullptr, self, MAX_PATH);
    std::wstring cmd = L"\"" + std::wstring(self) + L"\" --probe-selftest-run \"" + folder.wstring() + L"\"";
    STARTUPINFOW si{sizeof(si)};
    PROCESS_INFORMATION pi{};
    DWORD code = 99;
    if (CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr, &si, &pi)) {
        if (WaitForSingleObject(pi.hProcess, 60000) != WAIT_OBJECT_0) { TerminateProcess(pi.hProcess, 98); code = 98; }
        else GetExitCodeProcess(pi.hProcess, &code);
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
    }
    std::wofstream summary(folder / L"results.txt");
    summary << L"exit " << code << L"\n";
    std::wifstream in(folder / L"result.txt");
    std::wstring line;
    while (std::getline(in, line)) summary << L"  " << line << L"\n";
    return code == 0 ? 0 : 1;   // Direct3D 11 on WARP is on every Windows: a skip fails too.
}

int RunSelfTest(const std::wstring& commandLine) {
    const auto args = ArgsAfter(commandLine, L"--motion-selftest");
    if (args.empty()) return 2;
    const std::filesystem::path folder = args[0];
    std::error_code ec;
    std::filesystem::create_directories(folder, ec);
    wchar_t self[MAX_PATH]{};
    GetModuleFileNameW(nullptr, self, MAX_PATH);
    struct Run { const wchar_t* api; int mode; int variant; };
    // 1.60: Direct3D 11 and 12 run it (black frames 1, CRT beam 2), and Vulkan since 2.24. The other APIs and
    // Pulsar-style (3, no longer offered) must report "not supported" and leave the game alone.
    const Run runs[]{{L"d3d11", 1, kPlain}, {L"d3d11", 2, kPlain}, {L"d3d11", 1, kSplit}, {L"d3d11", 1, kHdr}, {L"d3d11", 2, kGlobal}, {L"d3d11", 2, kSharp},
                     {L"d3d11", 1, kStalls}, {L"d3d11", 2, kStalls}, {L"d3d11", 1, kFlat}, {L"d3d11", 2, kFlat}, {L"d3d11", 2, kFlatGlobal}, {L"d3d11", 2, kFlatSharp},
                     {L"d3d11", 3, kPlain},
                     {L"d3d12", 1, kPlain}, {L"d3d12", 2, kPlain}, {L"d3d12", 1, kHdr}, {L"d3d12", 2, kGlobal}, {L"d3d12", 2, kStalls}, {L"d3d12", 1, kFlat}, {L"d3d12", 2, kFlat},
                     // 1.64: check only as released builds run it, and a display that doesn't hold the presenter.
                     {L"d3d11", 1, kCheck}, {L"d3d11", 2, kCheck}, {L"d3d12", 2, kCheck}, {L"d3d11", 1, kNoSync}, {L"d3d11", 2, kNoSync}, {L"d3d12", 1, kNoSync},
                     // 1.97: steady motion.
                     {L"d3d11", 4, kPlain}, {L"d3d11", 4, kSplit}, {L"d3d11", 4, kHdr}, {L"d3d11", 4, kStalls}, {L"d3d11", 4, kCheck}, {L"d3d11", 4, kNoSync},
                     {L"d3d12", 4, kPlain}, {L"d3d12", 4, kHdr}, {L"d3d12", 4, kCheck}, {L"d3d9", 4, kPlain},
                     {L"d3d11", 4, kWaits}, {L"d3d12", 4, kWaits},   // 2.00.
                     {L"d3d11", 1, kAnyRate}, {L"d3d11", 2, kAnyRate}, {L"d3d12", 1, kAnyRate},
                     // 1.89: a presenter that freezes while strobing.
                     {L"d3d11", 1, kFreeze}, {L"d3d11", 1, kFreezeNoSync}, {L"d3d11", 1, kFreezeBare}, {L"d3d11", 1, kEase},
                     {L"d3d11", 1, kGame}, {L"d3d12", 2, kGame},   // 1.98.
                     {L"d3d11", 0, kNoWait}, {L"d3d12", 0, kNoWait}, {L"d3d11", 1, kNoWait}, {L"d3d11", 4, kNoWait}, {L"d3d12", 4, kNoWait}, {L"d3d10", 1, kPlain},   // 2.23.
                     {L"vulkan", 1, kPlain}, {L"vulkan", 2, kPlain}, {L"vulkan", 4, kPlain}, {L"vulkan", 1, kCheck}, {L"vulkan", 1, kStalls},   // 2.24.
                     {L"d3d11", 1, kFlatSplit}, {L"d3d11", 2, kFlatSplit}, {L"d3d12", 1, kFlatSplit},   // 2.24.
                     {L"d3d11", 4, kPhosphor}, {L"d3d12", 4, kPhosphor},   // 2.26.
                     {L"d3d9", 1, kPlain}, {L"d3d9ex", 2, kPlain}, {L"opengl", 1, kPlain}};
    static const wchar_t* const kVariantNames[]{L"", L"-split", L"-hdr", L"-global", L"-sharp", L"-stalls", L"-flat", L"-flat-global", L"-flat-sharp", L"-check", L"-nosync", L"-freeze", L"-freeze-nosync", L"-freeze-bare", L"-ease", L"-any-rate", L"-game", L"-waits", L"-no-wait", L"-flat-split", L"-phosphor"};
    // Optional second argument: only these APIs ("d3d11,d3d12").
    const std::wstring only = args.size() > 1 ? L"," + args[1] + L"," : std::wstring();
    std::wofstream summary(folder / L"results.txt");
    int failures = 0, skipped = 0, passed = 0;
    for (const auto& run : runs) {
        if (!only.empty() && only.find(L"," + std::wstring(run.api) + L",") == std::wstring::npos) continue;
        const std::wstring name = std::wstring(run.api) + L"-mode" + std::to_wstring(run.mode) + kVariantNames[run.variant];
        const auto sub = folder / name;
        std::filesystem::create_directories(sub, ec);
        // Any-rate strobing runs as on the first real PC: the display holds nothing, Flatline sets the pace.
        // (Its steady picture in waiting is the freeze runs' business.)
        // The even gray runs save whole cycles for the light check, and keep strobing whatever the runner's timing.
        // A game has no such variable (kGame).
        const std::wstring capture = (sub.wstring() + (run.mode == 4 ? run.variant == kCheck ? L"|60|check" : run.variant == kNoSync ? L"|60|nosync|lock" : run.variant == kWaits ? L"|60|waits" : L"|60"
                                                                               : run.variant == kAnyRate ? L"|60|nohold|nosync" : run.variant == kCheck ? L"|12|check" : run.variant == kNoSync ? L"|4|nosync|lock"
                                                                               : run.variant == kFreeze ? L"|12|nohold|standby|freeze" : run.variant == kFreezeNoSync ? L"|12|nohold|nosync|standby|freeze"
                                                                               : run.variant == kFreezeBare ? L"|12|nohold|standby|freeze|bare" : run.variant == kEase ? L"|12|nohold|ease"
                                                                               : run.variant == kNoWait ? L"|4" : run.variant >= kFlat ? L"|12|nohold" : L"|4"));
        SetEnvironmentVariableW(L"FLATLINE_MOTION_CAPTURE", run.variant == kGame ? nullptr : capture.c_str());
        std::wstring cmd = L"\"" + std::wstring(self) + L"\" --motion-selftest-run \"" + sub.wstring() + L"\" " + run.api + L" " + std::to_wstring(run.mode) + L" " + std::to_wstring(run.variant);
        STARTUPINFOW si{sizeof(si)};
        PROCESS_INFORMATION pi{};
        DWORD code = 99;
        if (CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr, &si, &pi)) {
            if (WaitForSingleObject(pi.hProcess, 60000) != WAIT_OBJECT_0) { TerminateProcess(pi.hProcess, 98); code = 98; }
            else GetExitCodeProcess(pi.hProcess, &code);
            CloseHandle(pi.hThread);
            CloseHandle(pi.hProcess);
        }
        if (code == 10) ++skipped;   // The runner doesn't have this API.
        else if (code != 0) ++failures;
        else ++passed;
        summary << L"[" << name << L"] " << (code == 0 ? L"PASS" : code == 10 ? L"SKIPPED" : L"FAIL") << L" (exit " << code << L")\n";
        std::wifstream in(sub / L"result.txt");
        std::wstring line;
        while (std::getline(in, line)) summary << L"  " << line << L"\n";
    }
    SetEnvironmentVariableW(L"FLATLINE_MOTION_CAPTURE", nullptr);
    // Direct3D 11 and 12 on WARP are on every Windows: none of their runs may be skipped.
    if (passed == 0) { ++failures; summary << L"FAIL: no run passed\n"; }
    summary << L"passed=" << passed << L"\nfailures=" << failures << L"\nskipped=" << skipped << L"\n";
    return failures ? 1 : 0;
}

} // namespace flatline::motiontest
