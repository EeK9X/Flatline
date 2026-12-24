#include "overlays.h"

#include "frame_gen.h"
#include "hdr.h"

#include <cmath>
#include <cwchar>
#include <cwctype>

namespace spikebuster::core {
namespace {

bool Starts(const std::wstring& text, const wchar_t* prefix) { return text.rfind(prefix, 0) == 0; }
bool Has(const std::wstring& text, const wchar_t* part) { return text.find(part) != std::wstring::npos; }

struct NameMap { const wchar_t* name; OverlayId id; };

constexpr NameMap kProcesses[]{
    {L"rtss.exe", OverlayId::Rtss},
    {L"msiafterburner.exe", OverlayId::Afterburner},
    {L"skif.exe", OverlayId::SpecialK},
    {L"losslessscaling.exe", OverlayId::LosslessScaling},
    {L"gamebar.exe", OverlayId::GameBar},
    {L"overwolf.exe", OverlayId::Overwolf},
    {L"medal.exe", OverlayId::Medal},
    {L"wallpaper32.exe", OverlayId::WallpaperEngine},
    {L"wallpaper64.exe", OverlayId::WallpaperEngine},
    {L"nahimicsvc64.exe", OverlayId::Nahimic},
    {L"nahimicsvc32.exe", OverlayId::Nahimic},
    {L"oledtextfix.exe", OverlayId::OledTextFix},
    {L"puretype.exe", OverlayId::PureType},
    {L"mactray.exe", OverlayId::MacType},
    {L"macloader.exe", OverlayId::MacType},
    {L"macloader64.exe", OverlayId::MacType},
};

// Apps whose own window can sit over a game. Discord and the NVIDIA app run
// all the time, so they count only when their window is actually over it.
constexpr NameMap kWindowProcesses[]{
    {L"discord.exe", OverlayId::DiscordOverlay},
    {L"discordptb.exe", OverlayId::DiscordOverlay},
    {L"discordcanary.exe", OverlayId::DiscordOverlay},
    {L"nvidia overlay.exe", OverlayId::NvidiaOverlay},
    {L"gamebar.exe", OverlayId::GameBar},
    {L"xboxgamebarwidgets.exe", OverlayId::GameBar},
    {L"overwolf.exe", OverlayId::Overwolf},
    {L"medal.exe", OverlayId::Medal},
    {L"oledtextfix.exe", OverlayId::OledTextFix},   // Its corrected copy of the screen, drawn over everything.
};

constexpr NameMap kModules[]{
    {L"rtsshooks64.dll", OverlayId::Rtss},
    {L"rtsshooks.dll", OverlayId::Rtss},
    {L"gameoverlayrenderer64.dll", OverlayId::SteamOverlay},
    {L"gameoverlayrenderer.dll", OverlayId::SteamOverlay},
    {L"discordhook64.dll", OverlayId::DiscordOverlay},
    {L"discordhook.dll", OverlayId::DiscordOverlay},
    {L"graphics-hook64.dll", OverlayId::ObsCapture},
    {L"graphics-hook32.dll", OverlayId::ObsCapture},
    {L"reshade64.dll", OverlayId::Reshade},
    {L"reshade32.dll", OverlayId::Reshade},
    {L"reshade.dll", OverlayId::Reshade},
    {L"specialk64.dll", OverlayId::SpecialK},
    {L"specialk32.dll", OverlayId::SpecialK},
    {L"nahimicosd.dll", OverlayId::Nahimic},
    {L"nahimicmsiosd.dll", OverlayId::Nahimic},
    // 1.47: the rest of the common overlays, their Vulkan layers and Steam's shader recorder.
    {L"rtssvklayer64.dll", OverlayId::Rtss},
    {L"rtssvklayer32.dll", OverlayId::Rtss},
    {L"steamoverlayvulkanlayer64.dll", OverlayId::SteamOverlay},
    {L"steamoverlayvulkanlayer.dll", OverlayId::SteamOverlay},
    {L"steamfossilizevulkanlayer64.dll", OverlayId::SteamFossilize},
    {L"steamfossilizevulkanlayer.dll", OverlayId::SteamFossilize},
    {L"discordhook32.dll", OverlayId::DiscordOverlay},
    {L"discordoverlay.dll", OverlayId::DiscordOverlay},
    {L"obs-vulkan64.dll", OverlayId::ObsCapture},
    {L"obs-vulkan32.dll", OverlayId::ObsCapture},
    {L"eosovh-win64-shipping.dll", OverlayId::EpicOverlay},
    {L"eosovh-win32-shipping.dll", OverlayId::EpicOverlay},
    {L"igo64.dll", OverlayId::EaOverlay},
    {L"igo32.dll", OverlayId::EaOverlay},
    {L"galaxyoverlay.dll", OverlayId::GogOverlay},
    {L"overlay_mediator_x64_release.dll", OverlayId::GogOverlay},
    {L"overlay_mediator_win32_release.dll", OverlayId::GogOverlay},
    {L"ow-graphics-hook64.dll", OverlayId::Overwolf},
    {L"ow-graphics-hook32.dll", OverlayId::Overwolf},
    {L"ow-graphics-vulkan.dll", OverlayId::Overwolf},
    {L"ow-vulkan-overlay64.dll", OverlayId::Overwolf},
    {L"ow-vulkan-overlay32.dll", OverlayId::Overwolf},
    {L"nvspcap64.dll", OverlayId::NvidiaCapture},
    {L"nvspcap.dll", OverlayId::NvidiaCapture},
    {L"amdihk64.dll", OverlayId::AmdOverlay},
    {L"amdihk32.dll", OverlayId::AmdOverlay},
    {L"amddvr64.dll", OverlayId::AmdOverlay},
    {L"puretype.dll", OverlayId::PureType},
    {L"puretype64.dll", OverlayId::PureType},
    {L"puretype32.dll", OverlayId::PureType},
    {L"mactype.dll", OverlayId::MacType},
    {L"mactype64.dll", OverlayId::MacType},
};

struct SensorApp { const wchar_t* exe; const wchar_t* name; };
constexpr SensorApp kSensorApps[]{
    {L"icue.exe", L"iCUE"},
    {L"icuedevicepluginhost.exe", L"iCUE"},
    {L"corsair.service.exe", L"iCUE"},   // 1.48: iCUE's background service.
    {L"armourycrate.exe", L"Armoury Crate"},
    {L"armourycrate.service.exe", L"Armoury Crate"},
    {L"lightingservice.exe", L"ASUS Aura"},
    {L"signalrgb.exe", L"SignalRGB"},
    {L"openrgb.exe", L"OpenRGB"},
    {L"ledkeeper2.exe", L"MSI Mystic Light"},
    {L"msi.centralserver.exe", L"MSI Center"},
    {L"rgbfusion.exe", L"RGB Fusion"},
    {L"gvledservices.exe", L"RGB Fusion"},
    {L"nzxt cam.exe", L"NZXT CAM"},
    {L"lghub_agent.exe", L"Logitech G HUB"},
    {L"razercentralservice.exe", L"Razer Synapse"},
    {L"steelseriesgg.exe", L"SteelSeries GG"},
};

constexpr const wchar_t* kProxyNames[]{
    L"dxgi.dll", L"d3d9.dll", L"d3d10.dll", L"d3d11.dll", L"d3d12.dll", L"opengl32.dll", L"dinput8.dll",
    L"ddraw.dll", L"winmm.dll", L"version.dll", L"nvngx.dll",
};

template <size_t N>
std::optional<OverlayId> Find(const NameMap (&map)[N], const std::wstring& name) {
    for (const auto& entry : map)
        if (name == entry.name) return entry.id;
    return std::nullopt;
}

const wchar_t* kRtssSteps =
    L"In RTSS, click Add (+) at the bottom left and pick this game's .exe. Then either:\n"
    L"\u2022 Set its Framerate limit to 0, or\n"
    L"\u2022 Set Application detection level to None, so RTSS leaves this game alone\n"
    L"RTSS can keep running.";
const wchar_t* kAfterburnerSteps =
    L"\n\nAfterburner starts RTSS and reopens it if it's closed, so closing RTSS won't stick. To stop Afterburner starting it, "
    L"open Afterburner Settings:\n"
    L"\u2022 Monitoring: untick \"Show in On-Screen Display\" for every item\n"
    L"\u2022 Turn off its on-screen display, screen capture, video capture and benchmark hotkeys\n"
    L"Your undervolt profile doesn't need RTSS.";

std::wstring WindowSteps(OverlayId id) {
    switch (id) {
    case OverlayId::DiscordOverlay: return L"Discord > User Settings > Game Overlay > turn off \"Enable in-game overlay\".";
    case OverlayId::NvidiaOverlay: return L"Press Alt+Z to close it, or NVIDIA app > Settings > Features > turn off NVIDIA Overlay.";
    case OverlayId::GameBar: return L"Press Win+G to close Game Bar's widgets.";
    case OverlayId::Overwolf: return L"Close the Overwolf app's in-game window, or turn off its overlay for this game in Overwolf's settings.";
    case OverlayId::Medal: return L"Medal > Settings > Overlay > turn off the in-game overlay.";
    case OverlayId::OledTextFix:
        return L"Press Ctrl+Alt+F to pause OLEDTextFix while you play, and keep its \"Pause for fullscreen games/video\" option on.";
    default: return {};
    }
}

} // namespace

std::wstring OverlayName(OverlayId id) {
    switch (id) {
    case OverlayId::Rtss: return L"RTSS";
    case OverlayId::Afterburner: return L"Afterburner";
    case OverlayId::SpecialK: return L"Special K";
    case OverlayId::LosslessScaling: return L"Lossless Scaling";
    case OverlayId::SteamOverlay: return L"Steam overlay";
    case OverlayId::DiscordOverlay: return L"Discord overlay";
    case OverlayId::NvidiaOverlay: return L"NVIDIA overlay";
    case OverlayId::GameBar: return L"Xbox Game Bar";
    case OverlayId::ObsCapture: return L"OBS game capture";
    case OverlayId::Reshade: return L"ReShade";
    case OverlayId::OptiScaler: return L"OptiScaler";
    case OverlayId::Overwolf: return L"Overwolf";
    case OverlayId::Medal: return L"Medal";
    case OverlayId::WallpaperEngine: return L"Wallpaper Engine";
    case OverlayId::Nahimic: return L"Nahimic";
    case OverlayId::EpicOverlay: return L"Epic Games overlay";
    case OverlayId::EaOverlay: return L"EA app overlay";
    case OverlayId::UbisoftOverlay: return L"Ubisoft Connect overlay";
    case OverlayId::GogOverlay: return L"GOG Galaxy overlay";
    case OverlayId::NvidiaCapture: return L"NVIDIA capture";
    case OverlayId::AmdOverlay: return L"AMD overlay";
    case OverlayId::SteamFossilize: return L"Steam shader recording";
    case OverlayId::FaultTolerantHeap: return L"Windows crash checks";
    case OverlayId::GameModeList: return L"Game Mode";
    case OverlayId::SensorApps: return L"Background sensor apps";
    case OverlayId::OledTextFix: return L"OLEDTextFix";
    case OverlayId::PureType: return L"PureType";
    case OverlayId::MacType: return L"MacType";
    case OverlayId::Phosphor: return L"Phosphor";
    }
    return {};
}

std::optional<OverlayId> OverlayFromProcess(const std::wstring& exeLower) { return Find(kProcesses, exeLower); }

std::optional<OverlayId> OverlayFromWindowProcess(const std::wstring& exeLower) { return Find(kWindowProcesses, exeLower); }

bool IsProxyDllName(const std::wstring& fileLower) {
    for (const auto* name : kProxyNames)
        if (fileLower == name) return true;
    return false;
}

std::optional<OverlayId> OverlayFromModule(const std::wstring& fileLower, const std::wstring& productLower) {
    if (const auto id = Find(kModules, fileLower)) return id;
    if (productLower.empty() || !IsProxyDllName(fileLower)) return std::nullopt;
    if (Has(productLower, L"reshade")) return OverlayId::Reshade;
    if (Has(productLower, L"special k")) return OverlayId::SpecialK;
    if (Has(productLower, L"optiscaler")) return OverlayId::OptiScaler;
    return std::nullopt;
}

std::optional<OverlayId> OverlayFromModulePath(const std::wstring& pathLower, const std::wstring& productLower) {
    const auto slash = pathLower.find_last_of(L"\\/");
    const auto file = slash == std::wstring::npos ? pathLower : pathLower.substr(slash + 1);
    if (const auto id = OverlayFromModule(file, productLower)) return id;
    if ((file == L"overlay64.dll" || file == L"overlay32.dll" || file == L"overlay.dll") && Has(pathLower, L"\\ubisoft game launcher\\"))
        return OverlayId::UbisoftOverlay;
    return std::nullopt;
}

std::optional<std::wstring> SensorAppFromProcess(const std::wstring& exeLower) {
    for (const auto& app : kSensorApps)
        if (exeLower == app.exe) return std::wstring(app.name);
    return std::nullopt;
}

bool FossilizeEveryFrame(const std::wstring& block) {
    static const std::wstring key = L"steam_fossilize_pipeline_use_dump_path=";
    size_t start = 0;
    while (start < block.size() && block[start] != L'\0') {
        size_t end = block.find(L'\0', start);
        if (end == std::wstring::npos) end = block.size();
        std::wstring entry = block.substr(start, end - start);
        if (entry.size() > key.size()) {
            std::wstring name = entry.substr(0, key.size());
            for (auto& c : name) c = static_cast<wchar_t>(towlower(c));
            if (name == key && entry.find_first_not_of(L" \t", key.size()) != std::wstring::npos) return true;
        }
        start = end + 1;
    }
    return false;
}

bool FthListsGame(const std::vector<std::wstring>& fthPaths, const std::wstring& gamePath) {
    if (gamePath.empty()) return false;
    std::wstring game = gamePath;
    for (auto& c : game) c = static_cast<wchar_t>(towlower(c));
    for (auto path : fthPaths) {
        for (auto& c : path) c = static_cast<wchar_t>(towlower(c));
        if (path == game) return true;
    }
    return false;
}

bool IsWatchedModuleName(const std::wstring& fileLower) {
    if (Find(kModules, fileLower) || IsProxyDllName(fileLower)) return true;
    if (fileLower == L"overlay64.dll" || fileLower == L"overlay32.dll") return true;   // Ubisoft Connect (1.47), checked by path.
    return Starts(fileLower, L"nvngx_") || Starts(fileLower, L"libxess") || Starts(fileLower, L"amd_fidelityfx") ||
           Starts(fileLower, L"ffx_") || fileLower == L"vulkan-1.dll" || IsPhosphorModuleName(fileLower) ||
           Starts(fileLower, L"sl.") || fileLower == L"nvlowlatencyvk.dll" || fileLower == L"nvunityplugin.dll" ||   // Reflex (1.38).
           IsFrameGenModuleName(fileLower) ||   // NVIDIA Smooth Motion; the rest match above (2.02).
           IsReshadeAddonName(fileLower) || HdrToolFromModule(fileLower).has_value();   // HDR mods (1.41).
}

bool IsPhosphorModuleName(const std::wstring& fileLower) {
    return fileLower == L"phosphor_dx.dll" || fileLower == L"phosphor_dx32.dll" || fileLower == L"phosphor_layer.dll";
}

int RtssLimitFps(int limit, int denominator) {
    if (limit <= 0) return 0;
    if (denominator <= 1) return limit;
    return static_cast<int>(std::lround(static_cast<double>(limit) / denominator));
}

std::wstring PhosphorCostText(int filter, float gpuMs) {
    if (filter < 0) return {};
    if (filter == 0) return L"Phosphor is in this game with its filter off, so it adds nothing.";
    if (!(gpuMs > 0)) return L"Phosphor's CRT filter is on. Its time per frame shows once it has measured a few frames.";
    wchar_t ms[32];
    std::swprintf(ms, 32, gpuMs < 10 ? L"%.2f" : L"%.1f", static_cast<double>(gpuMs));
    return std::wstring(L"Phosphor's CRT filter is on: it adds about ") + ms + L" ms of GPU time per frame.";
}

std::vector<OverlayFinding> AssessOverlays(const OverlayState& s) {
    std::vector<OverlayFinding> out;
    auto seen = [&](OverlayId id) { return s.processes.count(id) || s.modules.count(id); };
    auto add = [&](OverlayId id, OverlayKind kind, std::wstring summary, std::wstring steps, bool closable) {
        out.push_back({id, kind, std::move(summary), std::move(steps), closable});
    };
    const bool afterburner = s.processes.count(OverlayId::Afterburner) > 0;

    // RTSS: a conflict only when it is in this game (or can't be ruled out) and has a limit.
    const bool rtssRunning = s.processes.count(OverlayId::Rtss) > 0;
    const bool rtssInGame = s.modules.count(OverlayId::Rtss) > 0 || (rtssRunning && !s.modulesReadable);
    if (rtssInGame && s.rtssLimitFps != 0) {
        std::wstring summary = s.rtssLimitFps > 0
            ? L"RTSS is also limiting this game to " + std::to_wstring(s.rtssLimitFps) + L" fps, so two limiters fight over each frame."
            : L"RTSS is in this game and may be limiting its frames too, so two limiters could fight over each frame.";
        std::wstring steps = kRtssSteps;
        if (afterburner) steps += kAfterburnerSteps;
        else if (rtssRunning) steps += L"\n\nClosing RTSS also works: its hooks leave the game when the game restarts.";
        add(OverlayId::Rtss, OverlayKind::Conflict, std::move(summary), std::move(steps), rtssRunning && !afterburner);
    } else if (rtssInGame) {
        add(OverlayId::Rtss, OverlayKind::Info, L"RTSS is in this game but isn't limiting frames, so it can stay.", {}, false);
    } else if (rtssRunning) {
        add(OverlayId::Rtss, OverlayKind::Info, L"RTSS is running but hasn't loaded into this game.", {}, false);
    }

    if (seen(OverlayId::SpecialK)) {
        const bool running = s.processes.count(OverlayId::SpecialK) > 0;
        add(OverlayId::SpecialK, OverlayKind::Conflict, L"Special K can pace and limit this game's frames on top of Flatline's cap.",
            L"Turn off Special K's frame limiter for this game, or close Special K.\nIf it's loaded in the game, it leaves when the game restarts.",
            running);
    }
    if (s.processes.count(OverlayId::LosslessScaling)) {
        add(OverlayId::LosslessScaling, OverlayKind::Conflict, L"Lossless Scaling adds its own frame generation and pacing on top of the game.",
            L"Turn off scaling for this game in Lossless Scaling, or close it.", true);
    }

    // Overlay windows over the game: only "possibly" to blame, and only while the display path is composed.
    for (const auto id : s.windowsOverGame) {
        if (s.composed)
            add(id, OverlayKind::Latency, L"The " + OverlayName(id) + L" is showing over the game, which can make Windows add about one frame of delay.",
                WindowSteps(id), false);
        else
            add(id, OverlayKind::Info, L"The " + OverlayName(id) + L" is showing over the game, but it isn't slowing it down.",
                WindowSteps(id), false);
    }

    if (afterburner)
        add(OverlayId::Afterburner, OverlayKind::Info, L"Afterburner is running. It doesn't limit frames, so it can stay.", {}, false);
    if (s.modules.count(OverlayId::Reshade))
        add(OverlayId::Reshade, OverlayKind::Info, L"ReShade is loaded. It costs GPU time for the effects you turn on, and can stay.",
            L"To see its cost, toggle its effects off and on and watch Flatline's frame times.", false);
    if (s.modules.count(OverlayId::SteamOverlay))
        add(OverlayId::SteamOverlay, OverlayKind::Info, L"Steam's overlay is loaded and usually costs very little. If a controller causes hitches, "
            L"try Steam > right-click the game > Properties > Controller > Disable Steam Input.",
            L"To turn it off: in Steam, right-click the game > Properties > General > turn off \"Enable the Steam Overlay while in-game\".", false);
    if (s.modules.count(OverlayId::DiscordOverlay) && !s.windowsOverGame.count(OverlayId::DiscordOverlay))
        add(OverlayId::DiscordOverlay, OverlayKind::Info, L"Discord's in-game overlay is loaded into the game.", WindowSteps(OverlayId::DiscordOverlay), false);
    if (s.modules.count(OverlayId::ObsCapture))
        add(OverlayId::ObsCapture, OverlayKind::Info, L"OBS is capturing this game. Recording costs some GPU time.", {}, false);
    if (s.modules.count(OverlayId::OptiScaler))
        add(OverlayId::OptiScaler, OverlayKind::Info, L"OptiScaler is installed in this game (a mod for upscaling and extra frames).", {}, false);
    if (s.processes.count(OverlayId::GameBar) && !s.windowsOverGame.count(OverlayId::GameBar))
        add(OverlayId::GameBar, OverlayKind::Info, L"Xbox Game Bar is open.", WindowSteps(OverlayId::GameBar), false);
    if (s.processes.count(OverlayId::Overwolf) && !s.windowsOverGame.count(OverlayId::Overwolf))
        add(OverlayId::Overwolf, OverlayKind::Info, L"Overwolf is running. Its in-game apps draw over games.", {}, false);
    if (s.processes.count(OverlayId::Medal) && !s.windowsOverGame.count(OverlayId::Medal))
        add(OverlayId::Medal, OverlayKind::Info, L"Medal is running and may be recording in the background.", {}, false);
    if (s.processes.count(OverlayId::WallpaperEngine))
        add(OverlayId::WallpaperEngine, OverlayKind::Info, L"Wallpaper Engine is running and uses the GPU.",
            L"In Wallpaper Engine's settings, set \"Other application fullscreen\" to Pause.", false);
    if (seen(OverlayId::Nahimic))
        add(OverlayId::Nahimic, OverlayKind::Info, L"Nahimic audio is running. It's a known cause of stutter in some games.",
            L"If you see stutter, turn off the Nahimic service in Services (press Win+R, type services.msc), or uninstall Nahimic.", false);
    // 1.47: overlays that sit in the game's frames, and extras that cost frame time.
    if (s.fossilizeEveryFrame)
        add(OverlayId::SteamFossilize, OverlayKind::Latency,
            L"Steam's shader recorder is in its every-frame mode for this game, which adds CPU time to each frame.",
            L"Steam > Settings > Downloads > turn off Shader Pre-Caching, then restart the game. If shader stutter gets worse, turn it back on.", false);
    if (s.fthActive)
        add(OverlayId::FaultTolerantHeap, OverlayKind::Latency,
            L"Windows added extra crash checks (Fault Tolerant Heap) to this game after it crashed before. They can cause stutter.",
            L"To remove them: press Win+R, type regedit and click Yes. Paste this into the address bar at the top:\n"
            L"HKEY_LOCAL_MACHINE\\SOFTWARE\\Microsoft\\FTH\\State\n"
            L"Delete only the entry with this game's path, then restart the game. Windows adds it again only if the game keeps crashing.", false);
    if (s.modules.count(OverlayId::EpicOverlay))
        add(OverlayId::EpicOverlay, OverlayKind::Info, L"Epic Games' overlay is loaded in this game. It costs very little unless it shows something.", {}, false);
    if (s.modules.count(OverlayId::EaOverlay))
        add(OverlayId::EaOverlay, OverlayKind::Info, L"The EA app's overlay is loaded in this game. It costs very little unless it shows something.",
            L"EA app > Settings > Application > turn off In-game overlay, then restart the game.", false);
    if (s.modules.count(OverlayId::UbisoftOverlay))
        add(OverlayId::UbisoftOverlay, OverlayKind::Info, L"Ubisoft Connect's overlay is loaded in this game. It costs very little unless it shows something.",
            L"Ubisoft Connect > Settings > General > turn off the in-game overlay, then restart the game.", false);
    if (s.modules.count(OverlayId::GogOverlay))
        add(OverlayId::GogOverlay, OverlayKind::Info, L"GOG Galaxy's overlay is loaded in this game. It costs very little unless it shows something.",
            L"GOG Galaxy > Settings > Game features > turn off Overlay, then restart the game.", false);
    if (s.modules.count(OverlayId::Overwolf) && !s.windowsOverGame.count(OverlayId::Overwolf) && !s.processes.count(OverlayId::Overwolf))
        add(OverlayId::Overwolf, OverlayKind::Info, L"Overwolf's overlay is loaded in this game.", WindowSteps(OverlayId::Overwolf), false);
    if (s.modules.count(OverlayId::NvidiaCapture))
        add(OverlayId::NvidiaCapture, OverlayKind::Info, L"NVIDIA's capture helper is loaded. It loads even with NVIDIA's overlay off, and costs very little.",
            L"To stop Instant Replay and recording: NVIDIA app > Settings > Features > turn off NVIDIA Overlay. The helper may still load, and that's fine.", false);
    if (s.modules.count(OverlayId::AmdOverlay))
        add(OverlayId::AmdOverlay, OverlayKind::Info, L"AMD Software's overlay is loaded. It loads while AMD Software runs, even with its overlay off.",
            L"Close AMD Software while you play. Turning off its In-Game Overlay (Settings > Preferences) may not unload it.", false);
    if (!s.sensorApps.empty()) {
        std::wstring names;
        for (const auto& name : s.sensorApps) names += (names.empty() ? L"" : L", ") + name;
        add(OverlayId::SensorApps, OverlayKind::Info,
            L"Hardware, RGB or sensor apps are running in the background (" + names + L"). On some PCs they cause stutter.",
            L"Close them while you play, or stop them from starting with Windows (Task Manager > Startup apps; Startup on Windows 10). "
            L"Keep any app that runs your fan or pump speeds.", false);
    }
    // OLED text-fringing fixes. OLEDTextFix's window over the game is handled with the other windows above.
    if (s.processes.count(OverlayId::OledTextFix) && !s.windowsOverGame.count(OverlayId::OledTextFix))
        add(OverlayId::OledTextFix, OverlayKind::Info, L"OLEDTextFix is running and isn't drawing over this game.",
            WindowSteps(OverlayId::OledTextFix), false);
    for (const auto id : {OverlayId::PureType, OverlayId::MacType}) {
        const std::wstring name = OverlayName(id);
        const std::wstring exclude = id == OverlayId::PureType ? L"Settings > Process Blacklist" : L"its exclude list (MacType Wizard or its ini file)";
        if (s.modules.count(id))
            add(id, OverlayKind::Info, name + L" is changing how this game draws text. Anti-cheat may block or flag it.",
                L"Add this game to " + name + L"'s " + exclude + L", then restart the game.", false);
        else if (s.processes.count(id) && !s.modulesReadable)
            add(id, OverlayKind::Info, name + L" is running and may be inside this game, which anti-cheat may block or flag.",
                L"Add this game to " + name + L"'s " + exclude + L", then restart the game.", false);
    }
    if (s.gameModeListed == 0)
        add(OverlayId::GameModeList, OverlayKind::Info, L"Windows doesn't recognize this as a game, so Game Mode may stay off for it.",
            L"While the game is running, press Win+G, open Settings > General and check \"Remember this is a game\".", false);
    if (s.phosphorFilter >= 0)
        add(OverlayId::Phosphor, OverlayKind::Info, PhosphorCostText(s.phosphorFilter, s.phosphorGpuMs),
            L"Its effect on input lag: Analyzer > Latency compares frames with the filter off and on by itself. Switch it with Ctrl+F10 in the game.", false);
    return out;
}

std::wstring ConflictNames(const std::vector<OverlayFinding>& findings) {
    std::vector<std::wstring> names;
    for (const auto& f : findings)
        if (f.kind == OverlayKind::Conflict) names.push_back(OverlayName(f.id));
    std::wstring text;
    for (size_t i = 0; i < names.size(); ++i) text += (i == 0 ? L"" : i + 1 == names.size() ? L" and " : L", ") + names[i];
    return text;
}

std::wstring OverlayReportText(const std::vector<OverlayFinding>& findings, bool modulesReadable) {
    std::wstring text;
    for (const auto& f : findings) {
        const wchar_t* tag = f.kind == OverlayKind::Conflict ? L"Needs fixing" : f.kind == OverlayKind::Latency ? L"Might add delay" : L"Fine to keep";
        text += std::wstring(tag) + L": " + f.summary + L"\n";
    }
    if (!modulesReadable) text += L"Couldn't check what's loaded inside the game: its anti-cheat blocks it. Apps running beside it were still checked.\n";
    if (text.empty()) text = L"No other overlays or frame tools seen.\n";
    return text;
}

} // namespace spikebuster::core
