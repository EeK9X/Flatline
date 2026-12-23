#include "pacer/d3d_device.h"

#include <d3d10_1.h>

namespace flatline {
namespace {

// The sample mask, 0 when the interface asked is switched off (it answers nothing, or with zeros).
template <typename Blend, typename Asked> UINT SampleMask(Asked* asked) {
    UINT mask = 0;
    Blend* blend = nullptr;
    FLOAT factor[4]{};
    asked->OMGetBlendState(&blend, factor, &mask);
    if (blend) blend->Release();
    return mask;
}

bool DrawsWithDirect3D10(ID3D11Device* device) {
    ID3D10Device* d3d10 = nullptr;
    if (FAILED(device->QueryInterface(__uuidof(ID3D10Device), reinterpret_cast<void**>(&d3d10))) || !d3d10) return false;
    bool result = false;
    ID3D11DeviceContext* context = nullptr;
    device->GetImmediateContext(&context);
    if (context) {
        // Both, so a game that set the mask to 0 itself still counts as what its device was made as.
        result = SampleMask<ID3D11BlendState>(context) == 0 && SampleMask<ID3D10BlendState>(d3d10) != 0;
        context->Release();
    }
    d3d10->Release();
    return result;
}

} // namespace

ID3D11Device* Direct3D11Device(IUnknown* source) {
    ID3D11Device* device = nullptr;
    if (!source || FAILED(source->QueryInterface(__uuidof(ID3D11Device), reinterpret_cast<void**>(&device))) || !device) return nullptr;
    if (GetEnvironmentVariableW(L"FLATLINE_DIAG_OLD", nullptr, 0) || !DrawsWithDirect3D10(device)) return device;   // DIAGNOSTIC (not to be merged): the variable.
    device->Release();
    return nullptr;
}

ID3D11Device* Direct3D11Device(IDXGISwapChain* swapChain) {
    IUnknown* source = nullptr;
    if (FAILED(swapChain->GetDevice(__uuidof(IUnknown), reinterpret_cast<void**>(&source))) || !source) return nullptr;
    ID3D11Device* device = Direct3D11Device(source);
    source->Release();
    return device;
}

} // namespace flatline
