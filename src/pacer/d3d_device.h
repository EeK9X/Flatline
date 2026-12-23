#pragma once
// Which Direct3D draws a DXGI swap chain. The device of a Direct3D 10 game also answers for
// ID3D11Device, but ignores most of what is asked of it that way (Windows keeps the interface
// that isn't in use switched off, Flush among it: see the tables of
// ID3D11Device1::CreateDeviceContextState). A fence signaled there never comes. So ask here,
// not with GetDevice(ID3D11Device).

#include <d3d11.h>
#include <dxgi.h>

namespace flatline {

// The game's Direct3D 11 device, nullptr when it draws with another API. Referenced.
// Ask on the thread that presents or makes the swap chain.
ID3D11Device* Direct3D11Device(IUnknown* device);
ID3D11Device* Direct3D11Device(IDXGISwapChain* swapChain);

} // namespace flatline
