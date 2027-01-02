#include "game_filter.h"

#include "text.h"

#include <algorithm>
#include <set>
#include <unordered_map>

namespace spikebuster::core {
namespace {

std::wstring FileNameOf(const std::wstring& path) {
    const auto slash = path.find_last_of(L"\\/");
    return Lower(slash == std::wstring::npos ? path : path.substr(slash + 1));
}

// Lower case, forward slashes turned to back slashes, no trailing slash.
std::wstring Folder(std::wstring path) {
    path = Lower(path);
    std::replace(path.begin(), path.end(), L'/', L'\\');
    while (!path.empty() && path.back() == L'\\') path.pop_back();
    return path;
}

const std::unordered_map<std::wstring, const wchar_t*>& Index() {
    static const auto index = [] {
        std::unordered_map<std::wstring, const wchar_t*> map;
        for (const auto& category : BuiltInBlocklist())
            for (const auto* app : category.apps) map.emplace(app, category.name);
        return map;
    }();
    return index;
}

bool Contains(const std::vector<std::wstring>& list, const std::wstring& name) {
    return std::find(list.begin(), list.end(), name) != list.end();
}

} // namespace

const std::vector<BlockCategory>& BuiltInBlocklist() {
    // Wrong or missing names cost nothing: the app is then judged by its window
    // and 3D runtime as before. Programs in the Windows folder need no entry.
    static const std::vector<BlockCategory> list{
        {L"Windows", {
            L"explorer.exe", L"applicationframehost.exe", L"searchhost.exe", L"searchapp.exe", L"startmenuexperiencehost.exe",
            L"shellexperiencehost.exe", L"textinputhost.exe", L"lockapp.exe", L"systemsettings.exe", L"taskmgr.exe",
            L"widgets.exe", L"phoneexperiencehost.exe", L"gamebar.exe", L"gamebarftserver.exe", L"xboxpcapp.exe",
            L"winstore.app.exe", L"notepad.exe", L"mspaint.exe", L"calculatorapp.exe", L"photos.exe", L"microsoft.photos.exe",
            L"microsoft.media.player.exe", L"video.ui.exe", L"snippingtool.exe", L"screenclippinghost.exe", L"clipchamp.exe",
            L"windowsterminal.exe", L"wt.exe", L"openconsole.exe", L"powershell.exe", L"pwsh.exe", L"cmd.exe", L"wmplayer.exe",
            L"mstsc.exe", L"onedrive.exe", L"msedgewebview2.exe"}},
        {L"Browsers", {
            L"chrome.exe", L"msedge.exe", L"firefox.exe", L"brave.exe", L"opera.exe", L"vivaldi.exe", L"arc.exe",
            L"waterfox.exe", L"librewolf.exe", L"floorp.exe", L"zen.exe", L"thorium.exe", L"chromium.exe", L"iexplore.exe"}},
        {L"Game launchers", {
            L"steam.exe", L"steamwebhelper.exe", L"epicgameslauncher.exe", L"epicwebhelper.exe", L"goggalaxy.exe",
            L"galaxyclient.exe", L"battle.net.exe", L"eadesktop.exe", L"origin.exe", L"ubisoftconnect.exe", L"upc.exe",
            L"riotclientux.exe", L"riotclientservices.exe", L"itch.exe", L"heroic.exe", L"playnite.desktopapp.exe",
            L"playnite.fullscreenapp.exe", L"launchbox.exe", L"bigbox.exe"}},
        {L"Chat and calls", {
            L"discord.exe", L"slack.exe", L"teams.exe", L"ms-teams.exe", L"zoom.exe", L"skype.exe", L"whatsapp.exe",
            L"telegram.exe", L"signal.exe", L"element.exe", L"teamspeak.exe", L"ts3client_win64.exe"}},
        {L"Music and video", {
            L"spotify.exe", L"vlc.exe", L"mpc-hc.exe", L"mpc-hc64.exe", L"mpc-be64.exe", L"mpv.exe", L"potplayermini64.exe",
            L"itunes.exe", L"applemusic.exe", L"tidal.exe", L"plex.exe", L"plex htpc.exe", L"kodi.exe", L"foobar2000.exe",
            L"musicbee.exe", L"aimp.exe"}},
        {L"Overlays, capture and system tools", {
            L"msiafterburner.exe", L"rtss.exe", L"nvidia app.exe", L"nvidia overlay.exe", L"nvcplui.exe", L"nvidia broadcast.exe",
            L"radeonsoftware.exe", L"obs64.exe", L"obs32.exe", L"streamlabs obs.exe", L"sharex.exe", L"capframex.exe",
            L"presentmon.exe", L"losslessscaling.exe", L"skif.exe", L"phosphor.exe", L"flatline.exe", L"hwinfo64.exe", L"wallpaper32.exe",
            L"wallpaper64.exe", L"lively.exe", L"rainmeter.exe", L"powertoys.exe", L"displayfusion.exe", L"signalrgb.exe",
            L"icue.exe", L"lghub.exe", L"steelseriesgg.exe", L"anydesk.exe", L"teamviewer.exe", L"parsecd.exe", L"everything.exe",
            L"oledtextfix.exe", L"puretype.exe", L"puretypeui.exe", L"mactray.exe", L"macloader.exe", L"macloader64.exe", L"macwiz.exe"}},
        {L"Office and notes", {
            L"winword.exe", L"excel.exe", L"powerpnt.exe", L"outlook.exe", L"olk.exe", L"onenote.exe", L"msaccess.exe",
            L"acrobat.exe", L"acrord32.exe", L"notion.exe", L"obsidian.exe", L"claude.exe", L"chatgpt.exe", L"1password.exe",
            L"bitwarden.exe", L"keepassxc.exe", L"dropbox.exe"}},
        {L"Creative and developer apps", {
            L"photoshop.exe", L"illustrator.exe", L"afterfx.exe", L"adobe premiere pro.exe", L"lightroom.exe", L"resolve.exe",
            L"blender.exe", L"krita.exe", L"figma.exe", L"code.exe", L"cursor.exe", L"devenv.exe", L"notepad++.exe",
            L"unrealeditor.exe", L"unity.exe", L"qrenderdoc.exe"}},
    };
    return list;
}

size_t BuiltInBlockCount() { return Index().size(); }

const wchar_t* BuiltInCategory(const std::wstring& exe) {
    const auto it = Index().find(FileNameOf(exe));
    return it == Index().end() ? nullptr : it->second;
}

AppVerdict ClassifyApp(const std::wstring& exePath, const std::wstring& windowsFolder,
                       const std::vector<std::wstring>& userBlocked, const std::vector<std::wstring>& userAllowed) {
    const auto name = FileNameOf(exePath);
    if (name.empty()) return AppVerdict::Unlisted;
    if (Contains(userAllowed, name)) return AppVerdict::UserAllowed;
    if (Contains(userBlocked, name)) return AppVerdict::UserBlocked;
    if (IsBuiltInGame(name)) return AppVerdict::BuiltInGame;
    if (BuiltInCategory(name)) return AppVerdict::BuiltIn;
    const auto windows = Folder(windowsFolder);
    if (!windows.empty()) {
        const auto path = Folder(exePath);
        if (path.size() > windows.size() + 1 && path.compare(0, windows.size(), windows) == 0 && path[windows.size()] == L'\\')
            return AppVerdict::WindowsFolder;
    }
    return AppVerdict::Unlisted;
}

std::wstring VerdictText(AppVerdict verdict, const std::wstring& exe) {
    switch (verdict) {
    case AppVerdict::UserAllowed: return L"on your Never ignored list";
    case AppVerdict::UserBlocked: return L"on your Ignored apps list";
    case AppVerdict::BuiltInGame: return L"built-in list (Emulators)";
    case AppVerdict::BuiltIn: {
        const auto* category = BuiltInCategory(exe);
        return std::wstring(L"built-in list (") + (category ? category : L"?") + L")";
    }
    case AppVerdict::WindowsFolder: return L"runs from the Windows folder";
    default: return L"on no list";
    }
}

std::wstring WithoutBuiltIns(const std::wstring& list) {
    std::wstring out;
    std::set<std::wstring> seen;
    std::wstring item;
    auto flush = [&] {
        const auto trimmed = Trim(item);
        item.clear();
        const auto key = Lower(trimmed);
        if (key.empty() || IsBuiltInBlocked(key) || !seen.insert(key).second) return;
        if (!out.empty()) out += L", ";
        out += trimmed;
    };
    for (wchar_t c : list) {
        if (c == L',' || c == L'\n' || c == L'\r') flush();
        else item += c;
    }
    flush();
    return out;
}

std::wstring BuiltInListText() {
    std::wstring text;
    for (const auto& category : BuiltInBlocklist()) {
        text += L"- ";
        text += category.name;
        text += L": ";
        for (size_t i = 0; i < category.apps.size(); ++i) {
            if (i) text += L", ";
            std::wstring name(category.apps[i]);
            if (name.size() > 4) name.resize(name.size() - 4);   // Without ".exe": shorter to read.
            text += name;
        }
        text += L"\n";
    }
    return text;
}

const std::vector<const wchar_t*>& BuiltInGames() {
    static const std::vector<const wchar_t*> list{
        L"retroarch.exe", L"dolphin.exe", L"pcsx2.exe", L"pcsx2-qt.exe", L"pcsx2-qtx64.exe", L"pcsx2-qtx64-avx2.exe",
        L"rpcs3.exe", L"ryujinx.exe", L"yuzu.exe", L"suyu.exe", L"citron.exe", L"eden.exe", L"citra-qt.exe", L"azahar.exe",
        L"lime3ds.exe", L"cemu.exe", L"xemu.exe", L"xenia.exe", L"xenia_canary.exe", L"duckstation-qt-x64-releaseltcg.exe",
        L"duckstation.exe", L"ppssppwindows64.exe", L"ppssppwindows.exe", L"vita3k.exe", L"shadps4.exe", L"flycast.exe",
        L"redream.exe", L"melonds.exe", L"mame.exe", L"mame64.exe", L"mednafen.exe", L"ares.exe", L"bsnes.exe",
        L"mesen.exe", L"snes9x.exe", L"snes9x-x64.exe", L"project64.exe", L"mgba.exe", L"scummvm.exe", L"dosbox.exe",
        L"dosbox-x.exe", L"dosbox-staging.exe", L"86box.exe", L"pcem.exe"};
    return list;
}

bool IsBuiltInGame(const std::wstring& exe) {
    static const std::set<std::wstring> names(BuiltInGames().begin(), BuiltInGames().end());
    return names.count(FileNameOf(exe)) != 0;
}

bool HasGraphicsRuntime(const std::vector<std::wstring>& modules) {
    static const std::set<std::wstring> runtimes{L"d3d8.dll", L"d3d9.dll", L"d3d10.dll", L"d3d10_1.dll", L"d3d11.dll", L"d3d12.dll", L"vulkan-1.dll", L"opengl32.dll"};
    for (const auto& path : modules) if (runtimes.count(FileNameOf(path))) return true;
    return false;
}

GameSignals FindGameSignals(const std::wstring& exePath, const std::vector<std::wstring>& modules) {
    GameSignals result;
    auto strong = [&](const std::wstring& sign) {
        if (result.evidence != GameEvidence::Strong) { result.evidence = GameEvidence::Strong; result.sign = sign; }
    };
    // Where it is installed.
    const auto path = Folder(exePath);
    static const wchar_t* const stores[] = {
        L"\\steamapps\\common\\", L"\\epic games\\", L"\\gog games\\", L"\\gog galaxy\\games\\", L"\\xboxgames\\",
        L"\\ea games\\", L"\\origin games\\", L"\\ubisoft game launcher\\games\\", L"\\riot games\\", L"\\amazon games\\library\\",
        L"\\battle.net\\games\\", L"\\itch\\apps\\", L"\\heroic\\games\\"};
    for (const auto* store : stores) if (path.find(store) != std::wstring::npos) {
        std::wstring folder(store);
        strong(L"installed in " + folder.substr(1, folder.size() - 2));
        break;
    }
    const auto exe = FileNameOf(exePath);
    static const wchar_t* const shipping[] = {L"-win64-shipping.exe", L"-wingdk-shipping.exe", L"-win32-shipping.exe"};
    for (const auto* suffix : shipping) {
        const std::wstring end(suffix);
        if (exe.size() > end.size() && exe.compare(exe.size() - end.size(), end.size(), end) == 0) { strong(L"Unreal Engine game"); break; }
    }
    // What it has loaded.
    static const std::set<std::wstring> strongModules{
        L"steam_api.dll", L"steam_api64.dll", L"eossdk-win64-shipping.dll", L"eossdk-win32-shipping.dll", L"galaxy.dll",
        L"galaxy64.dll", L"xgameruntime.dll", L"discord_game_sdk.dll", L"unityplayer.dll", L"gameassembly.dll",
        L"nvngx_dlss.dll", L"nvngx_dlssg.dll", L"nvngx_dlssd.dll", L"sl.interposer.dll", L"amd_fidelityfx_dx12.dll",
        L"amd_fidelityfx_vk.dll", L"amd_fidelityfx_loader_dx12.dll", L"libxess.dll", L"libxess_fg.dll", L"amd_ags_x64.dll"};
    static const std::set<std::wstring> weakModules{
        L"xinput1_4.dll", L"xinput1_3.dll", L"xinput9_1_0.dll", L"xinput1_2.dll", L"xinput1_1.dll", L"dinput8.dll",
        L"gameinput.dll", L"sdl2.dll", L"sdl3.dll", L"sdl.dll", L"fmod.dll", L"fmod64.dll", L"fmodstudio.dll", L"fmodstudio64.dll",
        L"fmodex.dll", L"fmodex64.dll", L"openal32.dll", L"soft_oal.dll", L"xaudio2_7.dll", L"bink2w64.dll", L"binkw64.dll",
        L"binkw32.dll", L"bink2w32.dll", L"physx3_x64.dll", L"physx_64.dll", L"physxloader.dll"};
    std::set<std::wstring> weakSeen;
    // XInput comes in several versions; they count as one sign.
    auto family = [](const std::wstring& name) -> std::wstring {
        if (name.rfind(L"xinput", 0) == 0) return L"xinput";
        if (name.rfind(L"fmod", 0) == 0) return L"fmod";
        if (name.rfind(L"bink", 0) == 0) return L"bink";
        if (name.rfind(L"sdl", 0) == 0) return L"sdl";
        if (name.rfind(L"physx", 0) == 0) return L"physx";
        if (name == L"soft_oal.dll") return L"openal32.dll";
        return name;
    };
    std::wstring firstWeak;
    for (const auto& module : modules) {
        const auto name = FileNameOf(module);
        if (strongModules.count(name)) strong(name);
        else if (weakModules.count(name) && weakSeen.insert(family(name)).second && firstWeak.empty()) firstWeak = name;
    }
    result.weak = static_cast<int>(weakSeen.size());
    if (result.evidence != GameEvidence::Strong && result.weak > 0) {
        result.evidence = GameEvidence::Weak;
        result.sign = firstWeak;
    }
    return result;
}

bool LooksLikeWindowedGame(const std::wstring& exePath, const std::vector<std::wstring>& modules) {
    // Browsers, launchers, chat and other desktop apps load Direct3D too.
    if (IsBuiltInBlocked(exePath) || !HasGraphicsRuntime(modules)) return false;
    if (IsBuiltInGame(exePath)) return true;
    const auto signs = FindGameSignals(exePath, modules);
    return signs.evidence == GameEvidence::Strong || signs.weak >= 2;
}

std::vector<std::wstring> ListItems(const std::wstring& list) {
    std::vector<std::wstring> items;
    std::wstring item;
    const auto flush = [&] {
        if (auto trimmed = Trim(item); !trimmed.empty()) items.push_back(std::move(trimmed));
        item.clear();
    };
    for (wchar_t c : list) {
        if (c == L',' || c == L';' || c == L'\n' || c == L'\r') flush();
        else item += c;
    }
    flush();
    return items;
}

bool ToggleListItem(std::wstring& list, const std::wstring& name) {
    const auto key = Lower(Trim(name));
    if (key.empty()) return false;
    auto items = ListItems(list);
    const bool removed = std::erase_if(items, [&](const std::wstring& item) { return Lower(item) == key; }) > 0;
    if (!removed) items.push_back(Trim(name));
    list.clear();
    for (const auto& entry : items) { if (!list.empty()) list += L", "; list += entry; }
    return !removed;
}

} // namespace spikebuster::core
