// A small DirectX 11 game for the SDR to HDR test (2.16): it starts as games do, loading DirectX by itself, then makes
// one 8-bit swap chain and never resizes it. Half of its window is mid gray (128), the rest dark gray (64).
#pragma once

#include <windows.h>
#include <d3d11.h>
#include <dxgi1_3.h>

#include <algorithm>
#include <string>

constexpr wchar_t kHdrGameClass[] = L"FlatlineHdrGame";

// `loadMs` before it loads DirectX. Its window's title says what the game sees; it closes itself after two minutes.
inline int RunHdrGame(int loadMs) {
    WNDCLASSW cls{};
    cls.lpfnWndProc = [](HWND window, UINT message, WPARAM w, LPARAM l) -> LRESULT {
        if (message == WM_DESTROY) { PostQuitMessage(0); return 0; }
        return DefWindowProcW(window, message, w, l);
    };
    cls.lpszClassName = kHdrGameClass;
    RegisterClassW(&cls);
    Sleep(static_cast<DWORD>(std::max(0, loadMs)));
    const HMODULE d3d11 = LoadLibraryW(L"d3d11.dll"), dxgi = LoadLibraryW(L"dxgi.dll");
    using CreateFactory = HRESULT(WINAPI*)(REFIID, void**);
    const auto createFactory = dxgi ? reinterpret_cast<CreateFactory>(reinterpret_cast<void*>(GetProcAddress(dxgi, "CreateDXGIFactory1"))) : nullptr;
    const auto createDevice = d3d11 ? reinterpret_cast<PFN_D3D11_CREATE_DEVICE>(reinterpret_cast<void*>(GetProcAddress(d3d11, "D3D11CreateDevice"))) : nullptr;
    if (!createFactory || !createDevice) return 1;
    HWND window = CreateWindowExW(WS_EX_TOPMOST, kHdrGameClass, L"starting", WS_POPUP | WS_VISIBLE, 40, 40, 640, 360, nullptr, nullptr, nullptr, nullptr);
    SetForegroundWindow(window);
    IDXGIFactory2* factory = nullptr;
    ID3D11Device* device = nullptr;
    ID3D11DeviceContext* context = nullptr;
    IDXGISwapChain1* chain = nullptr;
    ID3D11Texture2D* back = nullptr;
    ID3D11RenderTargetView* target = nullptr;
    ID3D11Texture2D* patch = nullptr;
    if (FAILED(createFactory(__uuidof(IDXGIFactory2), reinterpret_cast<void**>(&factory)))) return 2;
    if (FAILED(createDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION, &device, nullptr, &context)) &&
        FAILED(createDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION, &device, nullptr, &context))) return 3;
    DXGI_SWAP_CHAIN_DESC1 desc{};
    desc.Width = 640;
    desc.Height = 360;
    desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    desc.SampleDesc.Count = 1;
    desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    desc.BufferCount = 2;
    desc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
    if (FAILED(factory->CreateSwapChainForHwnd(device, window, &desc, nullptr, nullptr, &chain))) return 4;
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
