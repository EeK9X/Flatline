// FlatlinePacer.dll (1.39): knows when the GPU has finished each frame, for the
// GPU lag cut in Low latency pacing (core/low_latency.h).
//
// Before the game's Present, MarkFrame() signals a fence after the frame's GPU
// work: ID3D11Fence through ID3D11DeviceContext4::Signal (Direct3D 11.3,
// Windows 10 1703 and later) or ID3D12Fence on the swap chain's command queue.
// After Present, WaitAllButNewest() waits until the GPU has finished every frame
// but the one it was just given. Older Direct3D 11 runtimes have no fence:
// Supported() is false and nothing waits.
//
// The other APIs (1.95 for the load-based cap, core/load_cap.h, and since for the
// lag cut): a marker per frame that is asked again and again instead of waited for.
// Direct3D 9 and 10 event queries, OpenGL sync objects (3.2 or ARB_sync), and a
// VkFence on Vulkan's present queue.
// Ask on the thread that presents: Direct3D 9, 10 and OpenGL need it.
//
// One swap chain at a time (the primary one). References to the game's device
// are released when another swap chain or device presents.
#pragma once

#include <windows.h>
#include <d3d9.h>
#include <dxgi.h>
#define VK_NO_PROTOTYPES
#include <vulkan/vulkan_core.h>

#include <cstdint>

namespace flatline::gpufence {

// Before Present on the primary DXGI swap chain. False when there is no fence.
// `submit` (1.90, the load-based cap): Direct3D 11 hands the frame to the GPU now
// instead of with its Present, so the GPU doesn't wait out the limiter's hold too.
// Direct3D 10 always hands it over.
bool MarkFrame(IDXGISwapChain* swapChain, bool submit = false);
// The other APIs (1.95), before their present; each also hands the frame to the GPU.
bool MarkFrameD3D9(IDirect3DDevice9* device);
bool MarkFrameGl();                       // The context current on this thread.
enum class VulkanMark { Marked, NoSignal, LateLoad };   // LateLoad: Flatline came after the game made its device.
VulkanMark MarkFrameVulkan(VkQueue queue);
// The frames of what presents now can be marked.
bool Supported();
// Marked frames whose GPU work isn't done yet (-1: no fence).
int Pending();
// Waits until all marked frames but the newest are done, at most `timeoutMs`.
// Returns true when it had to wait (the GPU was behind), with the time the wait
// ended in `doneQpc`; false when nothing was pending or there is no fence. `nap`: sleeps
// for about a quarter of a millisecond, between asking a marker that can't be waited for.
bool WaitAllButNewest(DWORD timeoutMs, int64_t& doneQpc, void (*nap)());
// 1.90: an event set once the newest marked frame is done; nullptr when there is
// no fence. Its own event, so the wait above is never woken by it. NewestDone()
// tells whether it really is (an event left over from an earlier frame can be set).
// Also nullptr for the APIs that can only be asked: call NewestDone() from time to time.
HANDLE NewestDoneEvent();
bool NewestDone();
// The game presents with another API now: let go of the DXGI objects.
void Forget();

// Direct3D 9: the markers hold references on the game's device, and a Reset fails while
// they exist (motion_d3d9.cpp's hooks). D3D9Refs: how many of `device`'s references are theirs.
ULONG D3D9Refs(IUnknown* device);
void ForgetD3D9(IUnknown* device);
// Vulkan: before the game destroys its device.
void ForgetVulkan(VkDevice device);

} // namespace flatline::gpufence
