#pragma once
// Which Direct3D draws a DXGI swap chain. The device of a Direct3D 10 game also answers for
// ID3D11Device, but ignores much of what is asked of it that way, Flush among it (see the
// tables of ID3D11Device1::CreateDeviceContextState): a fence signaled there never comes.
// A Direct3D 11 device doesn't answer for ID3D10Device, unless the game asked Windows to
// emulate it, or a CreateDeviceContextState on it (HDR fixes and SDR to HDR make one) loaded
// that part. So ask here, not with GetDevice(ID3D11Device): a device seen before that is
// marked, and stays Direct3D 11 (2.16: Steady motion didn't run together with SDR to HDR).

#include <d3d11_1.h>
#include <dxgi.h>

namespace flatline {

// ID3D10Device's IID, spelled out: d3d10.h can't be included next to every other header (d3d10_1.h order).
constexpr GUID kIidD3D10Device{0x9B7E4C0F, 0x342C, 0x4106, {0xA1, 0x9F, 0x4F, 0x27, 0x04, 0xF6, 0x89, 0xF0}};

// Flatline's mark on a device it saw to be Direct3D 11.
constexpr GUID kSeenD3D11{0x5D0C1E9A, 0x7B42, 0x4E6F, {0x91, 0x3C, 0x2A, 0xD8, 0x64, 0xF0, 0xB7, 0x15}};

// The game's Direct3D 11 device, nullptr when it draws with another API. Referenced.
inline ID3D11Device* Direct3D11Device(IUnknown* device) {
    ID3D11Device* d3d11 = nullptr;
    if (FAILED(device->QueryInterface(__uuidof(ID3D11Device), reinterpret_cast<void**>(&d3d11))) || !d3d11) return nullptr;
    char seen = 0;
    UINT size = sizeof(seen);
    if (SUCCEEDED(d3d11->GetPrivateData(kSeenD3D11, &size, &seen)) && size == sizeof(seen)) return d3d11;
    IUnknown* d3d10 = nullptr;
    if (SUCCEEDED(device->QueryInterface(kIidD3D10Device, reinterpret_cast<void**>(&d3d10))) && d3d10) {
        d3d10->Release();
        d3d11->Release();
        return nullptr;
    }
    seen = 1;
    d3d11->SetPrivateData(kSeenD3D11, sizeof(seen), &seen);
    return d3d11;
}

inline ID3D11Device* Direct3D11Device(IDXGISwapChain* swapChain) {
    IUnknown* device = nullptr;
    if (FAILED(swapChain->GetDevice(__uuidof(IUnknown), reinterpret_cast<void**>(&device))) || !device) return nullptr;
    ID3D11Device* d3d11 = Direct3D11Device(device);
    device->Release();
    return d3d11;
}

// Only where Direct3D11Device has answered no: a Direct3D 10 game's swap chain.
inline bool Direct3D10(IDXGISwapChain* swapChain) {
    IUnknown* device = nullptr;
    if (FAILED(swapChain->GetDevice(kIidD3D10Device, reinterpret_cast<void**>(&device))) || !device) return false;
    device->Release();
    return true;
}

// Flags for a CreateDeviceContextState on `device`: one made for a single thread wants its states made so too, or the call fails.
inline UINT ContextStateFlags(ID3D11Device* device) {
    return (device->GetCreationFlags() & D3D11_CREATE_DEVICE_SINGLETHREADED) ? static_cast<UINT>(D3D11_1_CREATE_DEVICE_CONTEXT_STATE_SINGLETHREADED) : 0u;
}

} // namespace flatline
