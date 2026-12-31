// A small DirectX 11 game for the SDR to HDR test (2.16): it starts as games do, loading DirectX by itself, then makes
// one 8-bit swap chain and never resizes it. Half of its window is mid gray (128), the rest dark gray (64).
#pragma once

#include <windows.h>
#include <d3d9.h>
#include <d3d10_1.h>
#include <d3d11.h>
#include <d3d12.h>
#include <dxgi1_4.h>

#include <algorithm>
#include <string>
#include <utility>

#include "hdr_game_vulkan.h"

constexpr wchar_t kHdrGameClass[] = L"FlatlineHdrGame";

// How the game sets up its picture. Fna: as FNA and Unity games do on Direct3D 11 (Marvel Cosmic Invasion is one): a
// device made only to look at the card first, a hidden window, three buffers, and a resize before the first frame.
// OneThread: a device that promises to be used from one thread only.
enum class HdrGameKind { Plain, Fna, Dx12, Vulkan, Dx10, OneThread, Dx9, Dx9Fullscreen, OpenGl };

inline int RunDx12HdrGame(HWND window, IDXGIFactory2* factory) {
    const HMODULE d3d12 = LoadLibraryW(L"d3d12.dll");
    const auto createDevice = d3d12 ? reinterpret_cast<PFN_D3D12_CREATE_DEVICE>(reinterpret_cast<void*>(GetProcAddress(d3d12, "D3D12CreateDevice"))) : nullptr;
    ID3D12Device* device = nullptr;
    if (!createDevice) return 21;
    if (FAILED(createDevice(nullptr, D3D_FEATURE_LEVEL_11_0, __uuidof(ID3D12Device), reinterpret_cast<void**>(&device)))) {
        IDXGIFactory4* four = nullptr;
        IDXGIAdapter* warp = nullptr;
        if (FAILED(factory->QueryInterface(__uuidof(IDXGIFactory4), reinterpret_cast<void**>(&four))) ||
            FAILED(four->EnumWarpAdapter(__uuidof(IDXGIAdapter), reinterpret_cast<void**>(&warp))) ||
            FAILED(createDevice(warp, D3D_FEATURE_LEVEL_11_0, __uuidof(ID3D12Device), reinterpret_cast<void**>(&device)))) return 22;
    }
    ID3D12CommandQueue* queue = nullptr;
    ID3D12DescriptorHeap* heap = nullptr;
    ID3D12CommandAllocator* allocator = nullptr;
    ID3D12GraphicsCommandList* list = nullptr;
    ID3D12Fence* fence = nullptr;
    IDXGISwapChain1* made = nullptr;
    IDXGISwapChain3* chain = nullptr;
    const D3D12_COMMAND_QUEUE_DESC queueDesc{};
    if (FAILED(device->CreateCommandQueue(&queueDesc, __uuidof(ID3D12CommandQueue), reinterpret_cast<void**>(&queue)))) return 23;
    constexpr UINT kBuffers = 3;
    DXGI_SWAP_CHAIN_DESC1 desc{};
    desc.Width = 640;
    desc.Height = 360;
    desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    desc.SampleDesc.Count = 1;
    desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    desc.BufferCount = kBuffers;
    desc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
    if (FAILED(factory->CreateSwapChainForHwnd(queue, window, &desc, nullptr, nullptr, &made)) ||
        FAILED(made->QueryInterface(__uuidof(IDXGISwapChain3), reinterpret_cast<void**>(&chain)))) return 24;
    D3D12_DESCRIPTOR_HEAP_DESC heapDesc{};
    heapDesc.Type = D3D12_DESCRIPTOR_HEAP_TYPE_RTV;
    heapDesc.NumDescriptors = kBuffers;
    if (FAILED(device->CreateDescriptorHeap(&heapDesc, __uuidof(ID3D12DescriptorHeap), reinterpret_cast<void**>(&heap)))) return 25;
    const UINT step = device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_RTV);
    ID3D12Resource* buffers[kBuffers]{};
    const auto view = [&](UINT i) {
        auto handle = heap->GetCPUDescriptorHandleForHeapStart();
        handle.ptr += static_cast<SIZE_T>(i) * step;
        return handle;
    };
    bool typed = true;
    for (UINT i = 0; i < kBuffers; ++i) {
        if (FAILED(chain->GetBuffer(i, __uuidof(ID3D12Resource), reinterpret_cast<void**>(&buffers[i])))) return 26;
        typed = typed && buffers[i]->GetDesc().Format == DXGI_FORMAT_R8G8B8A8_UNORM;
        device->CreateRenderTargetView(buffers[i], nullptr, view(i));
    }
    if (FAILED(device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, __uuidof(ID3D12CommandAllocator), reinterpret_cast<void**>(&allocator))) ||
        FAILED(device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, allocator, nullptr, __uuidof(ID3D12GraphicsCommandList), reinterpret_cast<void**>(&list))) ||
        FAILED(device->CreateFence(0, D3D12_FENCE_FLAG_NONE, __uuidof(ID3D12Fence), reinterpret_cast<void**>(&fence)))) return 27;
    list->Close();
    SetWindowTextW(window, typed ? L"typed" : L"other format");
    UINT64 frame = 0;
    const ULONGLONG start = GetTickCount64();
    MSG message{};
    while (message.message != WM_QUIT && GetTickCount64() - start < 120000) {
        while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE) && message.message != WM_QUIT) DispatchMessageW(&message);
        const UINT i = chain->GetCurrentBackBufferIndex();
        allocator->Reset();
        list->Reset(allocator, nullptr);
        D3D12_RESOURCE_BARRIER barrier{};
        barrier.Transition.pResource = buffers[i];
        barrier.Transition.StateBefore = D3D12_RESOURCE_STATE_PRESENT;
        barrier.Transition.StateAfter = D3D12_RESOURCE_STATE_RENDER_TARGET;
        list->ResourceBarrier(1, &barrier);
        const float half[4]{128 / 255.0f, 128 / 255.0f, 128 / 255.0f, 1}, dark[4]{64 / 255.0f, 64 / 255.0f, 64 / 255.0f, 1};
        const D3D12_RECT right{320, 0, 640, 360};
        list->ClearRenderTargetView(view(i), half, 0, nullptr);
        list->ClearRenderTargetView(view(i), dark, 1, &right);
        std::swap(barrier.Transition.StateBefore, barrier.Transition.StateAfter);
        list->ResourceBarrier(1, &barrier);
        if (FAILED(list->Close())) return 28;
        ID3D12CommandList* lists[]{list};
        queue->ExecuteCommandLists(1, lists);
        if (FAILED(chain->Present(1, 0))) return 29;
        queue->Signal(fence, ++frame);
        while (fence->GetCompletedValue() < frame) Sleep(1);
        Sleep(8);
    }
    return 0;
}

// As games of 2007 do: device and swap chain in one call, the old way of showing frames.
inline int RunDx10HdrGame(HWND window) {
    const HMODULE d3d10 = LoadLibraryW(L"d3d10.dll");
    const auto create = d3d10 ? reinterpret_cast<decltype(&D3D10CreateDeviceAndSwapChain)>(reinterpret_cast<void*>(GetProcAddress(d3d10, "D3D10CreateDeviceAndSwapChain"))) : nullptr;
    if (!create) return 41;
    DXGI_SWAP_CHAIN_DESC desc{};
    desc.BufferDesc.Width = 640;
    desc.BufferDesc.Height = 360;
    desc.BufferDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    desc.SampleDesc.Count = 1;
    desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    desc.BufferCount = 1;
    desc.OutputWindow = window;
    desc.Windowed = TRUE;
    desc.SwapEffect = DXGI_SWAP_EFFECT_DISCARD;
    ID3D10Device* device = nullptr;
    IDXGISwapChain* chain = nullptr;
    if (FAILED(create(nullptr, D3D10_DRIVER_TYPE_HARDWARE, nullptr, 0, D3D10_SDK_VERSION, &desc, &chain, &device)) &&
        FAILED(create(nullptr, D3D10_DRIVER_TYPE_WARP, nullptr, 0, D3D10_SDK_VERSION, &desc, &chain, &device))) return 42;
    ID3D10Texture2D* back = nullptr;
    ID3D10RenderTargetView* target = nullptr;
    ID3D10Texture2D* patch = nullptr;
    // A window change right after the start, with everything let go of first.
    if (FAILED(chain->GetBuffer(0, __uuidof(ID3D10Texture2D), reinterpret_cast<void**>(&back))) || FAILED(device->CreateRenderTargetView(back, nullptr, &target))) return 43;
    device->OMSetRenderTargets(1, &target, nullptr);
    device->OMSetRenderTargets(0, nullptr, nullptr);
    target->Release();
    back->Release();
    if (FAILED(chain->ResizeBuffers(1, 640, 360, DXGI_FORMAT_R8G8B8A8_UNORM, 0))) return 44;
    if (FAILED(chain->GetBuffer(0, __uuidof(ID3D10Texture2D), reinterpret_cast<void**>(&back))) || FAILED(device->CreateRenderTargetView(back, nullptr, &target))) return 45;
    D3D10_TEXTURE2D_DESC tex{};
    back->GetDesc(&tex);
    const bool typed = tex.Format == DXGI_FORMAT_R8G8B8A8_UNORM;
    tex.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    tex.Width = 320;
    tex.BindFlags = D3D10_BIND_SHADER_RESOURCE;
    tex.MiscFlags = 0;
    std::string gray(static_cast<size_t>(tex.Width) * tex.Height * 4, '\x40');
    const D3D10_SUBRESOURCE_DATA data{gray.data(), tex.Width * 4, 0};
    if (FAILED(device->CreateTexture2D(&tex, &data, &patch))) return 46;
    SetWindowTextW(window, typed ? L"typed" : L"other format");
    const ULONGLONG start = GetTickCount64();
    MSG message{};
    while (message.message != WM_QUIT && GetTickCount64() - start < 120000) {
        while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE) && message.message != WM_QUIT) DispatchMessageW(&message);
        const float half[4]{128 / 255.0f, 128 / 255.0f, 128 / 255.0f, 1};
        ID3D10RenderTargetView* bound = nullptr;
        if (typed) device->OMSetRenderTargets(1, &target, nullptr);
        device->OMGetRenderTargets(1, &bound, nullptr);
        if (bound != target) return 47;
        bound->Release();
        device->ClearRenderTargetView(target, half);
        device->CopySubresourceRegion(back, 0, 320, 0, 0, patch, 0, nullptr);
        if (FAILED(chain->Present(1, 0))) return 48;
        Sleep(8);
    }
    return 0;
}

// Shows only a part of its picture after a while. `fullscreen`: takes the display for itself, in the resolution it has.
inline int RunDx9HdrGame(HWND window, bool fullscreen) {
    const HMODULE dll = LoadLibraryW(L"d3d9.dll");
    const auto create = dll ? reinterpret_cast<IDirect3D9*(WINAPI*)(UINT)>(reinterpret_cast<void*>(GetProcAddress(dll, "Direct3DCreate9"))) : nullptr;
    IDirect3D9* d3d = create ? create(D3D_SDK_VERSION) : nullptr;
    if (!d3d) return 51;
    D3DPRESENT_PARAMETERS params{};
    params.Windowed = TRUE;
    params.SwapEffect = D3DSWAPEFFECT_DISCARD;
    params.BackBufferFormat = D3DFMT_X8R8G8B8;
    params.BackBufferWidth = 320;
    params.BackBufferHeight = 180;
    params.hDeviceWindow = window;
    params.PresentationInterval = D3DPRESENT_INTERVAL_ONE;
    if (fullscreen) {
        params.Windowed = FALSE;
        params.BackBufferWidth = static_cast<UINT>(GetSystemMetrics(SM_CXSCREEN));
        params.BackBufferHeight = static_cast<UINT>(GetSystemMetrics(SM_CYSCREEN));
        SetWindowTextW(window, L"typed");
    }
    IDirect3DDevice9* device = nullptr;
    if (FAILED(d3d->CreateDevice(D3DADAPTER_DEFAULT, D3DDEVTYPE_HAL, window, D3DCREATE_SOFTWARE_VERTEXPROCESSING, &params, &device))) return 52;
    const auto frame = [&](LONG width, LONG height, const RECT* shown) {
        device->Clear(0, nullptr, D3DCLEAR_TARGET, D3DCOLOR_XRGB(255, 0, 0), 1, 0);
        const D3DRECT left{0, 0, width / 2, height};
        const D3DRECT right{width / 2, 0, width, height};
        device->Clear(1, &left, D3DCLEAR_TARGET, D3DCOLOR_XRGB(128, 128, 128), 1, 0);
        device->Clear(1, &right, D3DCLEAR_TARGET, D3DCOLOR_XRGB(64, 64, 64), 1, 0);
        return SUCCEEDED(device->Present(shown, nullptr, nullptr, nullptr));
    };
    const ULONGLONG start = GetTickCount64();
    MSG message{};
    bool resized = false;
    while (message.message != WM_QUIT && GetTickCount64() - start < 120000) {
        while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE) && message.message != WM_QUIT) DispatchMessageW(&message);
        const RECT part{0, 0, 640, 360};
        if (!(resized ? frame(part.right, part.bottom, &part) : frame(static_cast<LONG>(params.BackBufferWidth), static_cast<LONG>(params.BackBufferHeight), nullptr)) && !fullscreen) return 53;
        if (!resized && !fullscreen && GetTickCount64() - start > 2000) {   // A new resolution fails while anyone still holds video memory of the old one.
            resized = true;
            params.BackBufferWidth = 800;   // More than the part it shows; the rest is red.
            params.BackBufferHeight = 450;
            params.SwapEffect = D3DSWAPEFFECT_COPY;
            if (FAILED(device->Reset(&params))) return 54;
            SetWindowTextW(window, L"typed");
        }
        Sleep(8);
    }
    return 0;
}

// Through gdi32 and opengl32 by name, so the test program itself doesn't load OpenGL.
inline int RunOpenGlHdrGame(HWND window) {
    const HMODULE dll = LoadLibraryW(L"opengl32.dll");
    if (!dll) return 61;
    const auto get = [&](const char* name) { return reinterpret_cast<void*>(GetProcAddress(dll, name)); };
    const auto createContext = reinterpret_cast<HGLRC(WINAPI*)(HDC)>(get("wglCreateContext"));
    const auto makeCurrent = reinterpret_cast<BOOL(WINAPI*)(HDC, HGLRC)>(get("wglMakeCurrent"));
    const auto clearColor = reinterpret_cast<void(WINAPI*)(float, float, float, float)>(get("glClearColor"));
    const auto clear = reinterpret_cast<void(WINAPI*)(unsigned)>(get("glClear"));
    const auto scissor = reinterpret_cast<void(WINAPI*)(int, int, int, int)>(get("glScissor"));
    const auto enable = reinterpret_cast<void(WINAPI*)(unsigned)>(get("glEnable"));
    const auto disable = reinterpret_cast<void(WINAPI*)(unsigned)>(get("glDisable"));
    const auto getInteger = reinterpret_cast<void(WINAPI*)(unsigned, int*)>(get("glGetIntegerv"));
    const auto pixelStore = reinterpret_cast<void(WINAPI*)(unsigned, int)>(get("glPixelStorei"));
    const HDC dc = GetDC(window);
    PIXELFORMATDESCRIPTOR format{sizeof(format), 1, PFD_DRAW_TO_WINDOW | PFD_SUPPORT_OPENGL | PFD_DOUBLEBUFFER, PFD_TYPE_RGBA, 32};
    if (!SetPixelFormat(dc, ChoosePixelFormat(dc, &format), &format)) return 62;
    const HGLRC context = createContext(dc);
    if (!context || !makeCurrent(dc, context)) return 63;
    if (!reinterpret_cast<PROC(WINAPI*)(LPCSTR)>(get("wglGetProcAddress"))("glBindFramebuffer")) return 30;   // Windows' own OpenGL 1.1: no driver here.
    pixelStore(0x0D05, 2);   // Pack alignment: the game's own state, checked every frame.
    SetWindowTextW(window, L"typed");
    const ULONGLONG start = GetTickCount64();
    MSG message{};
    while (message.message != WM_QUIT && GetTickCount64() - start < 120000) {
        while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE) && message.message != WM_QUIT) DispatchMessageW(&message);
        int alignment = 0;
        getInteger(0x0D05, &alignment);
        if (alignment != 2) return 64;
        disable(0x0C11);
        clearColor(128 / 255.0f, 128 / 255.0f, 128 / 255.0f, 1);
        clear(0x4000);
        enable(0x0C11);
        scissor(320, 0, 320, 360);
        clearColor(64 / 255.0f, 64 / 255.0f, 64 / 255.0f, 1);
        clear(0x4000);
        SwapBuffers(dc);
        Sleep(8);
    }
    return 0;
}

// `loadMs` before it loads DirectX. Its window's title says what the game sees; it closes itself after two minutes.
inline int RunHdrGame(int loadMs, HdrGameKind kind = HdrGameKind::Plain) {
    WNDCLASSW cls{};
    cls.lpfnWndProc = [](HWND window, UINT message, WPARAM w, LPARAM l) -> LRESULT {
        if (message == WM_DESTROY) { PostQuitMessage(0); return 0; }
        return DefWindowProcW(window, message, w, l);
    };
    cls.lpszClassName = kHdrGameClass;
    RegisterClassW(&cls);
    Sleep(static_cast<DWORD>(std::max(0, loadMs)));
    if (kind == HdrGameKind::Vulkan) {
        HWND own = CreateWindowExW(WS_EX_TOPMOST, kHdrGameClass, L"starting", WS_POPUP | WS_VISIBLE, 40, 40, 640, 360, nullptr, nullptr, nullptr, nullptr);
        SetForegroundWindow(own);
        return RunVulkanHdrGame(own);
    }
    if (kind == HdrGameKind::Dx10 || kind == HdrGameKind::Dx9 || kind == HdrGameKind::Dx9Fullscreen || kind == HdrGameKind::OpenGl) {
        HWND own = CreateWindowExW(WS_EX_TOPMOST, kHdrGameClass, L"starting", WS_POPUP | WS_VISIBLE, 40, 40, 640, 360, nullptr, nullptr, nullptr, nullptr);
        SetForegroundWindow(own);
        return kind == HdrGameKind::Dx10 ? RunDx10HdrGame(own) : kind == HdrGameKind::OpenGl ? RunOpenGlHdrGame(own) : RunDx9HdrGame(own, kind == HdrGameKind::Dx9Fullscreen);
    }
    const HMODULE d3d11 = LoadLibraryW(L"d3d11.dll"), dxgi = LoadLibraryW(L"dxgi.dll");
    using CreateFactory = HRESULT(WINAPI*)(REFIID, void**);
    const auto createFactory = dxgi ? reinterpret_cast<CreateFactory>(reinterpret_cast<void*>(GetProcAddress(dxgi, "CreateDXGIFactory1"))) : nullptr;
    const auto createDevice = d3d11 ? reinterpret_cast<PFN_D3D11_CREATE_DEVICE>(reinterpret_cast<void*>(GetProcAddress(d3d11, "D3D11CreateDevice"))) : nullptr;
    if (!createFactory || !createDevice) return 1;
    HWND window = CreateWindowExW(WS_EX_TOPMOST, kHdrGameClass, L"starting", WS_POPUP | (kind == HdrGameKind::Fna ? 0 : WS_VISIBLE), 40, 40, 640, 360, nullptr, nullptr, nullptr, nullptr);
    SetForegroundWindow(window);
    IDXGIFactory2* factory = nullptr;
    ID3D11Device* device = nullptr;
    ID3D11DeviceContext* context = nullptr;
    IDXGISwapChain1* chain = nullptr;
    ID3D11Texture2D* back = nullptr;
    ID3D11RenderTargetView* target = nullptr;
    ID3D11Texture2D* patch = nullptr;
    if (FAILED(createFactory(__uuidof(IDXGIFactory2), reinterpret_cast<void**>(&factory)))) return 2;
    if (kind == HdrGameKind::Dx12) return RunDx12HdrGame(window, factory);
    if (kind == HdrGameKind::Fna) {
        ID3D11Device* look = nullptr;
        if (SUCCEEDED(createDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION, &look, nullptr, nullptr))) look->Release();
    }
    const UINT flags = kind == HdrGameKind::OneThread ? D3D11_CREATE_DEVICE_SINGLETHREADED : 0;
    if (FAILED(createDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, flags, nullptr, 0, D3D11_SDK_VERSION, &device, nullptr, &context)) &&
        FAILED(createDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, flags, nullptr, 0, D3D11_SDK_VERSION, &device, nullptr, &context))) return 3;
    DXGI_SWAP_CHAIN_DESC1 desc{};
    desc.Width = 640;
    desc.Height = 360;
    desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    desc.SampleDesc.Count = 1;
    desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    desc.BufferCount = kind == HdrGameKind::Fna ? 3 : 2;
    desc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
    if (FAILED(factory->CreateSwapChainForHwnd(device, window, &desc, nullptr, nullptr, &chain))) return 4;
    if (kind == HdrGameKind::Fna) {
        if (FAILED(chain->ResizeBuffers(3, 640, 360, DXGI_FORMAT_UNKNOWN, 0))) return 9;
        ShowWindow(window, SW_SHOW);
        SetForegroundWindow(window);
    }
    if (FAILED(chain->GetBuffer(0, __uuidof(ID3D11Texture2D), reinterpret_cast<void**>(&back)))) return 5;
    if (FAILED(device->CreateRenderTargetView(back, nullptr, &target))) return 6;
    // The rest is copied in, as games that draw into a texture of their own do.
    D3D11_TEXTURE2D_DESC tex{};
    back->GetDesc(&tex);
    const bool typed = tex.Format == DXGI_FORMAT_R8G8B8A8_UNORM;   // What the game asked for, converted or not.
    tex.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    tex.Width = 320;
    tex.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    tex.MiscFlags = 0;
    std::string gray(static_cast<size_t>(tex.Width) * tex.Height * 4, '\x40');
    const D3D11_SUBRESOURCE_DATA data{gray.data(), tex.Width * 4, 0};
    if (FAILED(device->CreateTexture2D(&tex, &data, &patch))) return 7;
    SetWindowTextW(window, typed ? L"typed" : L"other format");
    const ULONGLONG start = GetTickCount64();
    MSG message{};
    while (message.message != WM_QUIT && GetTickCount64() - start < 120000) {
        while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE) && message.message != WM_QUIT) DispatchMessageW(&message);
        const float half[4]{128 / 255.0f, 128 / 255.0f, 128 / 255.0f, 1};
        context->OMSetRenderTargets(1, &target, nullptr);
        context->ClearRenderTargetView(target, half);
        context->CopySubresourceRegion(back, 0, 320, 0, 0, patch, 0, nullptr);
        if (FAILED(chain->Present(1, 0))) return 8;
        Sleep(8);
    }
    return 0;
}
