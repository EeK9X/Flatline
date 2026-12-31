// FlatlinePacer.dll: SDR to HDR for Direct3D 10, 11 and 12 games (1.43; math in core/sdr_hdr.h).
//
// When the app turns it on for a game (PacerBlock::sdrHdrOn), hooks go in on
// DXGI's swap chain creation and on a few swap chain and device functions. An
// SDR swap chain the game creates (or resizes) from then on is made HDR: the
// swap chain itself becomes 16-bit float (scRGB), and the game gets stand-in
// buffers in its own 8-bit format to draw into. Before each Present, a shader
// on the game's queue (12) or immediate context (11) turns the stand-in into HDR in the real buffer. The
// game's own Present then shows it, so VRR, tearing, its frame rate and
// latency settings stay as they are, and motion clarity works on the HDR frame.
//
// Nothing here runs, and no hook goes in, while SDR to HDR is off.
#pragma once

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <dxgi1_4.h>

#include "core/pacer_protocol.h"

namespace flatline::sdrhdr {

// Hooks `target` with `detour` (not enabled yet); false when it can't.
using AddHookFn = bool (*)(void* target, void* detour, void** original);

// On the hook thread.
void Init(spikebuster::core::PacerBlock* block);
// The app asked for SDR to HDR in this game.
bool Wanted();
// The hooks are in.
bool Installed();
// 2.16: HoldGame may hold this game (the app asked for it as it loaded this DLL).
void AllowHold();
// 2.16: makes the game's first Direct3D device wait for Install's hooks (at most 3 seconds), so a game that sets
// up its picture quickly isn't missed. Only while SDR to HDR is on; once per DLL (`module` is `dll`, loaded). `hookNow`
// also enables. Runs under the loader lock, so neither it nor anything that waits for its locks may load a DLL.
void HoldGame(AddHookFn hookNow, const wchar_t* dll, HMODULE module);
// Install's hooks are enabled, or can't be, for the DLLs it has seen: the game goes on.
void LetGameGo();
// Puts the hooks in (from the hook thread, for each Direct3D that is loaded).
// The caller enables them. False: nothing hooked.
bool Install(AddHookFn addHook);

// Before the game's Present (not for DXGI_PRESENT_TEST): draws the HDR frame
// of a converted swap chain into its current back buffer, and reports the state.
// `caller`: who called Present. Nothing for a Vulkan or OpenGL driver's own swap chain.
void BeforePresent(IDXGISwapChain* swapChain, void* caller);

// The swap chain's real buffers and description, for motion clarity and the
// HDR status (the game sees the stand-ins and its own format).
// Flatline's own DXGI calls on this thread (motion clarity's presenter makes a
// swap chain of its own): while one of these lives, the hooks pass the
// thread's calls straight through.
struct OwnCalls {
    OwnCalls();
    ~OwnCalls();
    OwnCalls(const OwnCalls&) = delete;
    OwnCalls& operator=(const OwnCalls&) = delete;
};

HRESULT GetRealBuffer(IDXGISwapChain* swapChain, UINT index, REFIID riid, void** out);
HRESULT GetRealDesc(IDXGISwapChain* swapChain, DXGI_SWAP_CHAIN_DESC* desc);

// 1.58: who made the swap chain's HDR (core::HdrMadeBy): this DLL's SDR to HDR,
// Phosphor's HDR output, or the game.
int32_t MadeBy(IDXGISwapChain* swapChain);

// SetColorSpace1 on a converted swap chain: the game's SDR color space is kept
// away from it (it stays scRGB). True: handled, `result` is what to return.
bool FilterSetColorSpace(IDXGISwapChain* swapChain, DXGI_COLOR_SPACE_TYPE colorSpace, HRESULT& result);

} // namespace flatline::sdrhdr
