// FlatlinePacer.dll: motion clarity for Direct3D 9 games (1.25), and Direct3D 8
// games played through a Direct3D 9 wrapper such as d3d8to9.
//
// The refreshes are drawn into the game's own back buffer with Flatline's
// shaders (vs_3_0/ps_3_0, compiled in the game by d3dcompiler_47.dll) and
// presented with the game's Present, which waits for V-SYNC. The game's device
// state is saved and put back around each draw (a state block, plus the render
// targets, which state blocks don't hold).
//
// Direct3D 9 makes a game release its own video memory before a Reset, and a
// device lives as long as anything made from it: Flatline hooks Reset, ResetEx
// and the device's Release so its resources never keep the game's device alive
// or make a Reset fail. A device made while a mode is on waits for V-SYNC
// (PresentationInterval ONE) so each refresh is a refresh.
#pragma once

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <d3d9.h>

namespace flatline::motion::d3d9 {

// Creates and turns on one hook (MinHook). True when hooked (or already hooked).
using HookFn = bool (*)(void* target, void* detour, void** original);

// Hooks device creation (IDirect3D9 / IDirect3D9Ex) and a device's Reset,
// ResetEx and Release, from throwaway objects (every object of the kind uses
// the same functions). Safe to call more than once.
void InstallFactory(IDirect3D9* d3d, bool ex, HookFn hook);
void InstallDevice(IDirect3DDevice9* device, bool ex, HookFn hook);

using PresentFn = HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice9*, const RECT*, const RECT*, HWND, const RGNDATA*);
using PresentExFn = HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice9Ex*, const RECT*, const RECT*, HWND, const RGNDATA*, DWORD);
using SwapPresentFn = HRESULT(STDMETHODCALLTYPE*)(IDirect3DSwapChain9*, const RECT*, const RECT*, HWND, const RGNDATA*, DWORD);

// The game's present call: one of the three, with its arguments.
struct PresentCall {
    IDirect3DDevice9* device = nullptr;         // Device Present / PresentEx.
    IDirect3DSwapChain9* swapChain = nullptr;   // Swap chain Present.
    PresentFn present = nullptr;
    PresentExFn presentEx = nullptr;
    SwapPresentFn swapPresent = nullptr;
    const RECT* source = nullptr;
    const RECT* dest = nullptr;
    HWND window = nullptr;
    const RGNDATA* dirty = nullptr;
    DWORD flags = 0;
};

// From the present hooks. False: not handled; present as usual.
bool Present(const PresentCall& call, HRESULT& result);

} // namespace flatline::motion::d3d9
