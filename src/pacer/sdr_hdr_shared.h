// What SDR to HDR's Direct3D part (sdr_hdr.cpp) shares with its Vulkan part (sdr_hdr_vulkan.cpp).
#pragma once

#include <atomic>
#include <memory>

#include "pacer/sdr_hdr.h"

struct ID3D11Device;
struct ID3D11Texture2D;

namespace flatline::sdrhdr {

// The shaders' constants.
struct Constants {
    float paper, peak, budget, srgb, width, height, first, colors, vivid, unused[3];
};
static_assert(sizeof(Constants) == 48, "12 constants");

// What a frame's drawing reads from the app's settings.
Constants ConstantsNow(UINT width, UINT height, bool first);
void WriteState(int32_t state, int32_t reason = spikebuster::core::kSdrHdrReasonNone);
// The game's display is in HDR now, or nobody can tell.
bool DisplayInHdr();
// Keeps DisplayInHdr right for games whose swap chain isn't DXGI's: once a second, or `now`.
void FollowDisplay(HWND window, bool now);
// Flatline was in the game before its first swap chain.
bool AtStart();
// Another HDR tool or frame generation in the game (core::kSdrHdrReason...), or none.
int32_t ToolReason();
// `dll` (d3d11.dll, d3d12.dll) isn't Windows' own: it runs on Vulkan (DXVK, vkd3d-proton).
bool OnVulkan(const wchar_t* dll);
// Flatline's own thread, which makes devices only to find what to hook.
bool OnHookThread();
// Holds the game's call until `ready`, at most 3 seconds for all its calls together.
void WaitForHooks(const std::atomic<bool>& ready);

// 2.21: a scRGB swap chain of Flatline's own on Direct3D 11. Draw() turns an SDR picture (B8G8R8A8, the swap chain's size)
// into HDR in its back buffer. Goes before the swap chain is resized or released.
class OwnPicture {
public:
    // Null when it can't.
    static std::unique_ptr<OwnPicture> Make(IDXGISwapChain* swapChain, ID3D11Device* device);
    virtual ~OwnPicture() = default;
    virtual ID3D11Texture2D* Input() const = 0;
    virtual void Draw() = 0;
};

} // namespace flatline::sdrhdr
