#pragma once
// Which Direct3D draws a DXGI swap chain. The device of a Direct3D 10 game also answers for
// ID3D11Device, but ignores most of what is asked of it that way (Windows keeps the interface
// that isn't in use switched off, Flush and OMGetBlendState among it: see the tables of
// ID3D11Device1::CreateDeviceContextState). A fence signaled there never comes. So ask here,
// not with GetDevice(ID3D11Device).

#include <d3d11.h>
#include <dxgi.h>

namespace flatline {

// ID3D10Device's IID, spelled out: d3d10.h can't be included next to every other header (d3d10_1.h order).
constexpr GUID kIidD3D10Device{0x9B7E4C0F, 0x342C, 0x4106, {0xA1, 0x9F, 0x4F, 0x27, 0x04, 0xF6, 0x89, 0xF0}};

// A device that answers for both: a Direct3D 11 context in use fills in the sample mask, one that is off leaves it.
inline bool Direct3D11IsOff(ID3D11Device* device) {
    if (GetEnvironmentVariableW(L"FLATLINE_DIAG_OLD", nullptr, 0)) return false;   // DIAGNOSTIC (not to be merged)
    IUnknown* d3d10 = nullptr;
    if (FAILED(device->QueryInterface(kIidD3D10Device, reinterpret_cast<void**>(&d3d10))) || !d3d10) return false;
    d3d10->Release();
    ID3D11DeviceContext* context = nullptr;
    device->GetImmediateContext(&context);
    if (!context) return false;
    constexpr UINT kUntouched = 0x5A0F1E2D;
    UINT mask = kUntouched;
    ID3D11BlendState* blend = nullptr;
    FLOAT factor[4]{};
    context->OMGetBlendState(&blend, factor, &mask);
    if (blend) blend->Release();
    context->Release();
    return mask == kUntouched;
}

// The Direct3D 11 device behind `source` (a device), nullptr when the game draws with another API. Referenced.
inline ID3D11Device* Direct3D11Device(IUnknown* source) {
    ID3D11Device* device = nullptr;
    if (!source || FAILED(source->QueryInterface(__uuidof(ID3D11Device), reinterpret_cast<void**>(&device))) || !device) return nullptr;
    if (!Direct3D11IsOff(device)) return device;
    device->Release();
    return nullptr;
}

inline ID3D11Device* Direct3D11Device(IDXGISwapChain* swapChain) {
    IUnknown* source = nullptr;
    if (FAILED(swapChain->GetDevice(__uuidof(ID3D11Device), reinterpret_cast<void**>(&source))) || !source) return nullptr;
    ID3D11Device* device = Direct3D11Device(source);
    source->Release();
    return device;
}

} // namespace flatline
