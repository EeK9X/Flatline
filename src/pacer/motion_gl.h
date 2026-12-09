// FlatlinePacer.dll: motion clarity for OpenGL games (1.25).
//
// Flatline draws the refreshes with an OpenGL context of its own on the game's
// window (sharing objects with the game's context, so it can wait for the
// game's frame on the GPU without stalling the CPU), and presents every refresh
// itself with V-SYNC on (swap interval 1). The game's context and its state are
// never touched: Flatline makes its own context current for the refreshes and
// gives the game's back before wglSwapBuffers returns.
#pragma once

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

namespace flatline::motion::gl {

using SwapBuffersFn = BOOL(WINAPI*)(HDC);

// From the wglSwapBuffers hook. False: not handled; call `swap` as usual.
bool Present(HDC dc, SwapBuffersFn swap, BOOL& result);

} // namespace flatline::motion::gl
