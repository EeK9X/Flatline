#include "pacer/color_space.h"

#include "core/hdr.h"

#include <atomic>

namespace flatline::pacer {
namespace core = spikebuster::core;

namespace {
// A game has one or two swap chains; four slots, the oldest reused.
constexpr int kSlots = 4;
std::atomic<void*> g_chain[kSlots]{};
std::atomic<int32_t> g_space[kSlots]{};
std::atomic<uint32_t> g_serial{0};
std::atomic<uint32_t> g_nextSlot{0};
}

void NoteColorSpace(void* swapChain, int32_t colorSpace) {
    if (!swapChain) return;
    int slot = -1;
    for (int i = 0; i < kSlots; ++i)
        if (g_chain[i].load(std::memory_order_relaxed) == swapChain) { slot = i; break; }
    if (slot < 0) {
        slot = static_cast<int>(g_nextSlot.fetch_add(1, std::memory_order_relaxed) % kSlots);
        g_chain[slot].store(swapChain, std::memory_order_relaxed);
        g_space[slot].store(core::kColorSpaceUnknown, std::memory_order_relaxed);
    }
    if (g_space[slot].exchange(colorSpace, std::memory_order_relaxed) != colorSpace) g_serial.fetch_add(1, std::memory_order_release);
}

int32_t ColorSpaceOf(void* swapChain) {
    for (int i = 0; i < kSlots; ++i)
        if (g_chain[i].load(std::memory_order_relaxed) == swapChain) return g_space[i].load(std::memory_order_relaxed);
    return core::kColorSpaceUnknown;
}

uint32_t ColorSpaceSerial() { return g_serial.load(std::memory_order_acquire); }

} // namespace flatline::pacer
