// FlatlinePacer.dll: motion clarity's presenter (1.60).
//
// Up to 1.55 the game's own thread presented the refreshes Flatline adds, inside
// its present call. A game frame that came late then left the display showing a
// dark or partly scanned refresh again (a flash; the beam on half the screen),
// and the blocking presents fought the game's own frame limiter.
//
// Now every refresh is presented by a thread of Flatline's own, on the
// display's clock, whatever the game does:
//
//   The game's present call (Submit) copies the finished frame into one of five
//   images shared with the presenter, lets the game's own present go without
//   waiting for V-SYNC, and holds the game until its next frame is due.
//
//   The presenter thread owns a Direct3D 11 device on the game's graphics card,
//   a window over the game's (topmost, never active, clicks go through it) and
//   that window's swap chain. Once per refresh it asks core::DisplayPacedMotion
//   what to show, draws that step of the scan from the newest finished frames
//   and presents it with V-SYNC. No frame from the game: the same picture again
//   (a stutter, not a flash). Refreshes missed by the PC itself are counted from
//   the display's own timing; after three in two seconds the strobing is held
//   steady until refreshes are on time again.
//
// The window only shows while the game's window is in front and presenting;
// otherwise the game presents as usual. Exclusive fullscreen is not supported
// (nothing can show over it). Direct3D 11 and 12, and Vulkan since 2.24.
//
// The logic is in core/refresh_pacing.h, with its display-timing simulation in
// tests/refresh_sim_tests.cpp; Flatline.exe --motion-selftest runs this file.
#pragma once

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <dxgi1_2.h>

#include "pacer/motion_dxgi.h"
#include "pacer/motion_grabber.h"

namespace flatline::motion::presenter {

// The calling thread is the presenter's own: Flatline's hooks pass its calls
// straight through (its swap chain is not the game's).
bool OnThread();

// The game presents a frame of its main swap chain while a mode is on. True:
// the frame was handed over and the game's own present was called (`result`).
// False: not running (starting, waiting for the game's window, not supported
// here: the block's state says which); present the frame as usual.
bool Submit(Game& game);
bool Submit(IDXGISwapChain* swapChain, UINT syncInterval, UINT flags, const DXGI_PRESENT_PARAMETERS* parameters,
            PresentFn present, Present1Fn present1, HRESULT& result);

// The swap chain with this key (Game::Key) goes: nothing of it is in use any more.
void Forget(void* key);

// The mode went off: stops the thread and frees everything. False: no frame had come since the last time.
bool Stop();

} // namespace flatline::motion::presenter
