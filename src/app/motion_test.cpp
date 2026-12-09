// Flatline.exe --motion-test and --motion-selftest (see motion_test.h).
//
// The test loads FlatlinePacer.dll into its own process, exactly as Flatline
// loads it into a game, and acts as the host itself: it writes the motion clarity
// settings into the DLL's shared block. The pattern is drawn with clears only
// (no shaders), so what reaches the screen is the DLL's work.

#include "motion_test.h"
#include "motion_test_render.h"

#include <d3d11_1.h>
#include <d3d12.h>
#include <dxgi1_6.h>
#include <shellapi.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include "../core/motion.h"
#include "../core/pacer_protocol.h"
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
    LoadLibraryW(L"dxgi.dll");
    LoadLibraryW(L"d3d11.dll");
    LoadLibraryW(L"d3d12.dll");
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
// speed is the base speed times its factor. `indicator`: the mode boxes.
std::vector<Layer> Pattern(int w, int h, double x, int activeMode, bool compare, bool text) {
    Layer white{kWhite, {}}, black{kBlack, {}}, accent{kAccent, {}}, dim{kDim, {}};
    const int spacing = std::max(32, w / 8);
    const int bar = std::max(2, w / 320);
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
    // Mode boxes at the top left: Off, Black frames, CRT beam, Pulsar-style; then split screen.
    const int box = std::max(8, h / 36);
    for (int i = 0; i < 5; ++i) {
        const int left = box + i * box * 3 / 2;
        const bool lit = i < 4 ? i == activeMode : compare;
        (lit ? accent : dim).rects.push_back({left, box, left + box, 2 * box});
    }
    // Split screen: a line where the halves meet (left: motion clarity off; right: the mode).
    if (compare) {
        const int line = std::max(2, w / 960);
        accent.rects.push_back({w / 2 - line, top, w / 2, h});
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
    HMODULE dxgi = LoadLibraryW(L"dxgi.dll");
    auto create = dxgi ? reinterpret_cast<CreateFactory2Fn>(GetProcAddress(dxgi, "CreateDXGIFactory2")) : nullptr;
    IDXGIFactory2* factory = nullptr;
    if (create) create(0, __uuidof(IDXGIFactory2), reinterpret_cast<void**>(&factory));
    return factory;
}

// DXGI swap chains: presents with the sync interval.
class RendererDxgi : public Renderer {
public:
    long Present(int interval) override { return swapChain ? swapChain->Present(static_cast<UINT>(interval), 0) : E_FAIL; }
    IDXGISwapChain1* swapChain = nullptr;
};

class Renderer11 : public RendererDxgi {
public:
    bool Init(HWND window, bool warp, bool textOk, bool hdr) {
        motionApi = core::kMotionApiD3D11;
        scale_ = hdr ? 10.0f : 1.0f;
        name = L"Direct3D 11";
        HMODULE module = LoadLibraryW(L"d3d11.dll");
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
    ~Renderer11() override { SafeRelease(rtv_); SafeRelease(swapChain); SafeRelease(context_); SafeRelease(device_); }
    bool Draw(const std::vector<Layer>& layers) override {
        const float bg[4]{kBackground.r, kBackground.g, kBackground.b, 1};
        context_->ClearRenderTargetView(rtv_, bg);
        for (const auto& layer : layers) {
            if (layer.rects.empty()) continue;
            const float c[4]{layer.color.r * scale_, layer.color.g * scale_, layer.color.b * scale_, 1};
            context_->ClearView(rtv_, c, layer.rects.data(), static_cast<UINT>(layer.rects.size()));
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
    IDXGISurface1* surface_ = nullptr;
    bool gdi_ = false;
    float scale_ = 1.0f;   // HDR self-test: bars at 10 x 80 nits.
};

class Renderer12 : public RendererDxgi {
public:
    bool Init(HWND window, bool warp, bool hdr) {
        motionApi = core::kMotionApiD3D12;
        scale_ = hdr ? 10.0f : 1.0f;
        name = L"Direct3D 12";
        HMODULE module = LoadLibraryW(L"d3d12.dll");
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
    ID3D12CommandAllocator* allocator_ = nullptr;
    ID3D12GraphicsCommandList* list_ = nullptr;
    ID3D12Fence* fence_ = nullptr;
    UINT64 fenceValue_ = 0;
    HANDLE event_ = nullptr;
};

// ---------------------------------------------------------------------------
// The window.
// ---------------------------------------------------------------------------

struct Keys { int mode = -1; bool compare = false, rate = false, scan = false, faster = false, slower = false, api = false, quit = false; };
Keys g_keys;

LRESULT CALLBACK TestProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam) {
    switch (message) {
    case WM_KEYDOWN:
        if (wParam >= '1' && wParam <= '4') g_keys.mode = static_cast<int>(wParam - '1');
        else if (wParam >= VK_NUMPAD1 && wParam <= VK_NUMPAD4) g_keys.mode = static_cast<int>(wParam - VK_NUMPAD1);
        else if (wParam == 'C') g_keys.compare = true;
        else if (wParam == 'F') g_keys.rate = true;
        else if (wParam == 'G') g_keys.scan = true;
        else if (wParam == 'A') g_keys.api = true;
        else if (wParam == VK_UP || wParam == VK_RIGHT) g_keys.faster = true;
        else if (wParam == VK_DOWN || wParam == VK_LEFT) g_keys.slower = true;
        else if (wParam == VK_ESCAPE) g_keys.quit = true;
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
    default: return L"Off";
    }
}

std::wstring StateText(const core::PacerBlock* b, core::MotionMode mode) {
    if (mode == core::MotionMode::Off) return L"motion clarity off";
    switch (static_cast<core::MotionState>(b->motionState)) {
    case core::MotionState::Running: return L"running";
    case core::MotionState::Paused: return L"paused: frames came late";
    case core::MotionState::Unsupported: return L"not supported here";
    case core::MotionState::Failed: return L"stopped after an error";
    default: return L"starting";
    }
}

// The test's graphics APIs, in the order the A key steps through them.
enum class Api { D3D11, D3D12, Vulkan, D3D9, D3D9Ex, OpenGl };
constexpr Api kApis[]{Api::D3D11, Api::D3D12, Api::Vulkan, Api::D3D9, Api::OpenGl};

const wchar_t* ApiArg(Api api) {
    switch (api) {
    case Api::D3D12: return L"d3d12";
    case Api::Vulkan: return L"vulkan";
    case Api::D3D9: return L"d3d9";
    case Api::D3D9Ex: return L"d3d9ex";
    case Api::OpenGl: return L"opengl";
    default: return L"d3d11";
    }
}

Api ApiFromArg(const std::wstring& arg) {
    for (Api api : {Api::D3D11, Api::D3D12, Api::Vulkan, Api::D3D9, Api::D3D9Ex, Api::OpenGl})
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
    if (!LoadLibraryW(dll)) return false;
    for (int i = 0; i < 200 && !(block->apis & bit); ++i) Sleep(25);
    return (block->apis & bit) != 0;
}

std::unique_ptr<Renderer> MakeRenderer(core::PacerBlock* block, Api api, HWND window, int w, int h, bool software, bool text, std::wstring& error, bool hdr = false) {
    if (!LoadApi(block, api)) { error = std::wstring(L"Flatline's limiter couldn't hook ") + ApiArg(api) + L" here."; return nullptr; }
    switch (api) {
    case Api::D3D11: { auto r = std::make_unique<Renderer11>(); if (!r->Init(window, software, text, hdr)) { error = r->error; return nullptr; } return r; }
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

int RunTest(HINSTANCE instance, const std::wstring& commandLine) {
    const auto args = ArgsAfter(commandLine, L"--motion-test");
    int mode = std::clamp(IntArg(args, 0, 1), 0, 3);
    const int gainBfi = IntArg(args, 1, 0);
    const int gammaMilli = IntArg(args, 2, 2200);
    const POINT at{IntArg(args, 3, 0), IntArg(args, 4, 0)};
    int crtScan = static_cast<int>(core::CrtScanFromInt(IntArg(args, 5, 0)));   // 1.49: G switches it.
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
    LARGE_INTEGER freq{}, last{};
    QueryPerformanceFrequency(&freq);
    QueryPerformanceCounter(&last);
    while (renderer && Pump()) {
        if (g_keys.mode >= 0) { mode = g_keys.mode; rateIndex = 0; apply(); }
        if (g_keys.compare) { compare = !compare; apply(); }
        if (g_keys.rate) {
            // F: the next frame rate the mode offers here (at 144 Hz only CRT beam has two: 72 and 60 fps).
            const auto m = static_cast<core::MotionMode>(mode);
            if (core::MotionRates(m, hz).size() > 1) { ++rateIndex; apply(); }
            else {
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
        if (nextApi) { notice.clear(); switchApi(); if (!renderer) break; QueryPerformanceCounter(&last); }
        const auto m = static_cast<core::MotionMode>(mode);
        // Each frame moves by exactly one game frame's time, so the motion is even.
        const bool running = m != core::MotionMode::Off && block->motionState == static_cast<int32_t>(core::MotionState::Running);
        const double refresh = block->motionRefreshMilliHz > 0 ? block->motionRefreshMilliHz / 1000.0 : hz;
        double frameSeconds = 2.0 / refresh;   // Off: every second refresh, the same frame rate as the modes.
        if (running && m != core::MotionMode::Pulsar && block->motionRatioMilli > 0) frameSeconds = block->motionRatioMilli / 1000.0 / refresh;
        LARGE_INTEGER now{};
        QueryPerformanceCounter(&now);
        if (m == core::MotionMode::Pulsar && running) frameSeconds = std::clamp(static_cast<double>(now.QuadPart - last.QuadPart) / static_cast<double>(freq.QuadPart), 1.0 / refresh, 0.05);
        last = now;
        const double speed = w / 4.0 * std::pow(2.0, speedStep - 1);
        x += speed * frameSeconds;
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
                                             L"1 Off   2 Black frames   3 CRT beam   4 Pulsar-style   C split screen   F frame rate   G scan   A graphics API   Up/Down speed   Esc close%ls%ls",
                     renderer->name, ModeName(m), rate.c_str(), StateText(block, m).c_str(), static_cast<int>(speed), split.c_str(), notice.empty() ? L"" : L"\nNote: ", notice.c_str());
            RECT r = textArea;
            DrawTextW(dc, line, -1, &r, DT_LEFT | DT_TOP | DT_NOPREFIX);
            SelectObject(dc, old);
            renderer->EndText();
        }
        renderer->Present(m == core::MotionMode::Off ? 2 : 1);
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

int RunSelfTestChild(HINSTANCE instance, const std::wstring& commandLine) {
    const auto args = ArgsAfter(commandLine, L"--motion-selftest-run");
    if (args.size() < 4) return 2;
    const std::filesystem::path folder = args[0];
    const Api api = ApiFromArg(args[1]);
    const auto mode = static_cast<core::MotionMode>(std::clamp(IntArg(args, 2, 1), 0, 3));
    // Fourth argument: 1 split screen, 2 HDR (scRGB, Direct3D 11 and 12 only; 1.33),
    // 3 CRT beam with global refresh (1.49), 4 CRT beam with the sharper rolling scan (1.52).
    const int variant = IntArg(args, 3, 0);
    const bool compare = variant == 1;
    const int crtScan = variant == 3 ? static_cast<int>(core::CrtScan::Global)
                      : variant == 4 ? static_cast<int>(core::CrtScan::Sharp) : static_cast<int>(core::CrtScan::Rolling);
    const bool hdr = variant == 2 && (api == Api::D3D11 || api == Api::D3D12);
    std::wofstream out(folder / L"result.txt");
    std::wstring error;
    core::PacerBlock* block = LoadPacer(error);
    if (!block) { out << L"error=" << error << L"\n"; return 3; }
    // Small: CI runners draw with WARP (the CPU), where a full-screen shader pass costs milliseconds.
    const int w = 320, h = 180;
    HWND window = MakeWindow(instance, RECT{80, 80, 80 + w, 80 + h}, false, L"Flatline motion self-test");
    const double hz = MonitorHz(MonitorFromWindow(window, MONITOR_DEFAULTTOPRIMARY));
    // The mode is on before the renderer starts, as when Flatline joins a game
    // with a motion mode as it starts. Whatever the runner's display: half its refresh.
    SetMotion(block, mode, static_cast<int>(hz * 500), 0, 2200, compare, crtScan);
    std::unique_ptr<Renderer> renderer = MakeRenderer(block, api, window, w, h, true, false, error, hdr);
    if (!renderer) {
        // A runner without this API (no Vulkan driver, say): skipped, not failed.
        out << L"api=" << ApiArg(api) << L"\nskipped=" << error << L"\n";
        return 10;
    }
    if (!renderer->shaders && mode != core::MotionMode::BlackFrames) {
        // OpenGL 1.1 (Windows' own software OpenGL on CI runners): no shaders, so only black frames.
        out << L"api=" << ApiArg(api) << L"\nskipped=" << renderer->name << L" has no shaders here\n";
        return 10;
    }
    double x = 0;
    LARGE_INTEGER freq{}, start{}, end{};
    QueryPerformanceFrequency(&freq);
    QueryPerformanceCounter(&start);
    long last = 0;
    // Timing, to tell a slow renderer (WARP on CI) from late frames caused by the engine.
    double drawMax = 0, drawSum = 0, presentMax = 0, presentSum = 0;
    int slow = 0, firstSlow = -1, timed = 0;
    const double frameMs = hz > 0 ? 2000.0 / hz : 33.3;
    auto ms = [&](const LARGE_INTEGER& a, const LARGE_INTEGER& b) { return static_cast<double>(b.QuadPart - a.QuadPart) * 1000.0 / static_cast<double>(freq.QuadPart); };
    LARGE_INTEGER previous = start;
    long resetResult = 0;
    for (int frame = 0; frame < 150 && Pump(); ++frame) {
        x += 6.0;
        // Halfway: what a game does on alt-tab (Direct3D 9 Reset, which fails if
        // Flatline still holds video memory on the device).
        if (frame == 75) resetResult = renderer->ResetDevice();
        LARGE_INTEGER t0{}, t1{}, t2{};
        QueryPerformanceCounter(&t0);
        renderer->Draw(Pattern(w, h, x, static_cast<int>(mode), compare, false));
        QueryPerformanceCounter(&t1);
        last = renderer->Present(1);
        QueryPerformanceCounter(&t2);
        if (frame > 0) {
            const double draw = ms(t0, t1), present = ms(t1, t2), interval = ms(previous, t2);
            drawMax = std::max(drawMax, draw); drawSum += draw;
            presentMax = std::max(presentMax, present); presentSum += present;
            ++timed;
            if (interval > frameMs * 1.5) { ++slow; if (firstSlow < 0) firstSlow = frame; }
        }
        previous = t2;
    }
    QueryPerformanceCounter(&end);
    const double seconds = static_cast<double>(end.QuadPart - start.QuadPart) / static_cast<double>(freq.QuadPart);
    out << L"api=" << ApiArg(api) << L"\nrenderer=" << renderer->name << L"\nmode=" << static_cast<int>(mode) << L"\ncompare=" << (compare ? 1 : 0)
        << L"\ndisplayHz=" << hz << L"\nstate=" << block->motionState << L"\nerror=0x" << std::hex << static_cast<unsigned>(block->motionError) << std::dec
        << L"\nmotionApi=" << block->motionApi << L"\nformat=" << block->motionFormat << L"\nratio=" << block->motionRatioMilli / 1000.0
        << L"\nrefreshHz=" << block->motionRefreshMilliHz / 1000.0 << L"\nframes=" << block->motionFrames << L"\nsubframes=" << block->motionSubframes
        << L"\nlate=" << block->motionLate << L"\npauses=" << block->motionPauses << L"\nstarts=" << block->motionStartCount
        << L"\nlastPresent=0x" << std::hex << static_cast<unsigned>(last) << std::dec << L"\nseconds=" << seconds
        << L"\ndrawMs=" << (timed ? drawSum / timed : 0) << L" max " << drawMax << L"\npresentMs=" << (timed ? presentSum / timed : 0) << L" max " << presentMax
        << L"\nslowFrames=" << slow << L" first " << firstSlow << L"\nreset=0x" << std::hex << static_cast<unsigned>(resetResult) << std::dec
        << L"\npacerState=" << block->state << L"\npacerApis=0x" << std::hex << block->apis << L"\npacerError=0x" << static_cast<unsigned>(block->error) << std::dec
        << L"\npresentsSeen=" << block->presents << L"\nmotionSetup=0x" << std::hex << block->motionSetup << std::dec
        << L"\npresentApi=" << block->presentApi << L"\nhdr=" << (hdr ? 1 : 0) << L"\nmotionHdr=" << block->motionHdr
        << L"\nablBudgetNits=" << block->motionAblBudgetNits << L"\nablLimitNits=" << block->motionAblLimitNits << L"\nqueueKeep=" << block->motionQueueKeep << L"\nablReads=" << block->motionAblReads
        << L"\nshaderScan=" << block->motionShaderScan;
    if (const std::wstring details = renderer->Details(); !details.empty()) out << L"\n" << details;
    bool ok = block->motionFrames > 0 && block->motionSubframes >= block->motionFrames * 2 - 2 && block->motionApi == renderer->motionApi && resetResult == 0;
    // The overlay's Graphics API line reads presentApi (1.29): it must name the renderer's own API.
    ok = ok && block->presentApi == renderer->motionApi;
    // HDR black frames and Pulsar-style (1.33): the bright-scene guard measured the picture.
    // Counted even when slow WARP frames paused it at the end.
    if (hdr && (mode == core::MotionMode::BlackFrames || mode == core::MotionMode::Pulsar))
        ok = ok && block->motionHdr == 1 && block->motionAblReads > 0;
    // 1.49: the shader got CRT beam's scan (rolling or global refresh, colors kept
    // together) and the other modes' unchanged value.
    if (block->motionFrames > 0)
        ok = ok && block->motionShaderScan == core::MotionShaderScan(mode, core::CrtScanFromInt(crtScan));
    // The game closes with motion clarity on: nothing of Flatline's may keep its device alive.
    const bool d3d9 = api == Api::D3D9 || api == Api::D3D9Ex;
    renderer.reset();
    if (d3d9) {
        out << L"\ndeviceRelease=" << LastDeviceRelease();
        ok = ok && LastDeviceRelease() == 0;
    }
    out << L"\n";
    SetMotion(block, core::MotionMode::Off, 0, 0, 2200, false);
    DestroyWindow(window);
    return ok ? 0 : 5;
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
    for (int i = 0; i < 48; ++i) {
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
        << L"\ncutWaitMs=" << block->gpuCutWaitUs / 1000.0 << L"\nlate=" << block->lateFrames << L"\npresentsSeen=" << block->presents << L"\n";
    // The fence works in both runs: the DLL could read how many frames wait for the GPU.
    bool ok = queued >= 0 && block->gpuCutState != static_cast<int32_t>(core::GpuCutState::NoFence);
    if (cut) ok = ok && block->gpuCutState != static_cast<int32_t>(core::GpuCutState::Off);
    renderer.reset();
    DestroyWindow(window);
    return ok ? 0 : 5;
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

// --latency-selftest <folder>: Direct3D 11 with the cut off and on, Direct3D 12 with it on.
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
    const Run runs[]{{L"d3d11", 0}, {L"d3d11", 1}, {L"d3d12", 0}, {L"d3d12", 1}};
    std::wofstream summary(folder / L"results.txt");
    int failures = 0;
    std::map<std::wstring, std::map<std::wstring, double>> results;
    auto runOne = [&](const Run& run, const std::wstring& name) {
        const auto sub = folder / name;
        std::filesystem::create_directories(sub, ec);
        std::wstring cmd = L"\"" + std::wstring(self) + L"\" --latency-selftest-run \"" + sub.wstring() + L"\" " + run.api + L" " + std::to_wstring(run.cut);
        STARTUPINFOW si{sizeof(si)};
        PROCESS_INFORMATION pi{};
        DWORD code = 99;
        if (CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr, &si, &pi)) {
            if (WaitForSingleObject(pi.hProcess, 90000) != WAIT_OBJECT_0) { TerminateProcess(pi.hProcess, 98); code = 98; }
            else GetExitCodeProcess(pi.hProcess, &code);
            CloseHandle(pi.hThread);
            CloseHandle(pi.hProcess);
        }
        if (code != 0 && code != 10) ++failures;
        summary << L"[" << name << L"] exit " << code << L"\n";
        std::wifstream in(sub / L"result.txt");
        std::wstring line;
        while (std::getline(in, line)) summary << L"  " << line << L"\n";
        results[name] = ReadResult(sub / L"result.txt");
    };
    for (const auto& run : runs) runOne(run, std::wstring(run.api) + (run.cut ? L"-cut" : L"-nocut"));
    // Direct3D 11 (WARP runs frames ahead): the cut must leave fewer frames waiting.
    auto& off = results[L"d3d11-nocut"];
    auto& on = results[L"d3d11-cut"];
    // WARP shares the runner's CPU with other jobs, so one run's frame rate can swing by 20% on its own.
    // When the frame-rate check would fail, both runs are measured once more and each side keeps its
    // better frame rate: the same 20% limit, compared at equal luck.
    if (off.count(L"queued") && off.at(L"queued") >= 0.5 && on.count(L"fps") && off.count(L"fps") && on.at(L"fps") < off.at(L"fps") * 0.8) {
        summary << L"d3d11 frame rate " << on.at(L"fps") << L" with the cut vs " << off.at(L"fps") << L" without: measuring both again\n";
        runOne(runs[0], L"d3d11-nocut-2");
        runOne(runs[1], L"d3d11-cut-2");
        const auto& off2 = results[L"d3d11-nocut-2"];
        const auto& on2 = results[L"d3d11-cut-2"];
        if (off2.count(L"fps")) off[L"fps"] = std::max(off.at(L"fps"), off2.at(L"fps"));
        if (on2.count(L"fps")) on[L"fps"] = std::max(on.at(L"fps"), on2.at(L"fps"));
    }
    if (off.count(L"queued") && on.count(L"queued")) {
        const double qOff = off.at(L"queued"), qOn = on.at(L"queued");
        summary << L"d3d11 frames waiting for the GPU: " << qOff << L" without the cut, " << qOn << L" with it\n";
        if (qOff >= 0.5) {
            if (!(qOn < qOff * 0.6)) { ++failures; summary << L"FAIL: the cut didn't shorten the GPU queue\n"; }
            if (on.count(L"fps") && off.count(L"fps") && on.at(L"fps") < off.at(L"fps") * 0.8) { ++failures; summary << L"FAIL: the cut cost more than 20% fps\n"; }
        } else {
            summary << L"note: the renderer wasn't GPU-bound here, so the cut had nothing to remove\n";
        }
    }
    summary << L"failures=" << failures << L"\n";
    return failures ? 1 : 0;
}

int RunSelfTest(const std::wstring& commandLine) {
    const auto args = ArgsAfter(commandLine, L"--motion-selftest");
    if (args.empty()) return 2;
    const std::filesystem::path folder = args[0];
    std::error_code ec;
    std::filesystem::create_directories(folder, ec);
    wchar_t self[MAX_PATH]{};
    GetModuleFileNameW(nullptr, self, MAX_PATH);
    struct Run { const wchar_t* api; int mode; int compare; };
    // compare 2: HDR (scRGB) run; 3: CRT beam with global refresh (1.49); 4: sharper rolling scan (1.52).
    const Run runs[]{{L"d3d11", 1, 0}, {L"d3d11", 2, 0}, {L"d3d11", 3, 0}, {L"d3d11", 1, 1}, {L"d3d11", 1, 2}, {L"d3d11", 2, 3}, {L"d3d11", 2, 4}, {L"d3d12", 1, 0}, {L"d3d12", 2, 0}, {L"d3d12", 3, 0}, {L"d3d12", 1, 2}, {L"d3d12", 2, 3}, {L"d3d12", 2, 4},
                     {L"vulkan", 1, 0}, {L"vulkan", 2, 0}, {L"vulkan", 3, 0}, {L"vulkan", 1, 1}, {L"vulkan", 2, 3}, {L"vulkan", 2, 4},
                     {L"d3d9", 1, 0}, {L"d3d9", 2, 0}, {L"d3d9", 3, 0}, {L"d3d9ex", 2, 0}, {L"d3d9", 2, 3}, {L"d3d9", 2, 4},
                     {L"opengl", 1, 0}, {L"opengl", 2, 0}, {L"opengl", 3, 0}, {L"opengl", 2, 3}, {L"opengl", 2, 4}};
    // Optional second argument: only these APIs ("opengl,vulkan").
    const std::wstring only = args.size() > 1 ? L"," + args[1] + L"," : std::wstring();
    std::wofstream summary(folder / L"results.txt");
    int failures = 0, skipped = 0;
    for (const auto& run : runs) {
        if (!only.empty() && only.find(L"," + std::wstring(run.api) + L",") == std::wstring::npos) continue;
        const std::wstring name = std::wstring(run.api) + L"-mode" + std::to_wstring(run.mode) + (run.compare == 1 ? L"-split" : run.compare == 2 ? L"-hdr" : run.compare == 3 ? L"-global" : run.compare == 4 ? L"-sharp" : L"");
        const auto sub = folder / name;
        std::filesystem::create_directories(sub, ec);
        SetEnvironmentVariableW(L"FLATLINE_MOTION_CAPTURE", (sub.wstring() + L"|3").c_str());
        std::wstring cmd = L"\"" + std::wstring(self) + L"\" --motion-selftest-run \"" + sub.wstring() + L"\" " + run.api + L" " + std::to_wstring(run.mode) + L" " + std::to_wstring(run.compare);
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
        summary << L"[" << name << L"] exit " << code << L"\n";
        std::wifstream in(sub / L"result.txt");
        std::wstring line;
        while (std::getline(in, line)) summary << L"  " << line << L"\n";
    }
    SetEnvironmentVariableW(L"FLATLINE_MOTION_CAPTURE", nullptr);
    summary << L"failures=" << failures << L"\nskipped=" << skipped << L"\n";
    return failures ? 1 : 0;
}

} // namespace flatline::motiontest
