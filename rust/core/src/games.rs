//! Which programs count as games. Flatline runs in the background all the time, so the overlay, measuring and the
//! limiter must only follow games: Windows itself, browsers, launchers, chat, players, capture tools, office and
//! creative apps never are.
//!
//! The first rule that matches wins:
//! 1. "Always treat as games" (the user's own list).
//! 2. "Never treat as games" (the user's own list).
//! 3. Built-in games: emulators, which show no other sign of a game.
//! 4. The built-in list of desktop apps, by file name.
//! 5. Anything that runs from the Windows folder.
//!
//! An app that passes still has to look like a game: full screen, a saved game profile, or `looks_like_windowed_game`.

use crate::text::{file_name, lower};
use std::collections::BTreeSet;

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum Verdict {
    /// On no list: Flatline decides from the window and its 3D runtime.
    Unlisted,
    UserAllowed,
    UserBlocked,
    BuiltInGame,
    /// On the built-in list, in this group.
    BuiltIn(&'static str),
    /// Explorer, Settings, Task Manager...
    WindowsFolder,
}

impl Verdict {
    pub fn is_blocked(self) -> bool {
        matches!(self, Self::UserBlocked | Self::BuiltIn(_) | Self::WindowsFolder)
    }

    /// Short reason for the report.
    pub fn text(self) -> String {
        match self {
            Self::Unlisted => "on no list".into(),
            Self::UserAllowed => "on your Always treat as games list".into(),
            Self::UserBlocked => "on your Never treat as games list".into(),
            Self::BuiltInGame => "built-in list (Emulators)".into(),
            Self::BuiltIn(group) => format!("built-in list ({group})"),
            Self::WindowsFolder => "runs from the Windows folder".into(),
        }
    }
}

/// Desktop apps that are never games: group, then file names without ".exe". A wrong or missing name costs nothing: the
/// app is then judged by its window and 3D runtime. Programs in the Windows folder need no entry.
#[rustfmt::skip]
pub const DESKTOP_APPS: [(&str, &[&str]); 8] = [
    ("Windows", &[
        "explorer", "applicationframehost", "searchhost", "searchapp", "startmenuexperiencehost", "shellexperiencehost",
        "textinputhost", "lockapp", "systemsettings", "taskmgr", "widgets", "phoneexperiencehost", "gamebar",
        "gamebarftserver", "xboxpcapp", "winstore.app", "notepad", "mspaint", "calculatorapp", "photos",
        "microsoft.photos", "microsoft.media.player", "video.ui", "snippingtool", "screenclippinghost", "clipchamp",
        "windowsterminal", "wt", "openconsole", "powershell", "pwsh", "cmd", "wmplayer", "mstsc", "onedrive",
        "msedgewebview2"]),
    ("Browsers", &[
        "chrome", "msedge", "firefox", "brave", "opera", "vivaldi", "arc", "waterfox", "librewolf", "floorp", "zen",
        "thorium", "chromium", "iexplore"]),
    ("Game launchers", &[
        "steam", "steamwebhelper", "epicgameslauncher", "epicwebhelper", "goggalaxy", "galaxyclient", "battle.net",
        "eadesktop", "origin", "ubisoftconnect", "upc", "riotclientux", "riotclientservices", "itch", "heroic",
        "playnite.desktopapp", "playnite.fullscreenapp", "launchbox", "bigbox"]),
    ("Chat and calls", &[
        "discord", "slack", "teams", "ms-teams", "zoom", "skype", "whatsapp", "telegram", "signal", "element",
        "teamspeak", "ts3client_win64"]),
    ("Music and video", &[
        "spotify", "vlc", "mpc-hc", "mpc-hc64", "mpc-be64", "mpv", "potplayermini64", "itunes", "applemusic", "tidal",
        "plex", "plex htpc", "kodi", "foobar2000", "musicbee", "aimp"]),
    ("Overlays, capture and system tools", &[
        "msiafterburner", "rtss", "nvidia app", "nvidia overlay", "nvcplui", "nvidia broadcast", "radeonsoftware",
        "obs64", "obs32", "streamlabs obs", "sharex", "capframex", "presentmon", "losslessscaling", "skif", "phosphor",
        "flatline", "flatline-rust", "hwinfo64", "wallpaper32", "wallpaper64", "lively", "rainmeter", "powertoys",
        "displayfusion", "signalrgb", "icue", "lghub", "steelseriesgg", "anydesk", "teamviewer", "parsecd",
        "everything", "oledtextfix", "puretype", "puretypeui", "mactray", "macloader", "macloader64", "macwiz"]),
    ("Office and notes", &[
        "winword", "excel", "powerpnt", "outlook", "olk", "onenote", "msaccess", "acrobat", "acrord32", "notion",
        "obsidian", "claude", "chatgpt", "1password", "bitwarden", "keepassxc", "dropbox"]),
    ("Creative and developer apps", &[
        "photoshop", "illustrator", "afterfx", "adobe premiere pro", "lightroom", "resolve", "blender", "krita",
        "figma", "code", "cursor", "devenv", "notepad++", "unrealeditor", "unity", "qrenderdoc"]),
];

/// Emulators: always games, although they load no game library.
#[rustfmt::skip]
pub const EMULATORS: [&str; 44] = [
    "retroarch", "dolphin", "pcsx2", "pcsx2-qt", "pcsx2-qtx64", "pcsx2-qtx64-avx2", "rpcs3", "ryujinx", "yuzu", "suyu",
    "citron", "eden", "citra-qt", "azahar", "lime3ds", "cemu", "xemu", "xenia", "xenia_canary",
    "duckstation-qt-x64-releaseltcg", "duckstation", "ppssppwindows64", "ppssppwindows", "vita3k", "shadps4", "flycast",
    "redream", "melonds", "mame", "mame64", "mednafen", "ares", "bsnes", "mesen", "snes9x", "snes9x-x64", "project64",
    "mgba", "scummvm", "dosbox", "dosbox-x", "dosbox-staging", "86box", "pcem"];

fn lower_file_name(path: &str) -> String {
    lower(file_name(path))
}

/// Lower case, backslashes, no slash at the end.
fn folder(path: &str) -> String {
    lower(path).replace('/', "\\").trim_end_matches('\\').to_owned()
}

/// The group of a desktop app on the built-in list. `exe` may be a path; case doesn't matter.
pub fn desktop_group(exe: &str) -> Option<&'static str> {
    let name = lower_file_name(exe);
    let stem = name.strip_suffix(".exe")?;
    DESKTOP_APPS.iter().find(|(_, apps)| apps.contains(&stem)).map(|(group, _)| *group)
}

pub fn is_emulator(exe: &str) -> bool {
    let name = lower_file_name(exe);
    name.strip_suffix(".exe").is_some_and(|stem| EMULATORS.contains(&stem))
}

/// `exe` is the full path of the program when known, else its name. `windows_folder` is C:\Windows or wherever Windows
/// lives (empty: rule 5 is off). The user's lists hold lower-case file names (`split_list`).
pub fn classify(exe: &str, windows_folder: &str, blocked: &[String], allowed: &[String]) -> Verdict {
    let name = lower_file_name(exe);
    if name.is_empty() {
        return Verdict::Unlisted;
    }
    if allowed.contains(&name) {
        return Verdict::UserAllowed;
    }
    if blocked.contains(&name) {
        return Verdict::UserBlocked;
    }
    if is_emulator(&name) {
        return Verdict::BuiltInGame;
    }
    if let Some(group) = desktop_group(&name) {
        return Verdict::BuiltIn(group);
    }
    let windows = folder(windows_folder);
    let inside = |rest: &str| rest.len() > 1 && rest.starts_with('\\');
    if !windows.is_empty() && folder(exe).strip_prefix(&windows).is_some_and(inside) {
        return Verdict::WindowsFolder;
    }
    Verdict::Unlisted
}

/// The user's list without built-in entries and without repeats, in the user's order. Settings from before 1.20 kept a
/// few defaults there.
pub fn without_built_ins(list: &str) -> String {
    let mut seen = BTreeSet::new();
    let kept = list.split([',', '\n', '\r']).map(str::trim).filter(|item| {
        let key = lower(item);
        !key.is_empty() && desktop_group(&key).is_none() && seen.insert(key)
    });
    kept.collect::<Vec<_>>().join(", ")
}

/// The built-in list as dialog text: one line per group.
pub fn built_in_list_text() -> String {
    DESKTOP_APPS.iter().map(|(group, apps)| format!("- {group}: {}\n", apps.join(", "))).collect()
}

/// How sure Flatline is that a program is a game, from where it is installed and the DLLs it has loaded. Desktop apps
/// load Direct3D too, just to draw their windows, so a 3D runtime alone says nothing.
#[derive(Clone, Copy, Debug, Default, PartialEq, Eq)]
pub enum Evidence {
    #[default]
    None,
    /// Gamepad or game-audio libraries. Browsers and Electron apps load XInput, so it takes two different ones.
    Weak,
    /// A game-store folder, a game SDK, an engine or an upscaler.
    Strong,
}

#[derive(Clone, Debug, Default, PartialEq, Eq)]
pub struct Signals {
    pub evidence: Evidence,
    /// Different weak signs found.
    pub weak: usize,
    /// The first sign found, for the report: "steam_api64.dll".
    pub sign: String,
}

const STORES: [&str; 13] = [
    "steamapps\\common",
    "epic games",
    "gog games",
    "gog galaxy\\games",
    "xboxgames",
    "ea games",
    "origin games",
    "ubisoft game launcher\\games",
    "riot games",
    "amazon games\\library",
    "battle.net\\games",
    "itch\\apps",
    "heroic\\games",
];
const UNREAL: [&str; 3] = ["-win64-shipping.exe", "-wingdk-shipping.exe", "-win32-shipping.exe"];
#[rustfmt::skip]
const STRONG_MODULES: [&str; 20] = [
    "steam_api.dll", "steam_api64.dll", "eossdk-win64-shipping.dll", "eossdk-win32-shipping.dll", "galaxy.dll",
    "galaxy64.dll", "xgameruntime.dll", "discord_game_sdk.dll", "unityplayer.dll", "gameassembly.dll", "nvngx_dlss.dll",
    "nvngx_dlssg.dll", "nvngx_dlssd.dll", "sl.interposer.dll", "amd_fidelityfx_dx12.dll", "amd_fidelityfx_vk.dll",
    "amd_fidelityfx_loader_dx12.dll", "libxess.dll", "libxess_fg.dll", "amd_ags_x64.dll"];
/// Weak signs: a library, then its files. The versions of one library are one sign.
#[rustfmt::skip]
const WEAK_MODULES: [(&str, &[&str]); 9] = [
    ("xinput", &["xinput1_4.dll", "xinput1_3.dll", "xinput9_1_0.dll", "xinput1_2.dll", "xinput1_1.dll"]),
    ("dinput8", &["dinput8.dll"]),
    ("gameinput", &["gameinput.dll"]),
    ("sdl", &["sdl2.dll", "sdl3.dll", "sdl.dll"]),
    ("fmod", &["fmod.dll", "fmod64.dll", "fmodstudio.dll", "fmodstudio64.dll", "fmodex.dll", "fmodex64.dll"]),
    ("openal", &["openal32.dll", "soft_oal.dll"]),
    ("xaudio", &["xaudio2_7.dll"]),
    ("bink", &["bink2w64.dll", "binkw64.dll", "binkw32.dll", "bink2w32.dll"]),
    ("physx", &["physx3_x64.dll", "physx_64.dll", "physxloader.dll"]),
];
const RUNTIMES: [&str; 8] =
    ["d3d8.dll", "d3d9.dll", "d3d10.dll", "d3d10_1.dll", "d3d11.dll", "d3d12.dll", "vulkan-1.dll", "opengl32.dll"];

/// `exe` may be a bare name (then folders give no sign); `modules` are names or paths.
pub fn game_signals<S: AsRef<str>>(exe: &str, modules: &[S]) -> Signals {
    let path = folder(exe);
    let store = STORES.iter().find(|store| path.contains(&format!("\\{store}\\")));
    let name = lower_file_name(exe);
    let unreal = UNREAL.iter().any(|end| name.len() > end.len() && name.ends_with(end));
    let mut strong = match store {
        Some(store) => Some(format!("installed in {store}")),
        None if unreal => Some("Unreal Engine game".to_owned()),
        None => None,
    };
    let mut weak = BTreeSet::new();
    let mut first_weak = String::new();
    for module in modules {
        let name = lower_file_name(module.as_ref());
        if STRONG_MODULES.contains(&name.as_str()) {
            strong.get_or_insert(name);
        } else if let Some((library, _)) = WEAK_MODULES.iter().find(|(_, files)| files.contains(&name.as_str()))
            && weak.insert(*library)
            && first_weak.is_empty()
        {
            first_weak = name;
        }
    }
    let evidence = match (&strong, weak.len()) {
        (Some(_), _) => Evidence::Strong,
        (None, 0) => Evidence::None,
        (None, _) => Evidence::Weak,
    };
    Signals { evidence, weak: weak.len(), sign: strong.unwrap_or(first_weak) }
}

/// Direct3D 8 to 12, Vulkan or OpenGL is loaded.
pub fn has_graphics_runtime<S: AsRef<str>>(modules: &[S]) -> bool {
    modules.iter().any(|module| RUNTIMES.contains(&lower_file_name(module.as_ref()).as_str()))
}

/// Whether a window that doesn't fill its monitor is worth measuring as a game: not a desktop app, a 3D runtime loaded,
/// and one strong or two weak signs of a game. Emulators only need the runtime.
pub fn looks_like_windowed_game<S: AsRef<str>>(exe: &str, modules: &[S]) -> bool {
    if desktop_group(exe).is_some() || !has_graphics_runtime(modules) {
        return false;
    }
    if is_emulator(exe) {
        return true;
    }
    let signals = game_signals(exe, modules);
    signals.evidence == Evidence::Strong || signals.weak >= 2
}
