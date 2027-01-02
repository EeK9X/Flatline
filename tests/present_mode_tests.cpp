// Whole frames in Vulkan (pacer/present_mode.h): what a game's swap chains and presents are changed to, and when the game
// is asked for a new swap chain.
#include "check.h"

#include "pacer/present_mode.h"

using namespace flatline::presentmode;

namespace {
constexpr auto kFifo = VK_PRESENT_MODE_FIFO_KHR;
constexpr auto kNow = VK_PRESENT_MODE_IMMEDIATE_KHR;
constexpr auto kMailbox = VK_PRESENT_MODE_MAILBOX_KHR;

VkSwapchainKHR Handle(uintptr_t n) { return (VkSwapchainKHR)n; }

VkSwapchainCreateInfoKHR Game(VkPresentModeKHR mode, const void* next = nullptr) {
    VkSwapchainCreateInfoKHR info{};
    info.sType = VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR;
    info.pNext = next;
    info.presentMode = mode;
    return info;
}

struct OnePresent {
    VkSwapchainKHR chain;
    VkPresentInfoKHR info{};
    explicit OnePresent(VkSwapchainKHR c, const void* next = nullptr) : chain(c) {
        info.sType = VK_STRUCTURE_TYPE_PRESENT_INFO_KHR;
        info.pNext = next;
        info.swapchainCount = 1;
        info.pSwapchains = &chain;
    }
};

// The mode a present names; VK_PRESENT_MODE_MAX_ENUM_KHR: none.
VkPresentModeKHR Named(const VkPresentInfoKHR* info) {
    for (auto* at = static_cast<const VkBaseInStructure*>(info->pNext); at; at = at->pNext)
        if (at->sType == VK_STRUCTURE_TYPE_SWAPCHAIN_PRESENT_MODE_INFO_EXT) return reinterpret_cast<const VkSwapchainPresentModeInfoEXT*>(at)->pPresentModes[0];
    return VK_PRESENT_MODE_MAX_ENUM_KHR;
}

struct Modes {
    std::vector<VkPresentModeKHR> list;
    VkSwapchainPresentModesCreateInfoEXT info{};
    explicit Modes(std::vector<VkPresentModeKHR> l) : list(std::move(l)) {
        info.sType = VK_STRUCTURE_TYPE_SWAPCHAIN_PRESENT_MODES_CREATE_INFO_EXT;
        info.presentModeCount = static_cast<uint32_t>(list.size());
        info.pPresentModes = list.data();
    }
};
struct Mode {
    VkPresentModeKHR mode;
    VkSwapchainPresentModeInfoEXT info{};
    explicit Mode(VkPresentModeKHR m, const void* next = nullptr) : mode(m) {
        info.sType = VK_STRUCTURE_TYPE_SWAPCHAIN_PRESENT_MODE_INFO_EXT;
        info.pNext = next;
        info.swapchainCount = 1;
        info.pPresentModes = &mode;
    }
};
} // namespace

TEST(ASwapChainMadeWhileWholeFramesAreWantedWaitsForTheRefresh) {
    for (const auto mode : {kNow, kMailbox, VK_PRESENT_MODE_FIFO_RELAXED_KHR}) {
        Chains chains;
        Chains::Making making;
        Chains::Plan(Game(mode), true, making);
        CHECK(making.changed && making.info.presentMode == kFifo);
        chains.Made(Handle(1), making, false);
        CHECK(chains.Whole(Handle(1)) == Chains::Can::Yes);
        CHECK(!chains.AskForNew(Handle(1), true, 100'000));
    }
}

TEST(ASwapChainIsLeftAloneWhenNobodyAsksOrItIsFineAlready) {
    Chains::Making off, same, shared;
    Chains::Plan(Game(kNow), false, off);
    CHECK(!off.changed && off.info.presentMode == kNow);
    Chains::Plan(Game(kFifo), true, same);
    CHECK(!same.changed);
    Chains::Plan(Game(VK_PRESENT_MODE_SHARED_DEMAND_REFRESH_KHR), true, shared);
    CHECK(!shared.changed);
    Chains chains;
    chains.Made(Handle(1), shared, false);
    CHECK(chains.Whole(Handle(1)) == Chains::Can::No);
    CHECK(!chains.AskForNew(Handle(1), true, 100'000) && !chains.AskForNew(Handle(1), true, 200'000));
}

TEST(AGameWithAnOlderSwapChainIsAskedForANewOneThreeTimesAtMost) {
    Chains chains;
    Chains::Making making;
    Chains::Plan(Game(kNow), false, making);
    chains.Made(Handle(1), making, false);
    CHECK(chains.Whole(Handle(1)) == Chains::Can::FromTheStart);
    CHECK(!chains.AskForNew(Handle(1), false, 1000));
    int asked = 0;
    uint64_t first = 0;
    for (uint64_t ms = 2000; ms < 60'000; ms += 16) if (chains.AskForNew(Handle(1), true, ms)) { ++asked; if (!first) first = ms; }
    CHECK_EQ(asked, 3);
    CHECK(first >= 3000 && first < 3050);
    // It makes one, which waits for the refresh. Turned off, the game is asked for one of its own again.
    Chains::Making again;
    Chains::Plan(Game(kNow), true, again);
    chains.Forget(Handle(1));
    chains.Made(Handle(2), again, false);
    CHECK(!chains.AskForNew(Handle(2), true, 61'000));
    CHECK(!chains.AskForNew(Handle(2), false, 62'000));
    CHECK(chains.AskForNew(Handle(2), false, 63'001));
}

TEST(ASwapChainTheDriverRefusedStaysTheGamesAndIsNotAskedFor) {
    Chains chains;
    Chains::Making making;
    Chains::Plan(Game(kNow), true, making);
    chains.Made(Handle(1), making, true);
    CHECK(chains.Whole(Handle(1)) == Chains::Can::No);
    for (uint64_t ms = 0; ms < 20'000; ms += 500) CHECK(!chains.AskForNew(Handle(1), true, ms));
}

TEST(OneFromBeforeFlatlineCameNeedsTheGamesNextStart) {
    Chains chains;
    CHECK(chains.Whole(Handle(7)) == Chains::Can::FromTheStart);
    CHECK(!chains.AskForNew(Handle(7), true, 100'000));
    OnePresent present(Handle(7));
    Chains::Presenting p;
    CHECK(chains.Present(&present.info, true, p) == &present.info);
}

TEST(AGameThatSwitchesModesWithEachPresentIsSwitchedThatWay) {
    Chains chains;
    const Modes modes({kNow, kFifo});
    Chains::Making making;
    Chains::Plan(Game(kNow, &modes.info), true, making);
    CHECK(!making.changed);
    chains.Made(Handle(1), making, false);
    CHECK(chains.Whole(Handle(1)) == Chains::Can::Yes);
    const Mode mode(kNow);
    const OnePresent named(Handle(1), &mode.info), plain(Handle(1));
    const auto shown = [&](const OnePresent& present, bool whole) { Chains::Presenting p; return Named(chains.Present(&present.info, whole, p)); };
    CHECK(shown(named, true) == kFifo);
    CHECK(mode.mode == kNow && mode.info.pPresentModes == &mode.mode);   // The game's own memory stays as it was.
    CHECK(shown(named, false) == kNow);
    // A game that names a mode only when it changes: told once, and told back once.
    CHECK(shown(plain, true) == kFifo);
    CHECK(shown(plain, true) == VK_PRESENT_MODE_MAX_ENUM_KHR);
    CHECK(shown(plain, false) == kNow);
    CHECK(shown(plain, false) == VK_PRESENT_MODE_MAX_ENUM_KHR);
    CHECK(!chains.AskForNew(Handle(1), true, 100'000));
}

TEST(AListOfModesWithoutTheRefreshIsTakenOutOfTheSwapChainAndItsPresents) {
    Chains chains;
    VkSwapchainPresentScalingCreateInfoEXT scaling{};
    scaling.sType = VK_STRUCTURE_TYPE_SWAPCHAIN_PRESENT_SCALING_CREATE_INFO_EXT;
    scaling.scalingBehavior = 2;
    Modes modes({kNow, kMailbox});
    VkImageFormatListCreateInfo formats{};
    formats.sType = VK_STRUCTURE_TYPE_IMAGE_FORMAT_LIST_CREATE_INFO;
    formats.viewFormatCount = 5;
    scaling.pNext = &modes.info;
    modes.info.pNext = &formats;
    Chains::Making making;
    Chains::Plan(Game(kNow, &scaling), true, making);
    CHECK(making.changed && making.info.presentMode == kFifo);
    const auto* first = static_cast<const VkSwapchainPresentScalingCreateInfoEXT*>(making.info.pNext);
    CHECK(first != &scaling && first->sType == scaling.sType && first->scalingBehavior == 2 && first->pNext == &formats);
    CHECK(scaling.pNext == &modes.info);
    chains.Made(Handle(1), making, false);
    VkPresentIdKHR id{};
    id.sType = VK_STRUCTURE_TYPE_PRESENT_ID_KHR;
    Mode mode(kNow);
    id.pNext = &mode.info;
    const OnePresent present(Handle(1), &id);
    Chains::Presenting p;
    const auto* out = chains.Present(&present.info, true, p);
    CHECK(Named(out) == VK_PRESENT_MODE_MAX_ENUM_KHR && static_cast<const VkBaseInStructure*>(out->pNext)->sType == VK_STRUCTURE_TYPE_PRESENT_ID_KHR);
}

TEST(SomethingFlatlineDoesNotKnowBeforeTheListIsLeftAlone) {
    Modes modes({kNow});
    VkBaseInStructure unknown{static_cast<VkStructureType>(1999999999), reinterpret_cast<const VkBaseInStructure*>(&modes.info)};
    Chains::Making making;
    Chains::Plan(Game(kNow, &unknown), true, making);
    CHECK(!making.changed && making.info.pNext == &unknown && making.info.presentMode == kNow);
    Chains chains;
    chains.Made(Handle(1), making, false);
    CHECK(chains.Whole(Handle(1)) == Chains::Can::No);
}

TEST(SeveralWindowsInOnePresentAreLeftToTheGame) {
    Chains chains;
    const Modes modes({kNow, kFifo});
    for (int i = 1; i <= 2; ++i) {
        Chains::Making making;
        Chains::Plan(Game(kNow, &modes.info), true, making);
        chains.Made(Handle(i), making, false);
    }
    const VkSwapchainKHR both[]{Handle(1), Handle(2)};
    VkPresentInfoKHR info{};
    info.sType = VK_STRUCTURE_TYPE_PRESENT_INFO_KHR;
    info.swapchainCount = 2;
    info.pSwapchains = both;
    Chains::Presenting p;
    CHECK(chains.Present(&info, true, p) == &info);
    CHECK(chains.Whole(Handle(1)) == Chains::Can::No && chains.Whole(Handle(2)) == Chains::Can::No);
    CHECK(!chains.AskForNew(Handle(1), true, 100'000));
}
