// FlatlinePacer.dll (1.39): knows when the GPU has finished each frame, for the
// GPU lag cut in Low latency pacing (core/low_latency.h).
//
// Before the game's Present, MarkFrame() signals a fence after the frame's GPU
// work: ID3D11Fence through ID3D11DeviceContext4::Signal (Direct3D 11.3,
// Windows 10 1703 and later) or ID3D12Fence on the swap chain's command queue.
// After Present, WaitAllButNewest() waits until the GPU has finished every frame
// but the one it was just given. Direct3D 10, older Direct3D 11 runtimes and the
// other APIs have no fence here: Supported() is false and nothing waits.
//
// One swap chain at a time (the primary one). References to the game's device
// are released when another swap chain or device presents.
#pragma once

#include <windows.h>
#include <dxgi.h>

#include <cstdint>

namespace flatline::gpufence {

// Before Present on the primary DXGI swap chain. False when there is no fence.
bool MarkFrame(IDXGISwapChain* swapChain);
// A fence is set up for the swap chain presenting now.
bool Supported();
// Marked frames whose GPU work isn't done yet (-1: no fence).
int Pending();
// Waits until all marked frames but the newest are done, at most `timeoutMs`.
// Returns true when it had to wait (the GPU was behind), with the time the wait
// ended in `doneQpc`; false when nothing was pending or there is no fence.
bool WaitAllButNewest(DWORD timeoutMs, int64_t& doneQpc);
// The game presents with another API now: let go of the DXGI objects.
void Forget();

} // namespace flatline::gpufence
