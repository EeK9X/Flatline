// Motion clarity in Vulkan games (2.25): which extensions Flatline adds to the game's device, so that the game's frames go
// straight to Flatline's own window.
#pragma once

#include <algorithm>
#include <string_view>
#include <vector>

namespace spikebuster::core {

struct VulkanSharingPlan {
    bool images = false;   // Possible, with these extensions added. Else the frames go through the PC's memory.
    bool fence = false;    // And nobody waits for the graphics card.
    std::vector<const char*> add;
};

// `game`: the extensions the game turns on. `offered`: the graphics card's.
inline VulkanSharingPlan PlanVulkanSharing(const std::vector<std::string_view>& game, const std::vector<std::string_view>& offered) {
    const auto in = [](const std::vector<std::string_view>& list, std::string_view name) { return std::find(list.begin(), list.end(), name) != list.end(); };
    VulkanSharingPlan plan;
    if (!in(game, "VK_KHR_swapchain")) return plan;   // Nothing it shows comes from this device.
    // The one that does it, then what it builds on: part of Vulkan since 1.1, so a card may no longer name those.
    const auto add = [&](const char* name, std::initializer_list<const char*> base) {
        if (!in(game, name) && !in(offered, name)) return false;
        if (!in(game, name)) plan.add.push_back(name);
        for (const char* b : base) if (!in(game, b) && in(offered, b) && !in(std::vector<std::string_view>(plan.add.begin(), plan.add.end()), b)) plan.add.push_back(b);
        return true;
    };
    plan.images = add("VK_KHR_external_memory_win32", {"VK_KHR_external_memory", "VK_KHR_get_memory_requirements2", "VK_KHR_dedicated_allocation"});
    const auto images = plan.add;
    plan.fence = plan.images && add("VK_KHR_external_semaphore_win32", {"VK_KHR_external_semaphore"}) && add("VK_KHR_timeline_semaphore", {});
    if (!plan.fence) plan.add = images;
    return plan;
}

} // namespace spikebuster::core
