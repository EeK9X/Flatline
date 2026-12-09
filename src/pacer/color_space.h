// FlatlinePacer.dll: the color space each DXGI swap chain was given with
// IDXGISwapChain3::SetColorSpace1 (1.41). A 10-bit swap chain is HDR10 only
// when the game asks for the PQ color space; many Unreal Engine games draw SDR
// into 10-bit buffers. The hook only records the value and passes the call on.
#pragma once

#include <cstdint>

namespace flatline::pacer {

// Records a successful SetColorSpace1 call.
void NoteColorSpace(void* swapChain, int32_t colorSpace);
// The last color space set on this swap chain, or core::kColorSpaceUnknown
// (the game set it before the DLL loaded, or never set one).
int32_t ColorSpaceOf(void* swapChain);
// Changes whenever any swap chain's color space changes.
uint32_t ColorSpaceSerial();

} // namespace flatline::pacer
