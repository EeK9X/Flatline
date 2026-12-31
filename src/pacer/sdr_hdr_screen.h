// FlatlinePacer.dll: SDR to HDR for Direct3D 9 and OpenGL games (2.21; the drawing is sdr_hdr.cpp's).
//
// Neither can show HDR itself. So the game's finished frame is read back, drawn in HDR by a Direct3D 11 device of
// Flatline's own, and shown in a window right above the game's. Clicks go through to the game, which presents as usual
// underneath. The read back doesn't wait for the graphics card: the window shows the frame before.
//
// Only in games joined at their start (Experimental). Nothing here runs while SDR to HDR is off.
#pragma once

#include "pacer/sdr_hdr.h"

struct IDirect3DDevice9;
struct IDirect3DSwapChain9;

namespace flatline::sdrhdr::screen {

// Before the game's present, on its thread, for its main window only. `window`, `source` and `dest`: the present's own, or null.
void PresentD3D9(IDirect3DDevice9* device, IDirect3DSwapChain9* swapChain, HWND window, const RECT* source, const RECT* dest);
void PresentOpenGl(HWND window);

// Before a Reset, or as the game lets go of its device: frees what is Flatline's on it.
void ForgetD3D9(IUnknown* device);
// References to the device that are Flatline's.
ULONG D3D9Refs(IUnknown* device);

} // namespace flatline::sdrhdr::screen
