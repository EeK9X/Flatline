#pragma once
// Which Direct3D draws a DXGI swap chain. The device of a Direct3D 10 game also answers for
// ID3D11Device, but ignores much of what is asked of it that way, Flush among it (see the
// tables of ID3D11Device1::CreateDeviceContextState): a fence signaled there never comes.
// A Direct3D 11 device doesn't answer for ID3D10Device, unless the game asked Windows to
// emulate it. So ask here, not with GetDevice(ID3D11Device).

#include <d3d11.h>
#include <dxgi.h>

namespace flatline {

// ID3D10Device's IID, spelled out: d3d10.h can't be included next to every other header (d3d10_1.h order).
constexpr GUID kIidD3D10Device{0x9B7E4C0F, 0x342C, 0x4106, {0xA1, 0x9F, 0x4F, 0x27, 0x04, 0xF6, 0x89, 0xF0}};

// The game's Direct3D 11 device, nullptr when it draws with another API. Referenced.
inline ID3D11Device* Direct3D11Device(IUnknown* device) {
    IUnknown* d3d10 = nullptr;
    if (SUCCEEDED(device->QueryInterface(kIidD3D10Device, reinterpret_cast<void**>(&d3d10))) && d3d10) {
        d3d10->Release();
        return nullptr;
    }
    ID3D11Device* d3d11 = nullptr;
    return SUCCEEDED(device->QueryInterface(__uuidof(ID3D11Device), reinterpret_cast<void**>(&d3d11))) ? d3d11 : nullptr;
}

inline ID3D11Device* Direct3D11Device(IDXGISwapChain* swapChain) {
    IUnknown* device = nullptr;
    if (FAILED(swapChain->GetDevice(__uuidof(IUnknown), reinterpret_cast<void**>(&device))) || !device) return nullptr;
    ID3D11Device* d3d11 = Direct3D11Device(device);
    device->Release();
    return d3d11;
}

} // namespace flatline
