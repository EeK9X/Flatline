#include "overlay_block.h"

#include <algorithm>
#include <cwctype>

namespace spikebuster::core {
namespace {

bool Has(const std::wstring& text, const wchar_t* part) { return text.find(part) != std::wstring::npos; }

} // namespace

const std::vector<BlockableOverlay>& BlockableOverlays() {
    static const std::vector<BlockableOverlay> list{
        {OverlayId::SteamOverlay, L"The Steam overlay, Steam's FPS counter and Steam Input controller settings stop working in games."},
        {OverlayId::DiscordOverlay, L"Discord's in-game overlay stops. Voice chat still works."},
        {OverlayId::Rtss, L"RTSS's on-screen display and frame limiter stop working in games, and so does MSI Afterburner's overlay."},
        {OverlayId::ObsCapture, L"OBS Game Capture stops. Window Capture and Display Capture still work."},
        {OverlayId::EpicOverlay, L"The Epic overlay stops. A few Epic games may not start without it: allow it again if one doesn't."},
        {OverlayId::EaOverlay, L"The EA app overlay stops. A few EA games may not start without it: allow it again if one doesn't."},
        {OverlayId::UbisoftOverlay, L"The Ubisoft Connect overlay stops. A few Ubisoft games may not start without it: allow it again if one doesn't."},
        {OverlayId::GogOverlay, L"GOG Galaxy's overlay stops."},
        {OverlayId::Overwolf, L"Overwolf apps stop showing in games."},
    };
    return list;
}

const BlockableOverlay* FindBlockable(OverlayId id) {
    for (const auto& b : BlockableOverlays())
        if (b.id == id) return &b;
    return nullptr;
}

std::optional<OverlayId> BlockableFromPath(const std::wstring& pathLower) {
    if (pathLower.size() < 4 || pathLower.compare(pathLower.size() - 4, 4, L".dll") != 0) return std::nullopt;
    // Windows' own folders and driver files are never touched.
    if (Has(pathLower, L"\\windows\\") || Has(pathLower, L"\\driverstore\\") || Has(pathLower, L"\\system32\\") || Has(pathLower, L"\\syswow64\\"))
        return std::nullopt;
    const auto id = OverlayFromModulePath(pathLower, L"");
    if (!id || !FindBlockable(*id)) return std::nullopt;
    return id;
}

const std::vector<OverlaySearchRoot>& OverlaySearchRoots() {
    static const std::vector<OverlaySearchRoot> roots{
        {4, L"", 0},                                            // Steam: GameOverlayRenderer64.dll, the Vulkan layer.
        {1, L"RivaTuner Statistics Server", 1},
        {2, L"Discord", 6},                                     // app-1.0.x\modules\discord_hook-1\discord_hook\<n>\DiscordHook64.dll
        {2, L"DiscordPTB", 6},
        {2, L"DiscordCanary", 6},
        {0, L"obs-studio\\data\\obs-plugins\\win-capture", 0},
        {3, L"obs-studio-hook", 0},                             // OBS 30 and newer load the hook from here.
        {1, L"Epic Games\\Launcher\\Portal\\Extras\\Overlay", 1},   // Not the games' own folders.
        {1, L"Epic Games\\Epic Online Services", 4},
        {0, L"Electronic Arts\\EA Desktop", 3},
        {1, L"Ubisoft\\Ubisoft Game Launcher", 0},
        {1, L"GOG Galaxy", 2},
        {1, L"Overwolf", 2},
    };
    return roots;
}

bool IsFlatlineBlockEntry(int aceType, unsigned mask, int aceFlags, const std::wstring& sid) {
    return aceType == 1 && mask == kFileExecute && (aceFlags & 0x10) == 0 && sid == L"S-1-5-4";
}

std::vector<std::wstring> ParseBlockedFiles(const std::wstring& text) {
    std::vector<std::wstring> files;
    size_t start = 0;
    while (start <= text.size()) {
        size_t end = text.find(L'|', start);
        if (end == std::wstring::npos) end = text.size();
        std::wstring item = text.substr(start, end - start);
        while (!item.empty() && std::iswspace(item.back())) item.pop_back();
        while (!item.empty() && std::iswspace(item.front())) item.erase(item.begin());
        if (!item.empty()) {
            std::wstring lower = item;
            for (auto& c : lower) c = static_cast<wchar_t>(std::towlower(c));
            const bool seen = std::any_of(files.begin(), files.end(), [&](const std::wstring& f) {
                std::wstring l = f;
                for (auto& c : l) c = static_cast<wchar_t>(std::towlower(c));
                return l == lower;
            });
            if (!seen) files.push_back(item);
        }
        start = end + 1;
    }
    return files;
}

std::wstring FormatBlockedFiles(const std::vector<std::wstring>& files) {
    std::wstring text;
    for (const auto& f : files) {
        if (f.empty() || f.find(L'|') != std::wstring::npos) continue;
        text += (text.empty() ? L"" : L"|") + f;
    }
    return text;
}

} // namespace spikebuster::core
