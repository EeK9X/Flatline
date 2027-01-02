// FlatlinePacer.dll: Direct3D 11 and 12 for motion clarity and the fixes for HDR games.
//
// Called from the DXGI Present hooks for the game's main swap chain. Motion
// clarity (1.60): the frame goes to the presenter (motion_presenter.h), which
// shows it on its own thread. The fixes for HDR games alone are drawn into the
// game's own back buffer here. Nothing runs while both are off.
#pragma once

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <dxgi1_2.h>

#include "pacer/motion_loop.h"

#include <d3dcommon.h>

struct ID3D12CommandQueue;

namespace flatline::motion {

using PresentFn = HRESULT(STDMETHODCALLTYPE*)(IDXGISwapChain*, UINT, UINT);
using Present1Fn = HRESULT(STDMETHODCALLTYPE*)(IDXGISwapChain1*, UINT, UINT, const DXGI_PRESENT_PARAMETERS*);

// Handles the game's present call. False: not handled (both off, starting or an
// unsupported swap chain; the HDR fixes may have been drawn into the frame):
// call the game's Present as usual.
// 1.60: call with every frame of the game while motion clarity is off (any
// API): stops the presenter with the first one after it was turned off.
void EndMotion();

bool Present(IDXGISwapChain* swapChain, UINT syncInterval, UINT flags, const DXGI_PRESENT_PARAMETERS* parameters,
             PresentFn present, Present1Fn present1, HRESULT& result);

// Shared with motion clarity's presenter (motion_presenter.cpp):
// The game's own present call: Present1 when it was called with parameters.
HRESULT CallPresent(IDXGISwapChain* swapChain, UINT syncInterval, UINT flags, const DXGI_PRESENT_PARAMETERS* parameters,
                    PresentFn present, Present1Fn present1);
// The typeless family of a back buffer format, and the view that reads its raw values.
bool FormatFamily(DXGI_FORMAT format, DXGI_FORMAT& typeless, DXGI_FORMAT& view);
// Compiles an entry point of motion_shader.h (d3dcompiler_47.dll, loaded on first use).
HRESULT CompileMotionShader(const char* entry, const char* target, ID3DBlob** blob);
// HDR: how a swap chain with this back buffer format encodes light (0 SDR
// gamma, 1 scRGB, 2 HDR10 PQ) on its display, and the display's peak and
// full-screen brightness in nits (0 for SDR).
void ReadChainOutput(IDXGISwapChain* chain, DXGI_FORMAT format, int& encoding, double& peakNits, double& fullFrameNits);

// Direct3D 12: the last direct queue the presenting thread submitted to, in
// case the swap chain doesn't hand out its queue.
void NoteQueue(ID3D12CommandQueue* queue);
// That queue (not referenced), or null.
ID3D12CommandQueue* LastQueue();

} // namespace flatline::motion
