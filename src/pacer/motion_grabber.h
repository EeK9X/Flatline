// FlatlinePacer.dll: how motion clarity's presenter gets a game's frames (motion_presenter.h), whatever graphics API the
// game draws with.
//
// Game: one present of the game's main swap chain, as its API sees it. Grabber: copies the finished frame into the
// presenter's ring of shared images. Direct3D 11 and 12 (motion_presenter.cpp) and Vulkan (motion_grab_vulkan.cpp).
#pragma once

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <dxgiformat.h>

#include <cstdint>

#include "core/refresh_pacing.h"

struct ID3D11Device;
struct ID3D11Device1;
struct ID3D11DeviceContext;
struct ID3D11DeviceContext4;
struct ID3D11Fence;
struct ID3D11Query;
struct ID3D11Texture2D;

namespace flatline::motion::presenter {

inline constexpr int kSlots = spikebuster::core::FrameQueue::kSlots;

// What the game's device is on: the presenter's device must be on the same card.
struct AdapterId { LUID luid{}; bool software = false; };

// The shared fence's next value.
uint64_t NextFenceValue();
// A Direct3D 11 device of Flatline's own on that card. Null where there is none.
HRESULT MakeDevice(const AdapterId& adapter, ID3D11Device** device, ID3D11DeviceContext** context);

// The ring, open on a Direct3D 11 device.
class Ring11 {
public:
    ~Ring11() { Close(); }
    HRESULT Open(ID3D11Device* device, ID3D11DeviceContext* context, const HANDLE handles[kSlots], HANDLE fence);
    void Close();
    ID3D11Texture2D* operator[](int slot) const { return m_images[slot]; }
    // After drawing into an image: the fence's value that says it is finished; 0: it is (this call waited).
    uint64_t Done();

private:
    ID3D11DeviceContext* m_ctx = nullptr;    // The caller's.
    ID3D11DeviceContext4* m_ctx4 = nullptr;
    ID3D11Texture2D* m_images[kSlots]{};
    ID3D11Fence* m_fence = nullptr;
    ID3D11Query* m_done = nullptr;
};

// Puts frames that came through the PC's memory into the ring, with a device of its own.
class Uploader {
public:
    ~Uploader();
    HRESULT Open(const AdapterId& adapter, const HANDLE handles[kSlots], HANDLE fence);
    uint64_t Upload(int slot, const void* pixels, UINT rowBytes);

private:
    ID3D11Device* m_dev = nullptr;
    ID3D11DeviceContext* m_ctx = nullptr;
    Ring11 m_ring;
};

class Game;

enum class Copied { Failed, Later, Done };

class Grabber {
public:
    virtual ~Grabber() = default;
    // Opens the ring's images (and the shared fence, when there is one) on the game's device.
    virtual bool Open(const HANDLE handles[kSlots], HANDLE fence) = 0;
    // Copies the game's finished frame into `slot`. `fence`: the shared fence's value that says the copy is finished; 0: it
    // already is (this call waited). Later: the frame was taken, and comes with the next one.
    virtual Copied Copy(Game& game, int slot, uint64_t& fence) = 0;
    HRESULT hr = S_OK;
    uint32_t api = 0;
    AdapterId adapter;
    bool unfiltered = false;   // 2.26: the last frame copied is sure to be without Phosphor's filter (pacer/phosphor_link.h).
};

struct GameFrame {
    HWND window = nullptr;
    UINT width = 0, height = 0;
    DXGI_FORMAT format = DXGI_FORMAT_UNKNOWN;   // The one that reads its raw values.
};

class Game {
public:
    virtual ~Game() = default;
    virtual void* Key() const = 0;                // Tells the game's swap chains apart.
    virtual bool Fits(const Grabber&) const { return true; }   // False: one made for another queue, say.
    virtual bool Fullscreen() = 0;                // Nothing can show over it. Asked now and then.
    enum class Look { Good, NotNow, Unsupported };
    virtual Look Describe(GameFrame& frame) = 0;
    virtual Grabber* Connect(HRESULT& hr, uint32_t& api) = 0;   // Null: why not.
    virtual uint32_t ColorSerial() { return 0; }  // Changes when the game may have changed its color space.
    virtual void ReadOutput(int& encoding, double& peakNits, double& fullFrameNits) = 0;
    // The game's own present. `covered`: Flatline's window shows the frame, so this one needn't wait for V-SYNC.
    virtual void Present(bool covered) = 0;
};

} // namespace flatline::motion::presenter
