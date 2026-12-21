// Flatline core: the overlay drawn inside motion clarity's picture (1.85).
//
// While motion clarity shows, its window sits over the game and every overlay
// redraw on top of it cost a refresh (EeK's 1.84 report: 4,069 slips in 481 s
// with the overlay on, 3 with it off). So Flatline.exe hands the overlay's
// pixels to FlatlinePacer.dll, which draws them into its own picture, and hides
// its own overlay window once the DLL says it shows them (PacerBlock::motionOsdShown).
//
// The DLL creates the section, named
//   Local\FlatlineOsd.<game process id>
// The header is a sequence lock: the writer makes `seq` odd, writes, then makes it
// even again; a reader keeps a copy only when `seq` is the same even number before
// and after it. Pixels are the overlay's own: top-down, 32-bit premultiplied BGRA
// (sRGB). No Windows headers.
#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <vector>

namespace spikebuster::core {

constexpr const wchar_t* kOsdSharePrefix = L"Local\\FlatlineOsd.";
constexpr uint32_t kOsdShareMagic = 0x44534F46u;   // "FOSD"
constexpr int kOsdShareMaxSide = 4096;
constexpr size_t kOsdShareMaxPixels = size_t{4096} * 1024;   // 16 MiB: an overlay at 4K and 300% is far smaller.

struct OsdShareHeader {
    uint32_t magic;
    uint32_t seq;                     // Odd while the app writes.
    int32_t left, top, width, height; // Screen pixels.
    uint32_t visible;                 // 0: nothing to draw (the overlay is hidden).
    uint32_t reserved[9];
};
static_assert(sizeof(OsdShareHeader) == 64);
constexpr size_t kOsdShareBytes = sizeof(OsdShareHeader) + kOsdShareMaxPixels * 4;

struct OsdPicture {
    int left = 0, top = 0, width = 0, height = 0;
    bool visible = false;
};

constexpr bool OsdPictureSizeOk(const OsdPicture& p) {
    return p.width > 0 && p.height > 0 && p.width <= kOsdShareMaxSide && p.height <= kOsdShareMaxSide &&
           static_cast<size_t>(p.width) * static_cast<size_t>(p.height) <= kOsdShareMaxPixels;
}

// Whether the whole overlay lies inside motion clarity's picture (screen pixels).
// Only then does the DLL draw it; otherwise the app keeps its own window.
constexpr bool OsdPictureFits(const OsdPicture& p, int left, int top, int right, int bottom) {
    return OsdPictureSizeOk(p) && p.left >= left && p.top >= top &&
           static_cast<int64_t>(p.left) + p.width <= right && static_cast<int64_t>(p.top) + p.height <= bottom;
}

// Flatline.exe: whether the DLL's answer (PacerBlock::motionOsdShown) is one of the
// pictures written since `first`, up to `latest`: then the DLL draws the overlay (or
// knows it is hidden) and the app's own window can stay hidden. 0: it doesn't.
constexpr bool OsdSharedPictureShown(uint32_t shown, uint32_t first, uint32_t latest) {
    return shown != 0 && first != 0 && static_cast<uint32_t>(shown - first) <= static_cast<uint32_t>(latest - first);
}

// FlatlinePacer.dll: a picture not renewed for this long is dropped (Flatline.exe
// renews it ten times a second while the overlay shows, so it closed or hangs).
constexpr uint32_t kOsdShareStaleMs = 3000;

// Flatline.exe: writes a picture (`pixels` holds width x height when visible) and
// returns its sequence number. A picture too large is written as hidden.
inline uint32_t OsdShareWrite(void* base, const OsdPicture& picture, const uint32_t* pixels) {
    auto* h = static_cast<OsdShareHeader*>(base);
    std::atomic_ref<uint32_t> seq(h->seq);
    const uint32_t start = seq.load(std::memory_order_relaxed) | 1u;   // A writer that died mid-way left it odd.
    seq.store(start, std::memory_order_relaxed);
    std::atomic_thread_fence(std::memory_order_release);
    const bool visible = picture.visible && pixels && OsdPictureSizeOk(picture);
    h->magic = kOsdShareMagic;
    h->left = picture.left;
    h->top = picture.top;
    h->width = visible ? picture.width : 0;
    h->height = visible ? picture.height : 0;
    h->visible = visible ? 1u : 0u;
    if (visible) std::memcpy(h + 1, pixels, static_cast<size_t>(picture.width) * picture.height * 4);
    const uint32_t done = start + 1 ? start + 1 : 2;   // Even, and never 0 (0 means "nothing yet").
    seq.store(done, std::memory_order_release);
    return done;
}

// FlatlinePacer.dll: a new, whole picture since `lastSeq`, or 0 (unchanged, being
// written, or torn: try again on the next refresh).
inline uint32_t OsdShareRead(const void* base, uint32_t lastSeq, OsdPicture& out, std::vector<uint32_t>& pixels) {
    auto* h = const_cast<OsdShareHeader*>(static_cast<const OsdShareHeader*>(base));
    std::atomic_ref<uint32_t> seq(h->seq);
    const uint32_t before = seq.load(std::memory_order_acquire);
    if (before == 0 || before == lastSeq || (before & 1u) || h->magic != kOsdShareMagic) return 0;
    OsdPicture p{h->left, h->top, h->width, h->height, h->visible != 0};
    if (p.visible && !OsdPictureSizeOk(p)) return 0;
    if (p.visible) {
        pixels.resize(static_cast<size_t>(p.width) * p.height);
        std::memcpy(pixels.data(), h + 1, pixels.size() * 4);
    }
    std::atomic_thread_fence(std::memory_order_acquire);
    if (seq.load(std::memory_order_relaxed) != before) return 0;
    out = p;
    return before;
}

}  // namespace spikebuster::core
