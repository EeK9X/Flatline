// FlatlinePacer.dll: motion clarity for Direct3D 11 and 12 (1.24).
//
// Called from the DXGI Present hooks for the game's main swap chain. The shared
// frame loop is in motion_loop.h; this draws the refreshes into the game's own
// back buffers and presents each with V-SYNC. Nothing runs while the mode is Off.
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

struct ID3D12CommandQueue;

namespace flatline::motion {

using PresentFn = HRESULT(STDMETHODCALLTYPE*)(IDXGISwapChain*, UINT, UINT);
using Present1Fn = HRESULT(STDMETHODCALLTYPE*)(IDXGISwapChain1*, UINT, UINT, const DXGI_PRESENT_PARAMETERS*);

// Presents the game's frame and its added refreshes. False: not handled (mode
// off, unsupported swap chain); call the game's Present as usual.
bool Present(IDXGISwapChain* swapChain, UINT syncInterval, UINT flags, const DXGI_PRESENT_PARAMETERS* parameters,
             PresentFn present, Present1Fn present1, HRESULT& result);

// Direct3D 12: the last direct queue the presenting thread submitted to, in
// case the swap chain doesn't hand out its queue.
void NoteQueue(ID3D12CommandQueue* queue);
// That queue (not referenced), or null.
ID3D12CommandQueue* LastQueue();

} // namespace flatline::motion
