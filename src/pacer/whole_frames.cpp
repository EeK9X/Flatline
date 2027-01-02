#include "pacer/whole_frames.h"

#include <atomic>

#include "core/pacer_protocol.h"
#include "core/tear_hide.h"
#include "pacer/motion_loop.h"

namespace flatline::whole {

namespace core = spikebuster::core;

namespace {

std::atomic<Now> g_now{Now::Undecided};
std::atomic<bool> g_d3d9Refused{false};
// The swap chain under a Direct3D game, and when it last presented.
std::atomic<uint64_t> g_under{0};
std::atomic<ULONGLONG> g_underMs{0};

} // namespace

bool Wanted() {
    const auto* block = motion::HostInfo().block;
    return block && block->tearHide == static_cast<int32_t>(core::TearHideWay::WholeFrames) && g_now.load(std::memory_order_relaxed) != Now::LeftAlone;
}

void Say(Now now) { g_now.store(now, std::memory_order_relaxed); }
bool InUse() { return g_now.load(std::memory_order_relaxed) == Now::InUse; }

D3DPRESENT_PARAMETERS* D3D9Parameters(D3DPRESENT_PARAMETERS* game, bool group, D3DPRESENT_PARAMETERS& copy) {
    if (!game || group || game->Windowed || game->PresentationInterval != D3DPRESENT_INTERVAL_IMMEDIATE || !Wanted()) return game;
    copy = *game;
    copy.PresentationInterval = D3DPRESENT_INTERVAL_ONE;
    return &copy;
}

void D3D9Refused() { g_d3d9Refused = true; }

Can D3D9(IDirect3DDevice9* device, IDirect3DSwapChain9* chain) {
    if (GetTickCount64() - g_underMs.load(std::memory_order_relaxed) < 500) return VulkanChains().Whole((VkSwapchainKHR)g_under.load(std::memory_order_relaxed));
    IDirect3DSwapChain9* own = nullptr;
    if (!chain && device && SUCCEEDED(device->GetSwapChain(0, &own))) chain = own;
    D3DPRESENT_PARAMETERS now{};
    const bool known = chain && SUCCEEDED(chain->GetPresentParameters(&now));
    const struct Done { IDirect3DSwapChain9* own; ~Done() { if (own) own->Release(); } } done{own};
    if (!known) return Can::No;
    if (now.Windowed || now.PresentationInterval != D3DPRESENT_INTERVAL_IMMEDIATE) return Can::Yes;
    if (g_d3d9Refused) return Can::No;
    // One for several displays is left alone (D3D9Parameters), at every start.
    IDirect3DDevice9* owner = nullptr;
    if (!device && SUCCEEDED(chain->GetDevice(&owner))) device = owner;
    D3DDEVICE_CREATION_PARAMETERS made{};
    const bool group = !device || FAILED(device->GetCreationParameters(&made)) || (made.BehaviorFlags & D3DCREATE_ADAPTERGROUP_DEVICE);
    if (owner) owner->Release();
    return group ? Can::No : Can::FromTheStart;
}

presentmode::Chains& VulkanChains() {
    static presentmode::Chains& chains = *new presentmode::Chains;   // A game may still present while it closes.
    return chains;
}

VkResult AfterVulkanPresent(const VkPresentInfoKHR* info, VkResult result, bool direct3D) {
    if (!info || info->swapchainCount != 1 || !info->pSwapchains) return result;
    if (direct3D) {
        g_under.store((uint64_t)info->pSwapchains[0], std::memory_order_relaxed);
        g_underMs.store(GetTickCount64(), std::memory_order_relaxed);
    }
    if (result != VK_SUCCESS) return result;
    const bool wanted = Wanted();
    if (wanted && !InUse()) return result;   // The display is being looked at: nothing is made again for that.
    if (!VulkanChains().AskForNew(info->pSwapchains[0], wanted, GetTickCount64())) return result;
    if (info->pResults) info->pResults[0] = VK_SUBOPTIMAL_KHR;
    return VK_SUBOPTIMAL_KHR;
}

} // namespace flatline::whole
