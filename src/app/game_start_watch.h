// Tells Flatline when a program starts, so FlatlinePacer.dll can load into a
// game with a motion clarity mode before the game sets up its graphics (1.25).
// Vulkan games need that: the DLL has to see the game make its swap chain.
//
// One small Event Tracing for Windows session on Windows' own process events
// (Microsoft-Windows-Kernel-Process, process starts only). Windows delivers the
// events; nothing is polled. It runs only while monitoring and while at least
// one game has a motion mode, and needs administrator rights (Flatline has them).
#pragma once

#include <windows.h>

namespace flatline::gamestart {

// Starts watching. Each program start posts `message` to `window`, with the
// new process id in wParam. True when watching (already, or now).
bool Start(HWND window, UINT message);
void Stop();
bool Running();

// Stops a session an earlier Flatline left running (it closed without
// stopping it). Safe to call any time.
void StopLeftover();

} // namespace flatline::gamestart
