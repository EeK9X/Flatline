#include "pacer/present_mode.h"

#include <algorithm>
#include <cstring>

namespace flatline::presentmode {

namespace {

// Windows only, so not in vulkan_core.h.
struct FullScreen { VkStructureType type; void* next; int32_t how; };
struct FullScreenWin32 { VkStructureType type; const void* next; void* monitor; };

// What games put before the list of modes. Another one: that swap chain or present is left alone.
size_t SizeOf(VkStructureType type) {
    switch (type) {
    case VK_STRUCTURE_TYPE_IMAGE_FORMAT_LIST_CREATE_INFO: return sizeof(VkImageFormatListCreateInfo);
    case VK_STRUCTURE_TYPE_DEVICE_GROUP_SWAPCHAIN_CREATE_INFO_KHR: return sizeof(VkDeviceGroupSwapchainCreateInfoKHR);
    case VK_STRUCTURE_TYPE_SWAPCHAIN_COUNTER_CREATE_INFO_EXT: return sizeof(VkSwapchainCounterCreateInfoEXT);
    case VK_STRUCTURE_TYPE_SWAPCHAIN_PRESENT_SCALING_CREATE_INFO_EXT: return sizeof(VkSwapchainPresentScalingCreateInfoEXT);
    case VK_STRUCTURE_TYPE_SWAPCHAIN_LATENCY_CREATE_INFO_NV: return sizeof(VkSwapchainLatencyCreateInfoNV);
    case VK_STRUCTURE_TYPE_SWAPCHAIN_DISPLAY_NATIVE_HDR_CREATE_INFO_AMD: return sizeof(VkSwapchainDisplayNativeHdrCreateInfoAMD);
    case VK_STRUCTURE_TYPE_LATENCY_SUBMISSION_PRESENT_ID_NV: return sizeof(VkLatencySubmissionPresentIdNV);
    case VK_STRUCTURE_TYPE_PRESENT_ID_KHR: return sizeof(VkPresentIdKHR);
    case VK_STRUCTURE_TYPE_PRESENT_ID_2_KHR: return sizeof(VkPresentId2KHR);
    case VK_STRUCTURE_TYPE_DISPLAY_PRESENT_INFO_KHR: return sizeof(VkDisplayPresentInfoKHR);
    case VK_STRUCTURE_TYPE_SET_PRESENT_CONFIG_NV: return sizeof(VkSetPresentConfigNV);
    case VK_STRUCTURE_TYPE_PRESENT_REGIONS_KHR: return sizeof(VkPresentRegionsKHR);
    case VK_STRUCTURE_TYPE_DEVICE_GROUP_PRESENT_INFO_KHR: return sizeof(VkDeviceGroupPresentInfoKHR);
    case VK_STRUCTURE_TYPE_PRESENT_TIMES_INFO_GOOGLE: return sizeof(VkPresentTimesInfoGOOGLE);
    case VK_STRUCTURE_TYPE_SWAPCHAIN_PRESENT_FENCE_INFO_EXT: return sizeof(VkSwapchainPresentFenceInfoEXT);
    case VK_STRUCTURE_TYPE_FRAME_BOUNDARY_EXT: return sizeof(VkFrameBoundaryEXT);
    case VK_STRUCTURE_TYPE_SURFACE_FULL_SCREEN_EXCLUSIVE_INFO_EXT: return sizeof(FullScreen);
    case VK_STRUCTURE_TYPE_SURFACE_FULL_SCREEN_EXCLUSIVE_WIN32_INFO_EXT: return sizeof(FullScreenWin32);
    default: return 0;
    }
}

template <typename T> const T* FindIn(const void* next, VkStructureType type) {
    for (auto* at = static_cast<const VkBaseInStructure*>(next); at; at = at->pNext)
        if (at->sType == type) return reinterpret_cast<const T*>(at);
    return nullptr;
}

constexpr auto kModes = VK_STRUCTURE_TYPE_SWAPCHAIN_PRESENT_MODES_CREATE_INFO_EXT;
constexpr auto kMode = VK_STRUCTURE_TYPE_SWAPCHAIN_PRESENT_MODE_INFO_EXT;

// A swap chain for an image both sides keep using (VR mirrors, some tools): its mode is what makes it work.
bool Shared(VkPresentModeKHR mode) {
    return mode == VK_PRESENT_MODE_SHARED_DEMAND_REFRESH_KHR || mode == VK_PRESENT_MODE_SHARED_CONTINUOUS_REFRESH_KHR;
}

} // namespace

bool Without(const void* next, VkStructureType type, Copies& copies, const void*& out) {
    out = next;
    const auto* gone = FindIn<VkBaseInStructure>(next, type);
    if (!gone) return true;
    for (auto* at = static_cast<const VkBaseInStructure*>(next); at != gone; at = at->pNext) if (!SizeOf(at->sType)) return false;
    VkBaseInStructure* before = nullptr;
    const void* first = gone->pNext;
    for (auto* at = static_cast<const VkBaseInStructure*>(next); at != gone; at = at->pNext) {
        auto& copy = copies.emplace_back(SizeOf(at->sType));
        std::memcpy(copy.data(), at, copy.size());
        auto* mine = reinterpret_cast<VkBaseInStructure*>(copy.data());
        if (before) before->pNext = mine;
        else first = mine;
        before = mine;
    }
    if (before) before->pNext = gone->pNext;
    out = first;
    return true;
}

bool Ask::Due(bool wrong, uint64_t nowMs) {
    if (!wrong) { *this = Ask{}; return false; }
    if (!m_next) m_next = nowMs + 1000;
    if (m_asked >= 3 || nowMs < m_next) return false;
    ++m_asked;
    m_next = nowMs + 4000;
    return true;
}

void Chains::Plan(const VkSwapchainCreateInfoKHR& game, bool whole, Making& making) {
    making.info = game;
    making.game = game.presentMode;
    making.wanted = whole;
    const auto* modes = FindIn<VkSwapchainPresentModesCreateInfoEXT>(game.pNext, kModes);
    if (modes) making.switches = std::find(modes->pPresentModes, modes->pPresentModes + modes->presentModeCount, VK_PRESENT_MODE_FIFO_KHR) != modes->pPresentModes + modes->presentModeCount;
    if (!whole || making.switches || game.presentMode == VK_PRESENT_MODE_FIFO_KHR || Shared(game.presentMode)) return;
    if (modes) {
        const void* rest = nullptr;
        if (!Without(game.pNext, kModes, making.copies, rest)) return;
        making.info.pNext = rest;
        making.stripped = true;
    }
    making.info.presentMode = VK_PRESENT_MODE_FIFO_KHR;
    making.changed = true;
}

Chains::Chain* Chains::Find(VkSwapchainKHR chain) {
    for (Chain& c : m_chains) if (c.handle == chain) return &c;
    return nullptr;
}

void Chains::Made(VkSwapchainKHR chain, const Making& making, bool refused) {
    Chain c;
    c.handle = chain;
    c.game = making.game;
    c.made = refused ? making.game : making.info.presentMode;
    c.switches = making.switches;
    c.stripped = making.stripped && !refused;
    c.wanted = making.wanted;
    const std::lock_guard hold(m_lock);
    std::erase_if(m_chains, [&](const Chain& old) { return old.handle == chain; });
    m_chains.push_back(c);
}

void Chains::Forget(VkSwapchainKHR chain) {
    const std::lock_guard hold(m_lock);
    std::erase_if(m_chains, [&](const Chain& c) { return c.handle == chain; });
}

Chains::Can Chains::Whole(VkSwapchainKHR chain) const {
    const std::lock_guard hold(m_lock);
    const Chain* c = const_cast<Chains*>(this)->Find(chain);
    if (!c) return Can::FromTheStart;   // Made before Flatline came.
    if (c->switches || c->made == VK_PRESENT_MODE_FIFO_KHR) return Can::Yes;
    return c->wanted || Shared(c->game) ? Can::No : Can::FromTheStart;
}

// Its presents can't be changed: the game's own mode from here on (Can::No).
void Chains::LeaveAlone(Chain& c) {
    if (!c.switches) return;
    c.made = c.game;
    c.switches = false;
    c.wanted = true;
}

const VkPresentInfoKHR* Chains::Present(const VkPresentInfoKHR* game, bool whole, Presenting& presenting) {
    if (!game || !game->pSwapchains) return game;
    const std::lock_guard hold(m_lock);
    if (game->swapchainCount != 1) {   // Several windows at once: their modes are left to the game.
        for (uint32_t i = 0; i < game->swapchainCount; ++i) if (Chain* const c = Find(game->pSwapchains[i])) LeaveAlone(*c);
        return game;
    }
    Chain* const c = Find(game->pSwapchains[0]);
    if (!c || (!c->switches && !c->stripped)) return game;
    const auto* named = FindIn<VkSwapchainPresentModeInfoEXT>(game->pNext, kMode);
    if (named && named->pPresentModes) c->game = named->pPresentModes[0];
    const void* rest = nullptr;
    if (c->stripped) {
        if (!named || !Without(game->pNext, kMode, presenting.copies, rest)) return game;
        presenting.info = *game;
        presenting.info.pNext = rest;
        return &presenting.info;
    }
    const VkPresentModeKHR now = whole ? VK_PRESENT_MODE_FIFO_KHR : c->game;
    // The game's own present does it: it names this mode, or names none and the one in force stays.
    if ((named ? c->game : c->made) == now) { c->made = now; return game; }
    if (!Without(game->pNext, kMode, presenting.copies, rest)) {
        LeaveAlone(*c);
        return game;
    }
    presenting.now = now;
    presenting.mode.sType = kMode;
    presenting.mode.pNext = rest;
    presenting.mode.swapchainCount = 1;
    presenting.mode.pPresentModes = &presenting.now;
    presenting.info = *game;
    presenting.info.pNext = &presenting.mode;
    c->made = now;
    return &presenting.info;
}

bool Chains::AskForNew(VkSwapchainKHR chain, bool whole, uint64_t nowMs) {
    const std::lock_guard hold(m_lock);
    Chain* const c = Find(chain);
    if (!c || c->switches) return false;
    const bool wrong = whole ? c->made != VK_PRESENT_MODE_FIFO_KHR && !c->wanted && !Shared(c->game) : c->made != c->game;
    return c->ask.Due(wrong, nowMs);
}

} // namespace flatline::presentmode
