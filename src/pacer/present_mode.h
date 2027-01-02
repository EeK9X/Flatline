// Whole frames in Vulkan, for Hide tearing (core/tear_hide.h): a swap chain that waits for the refresh (FIFO) in place of
// one the game made without V-Sync.
//
// A swap chain's present mode is set when it is made, so there are three ways in:
//   - it is made while whole frames are wanted: it is made with FIFO;
//   - it was made before: the game is asked for a new one, with VK_SUBOPTIMAL_KHR from a present. Games make a new one
//     then, or ignore it. Never with VK_ERROR_OUT_OF_DATE_KHR, which some games close on;
//   - the game can switch modes itself (VK_EXT_swapchain_maintenance1, as DXVK does) and FIFO is one of them: each present
//     says FIFO, and nothing has to be made again.
//
// No Windows headers: unit tested on any platform (tests/present_mode_tests.cpp).
#pragma once

#define VK_NO_PROTOTYPES
#include <vulkan/vulkan_core.h>

#include <cstddef>
#include <cstdint>
#include <list>
#include <mutex>
#include <vector>

namespace flatline::presentmode {

using Copies = std::list<std::vector<std::byte>>;

// The pNext chain `next` without its first `type`, in `out`. What comes before that one is copied into `copies`; the
// game's own memory is never written to. False: something before it has a size Flatline doesn't know.
bool Without(const void* next, VkStructureType type, Copies& copies, const void*& out);

// When to ask the game for a new swap chain: a second after its own turned out wrong, then twice more, 4 s apart.
class Ask {
public:
    bool Due(bool wrong, uint64_t nowMs);

private:
    uint64_t m_next = 0;   // 0: nothing wrong.
    int m_asked = 0;
};

class Chains {
public:
    // One vkCreateSwapchainKHR. `info` is what to call it with.
    struct Making {
        VkSwapchainCreateInfoKHR info{};
        bool changed = false;     // Not as the game asked. If the call fails, the game's own way comes next.
        VkPresentModeKHR game{};
        bool wanted = false, switches = false, stripped = false;
        Copies copies;
    };
    static void Plan(const VkSwapchainCreateInfoKHR& game, bool whole, Making& making);
    // It was made. `refused`: with the game's own info, after the changed one failed.
    void Made(VkSwapchainKHR chain, const Making& making, bool refused);
    void Forget(VkSwapchainKHR chain);

    // Waits for the refresh, or can be told to with each present.
    enum class Can { Yes, FromTheStart, No };   // FromTheStart: once it is made while whole frames are wanted.
    Can Whole(VkSwapchainKHR chain) const;

    // One present. Returns what to call it with: `game`, or `info` with the mode changed.
    struct Presenting {
        VkPresentInfoKHR info{};
        VkSwapchainPresentModeInfoEXT mode{};
        VkPresentModeKHR now{};
        Copies copies;
    };
    const VkPresentInfoKHR* Present(const VkPresentInfoKHR* game, bool whole, Presenting& presenting);

    // After a present: should the game make a new swap chain now? `whole`: whole frames are wanted.
    bool AskForNew(VkSwapchainKHR chain, bool whole, uint64_t nowMs);

private:
    struct Chain {
        VkSwapchainKHR handle{};
        VkPresentModeKHR game{}, made{};   // `game`: the mode the game wants now. `made`: the one in force.
        bool switches = false;    // The game can change modes with a present, and FIFO is one of them.
        bool stripped = false;    // Made without the game's list of modes: its presents may not name one.
        bool wanted = false;      // Made while whole frames were wanted.
        Ask ask;
    };
    Chain* Find(VkSwapchainKHR chain);
    static void LeaveAlone(Chain& c);

    mutable std::mutex m_lock;
    std::vector<Chain> m_chains;
};

} // namespace flatline::presentmode
