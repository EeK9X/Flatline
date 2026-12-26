//! Other overlays and frame tools beside a game, and whether each one gets in the way. Nothing here closes or changes
//! anything: it only decides what to say.

use crate::text::{file_name, lower};
use crate::{frame_gen, hdr};
use std::borrow::Cow;
use std::collections::BTreeSet;

#[derive(Clone, Copy, Debug, PartialEq, Eq, PartialOrd, Ord, Hash)]
pub enum Overlay {
    Rtss,
    Afterburner,
    SpecialK,
    LosslessScaling,
    Steam,
    Discord,
    Nvidia,
    GameBar,
    Obs,
    Reshade,
    OptiScaler,
    Overwolf,
    Medal,
    WallpaperEngine,
    Nahimic,
    Epic,
    Ea,
    Ubisoft,
    Gog,
    NvidiaCapture,
    Amd,
    Fossilize,
    FaultTolerantHeap,
    GameModeList,
    SensorApps,
    OledTextFix,
    PureType,
    MacType,
    Phosphor,
}

impl Overlay {
    /// The name people know it by.
    pub const fn name(self) -> &'static str {
        match self {
            Overlay::Rtss => "RTSS",
            Overlay::Afterburner => "Afterburner",
            Overlay::SpecialK => "Special K",
            Overlay::LosslessScaling => "Lossless Scaling",
            Overlay::Steam => "Steam overlay",
            Overlay::Discord => "Discord overlay",
            Overlay::Nvidia => "NVIDIA overlay",
            Overlay::GameBar => "Xbox Game Bar",
            Overlay::Obs => "OBS game capture",
            Overlay::Reshade => "ReShade",
            Overlay::OptiScaler => "OptiScaler",
            Overlay::Overwolf => "Overwolf",
            Overlay::Medal => "Medal",
            Overlay::WallpaperEngine => "Wallpaper Engine",
            Overlay::Nahimic => "Nahimic",
            Overlay::Epic => "Epic Games overlay",
            Overlay::Ea => "EA app overlay",
            Overlay::Ubisoft => "Ubisoft Connect overlay",
            Overlay::Gog => "GOG Galaxy overlay",
            Overlay::NvidiaCapture => "NVIDIA capture",
            Overlay::Amd => "AMD overlay",
            Overlay::Fossilize => "Steam shader recording",
            Overlay::FaultTolerantHeap => "Windows crash checks",
            Overlay::GameModeList => "Game Mode",
            Overlay::SensorApps => "Background sensor apps",
            Overlay::OledTextFix => "OLEDTextFix",
            Overlay::PureType => "PureType",
            Overlay::MacType => "MacType",
            Overlay::Phosphor => "Phosphor",
        }
    }

    /// How to get its window off the game.
    const fn window_steps(self) -> &'static str {
        match self {
            Overlay::Discord => "Discord > User Settings > Game Overlay > turn off \"Enable in-game overlay\".",
            Overlay::Nvidia => {
                "Press Alt+Z to close it, or NVIDIA app > Settings > Features > turn off NVIDIA Overlay."
            }
            Overlay::GameBar => "Press Win+G to close Game Bar's widgets.",
            Overlay::Overwolf => {
                "Close the Overwolf app's in-game window, or turn off its overlay for this game in Overwolf's settings."
            }
            Overlay::Medal => "Medal > Settings > Overlay > turn off the in-game overlay.",
            Overlay::OledTextFix => {
                "Press Ctrl+Alt+F to pause OLEDTextFix while you play, and keep its \"Pause for fullscreen \
                 games/video\" option on."
            }
            _ => "",
        }
    }
}

type Names = &'static [(&'static str, Overlay)];

const PROCESSES: Names = &[
    ("rtss.exe", Overlay::Rtss),
    ("msiafterburner.exe", Overlay::Afterburner),
    ("skif.exe", Overlay::SpecialK),
    ("losslessscaling.exe", Overlay::LosslessScaling),
    ("gamebar.exe", Overlay::GameBar),
    ("overwolf.exe", Overlay::Overwolf),
    ("medal.exe", Overlay::Medal),
    ("wallpaper32.exe", Overlay::WallpaperEngine),
    ("wallpaper64.exe", Overlay::WallpaperEngine),
    ("nahimicsvc64.exe", Overlay::Nahimic),
    ("nahimicsvc32.exe", Overlay::Nahimic),
    ("oledtextfix.exe", Overlay::OledTextFix),
    ("puretype.exe", Overlay::PureType),
    ("mactray.exe", Overlay::MacType),
    ("macloader.exe", Overlay::MacType),
    ("macloader64.exe", Overlay::MacType),
];

const WINDOW_PROCESSES: Names = &[
    ("discord.exe", Overlay::Discord),
    ("discordptb.exe", Overlay::Discord),
    ("discordcanary.exe", Overlay::Discord),
    ("nvidia overlay.exe", Overlay::Nvidia),
    ("gamebar.exe", Overlay::GameBar),
    ("xboxgamebarwidgets.exe", Overlay::GameBar),
    ("overwolf.exe", Overlay::Overwolf),
    ("medal.exe", Overlay::Medal),
    ("oledtextfix.exe", Overlay::OledTextFix), // Its corrected copy of the screen, drawn over everything.
];

const MODULES: Names = &[
    ("rtsshooks64.dll", Overlay::Rtss),
    ("rtsshooks.dll", Overlay::Rtss),
    ("rtssvklayer64.dll", Overlay::Rtss),
    ("rtssvklayer32.dll", Overlay::Rtss),
    ("gameoverlayrenderer64.dll", Overlay::Steam),
    ("gameoverlayrenderer.dll", Overlay::Steam),
    ("steamoverlayvulkanlayer64.dll", Overlay::Steam),
    ("steamoverlayvulkanlayer.dll", Overlay::Steam),
    ("steamfossilizevulkanlayer64.dll", Overlay::Fossilize),
    ("steamfossilizevulkanlayer.dll", Overlay::Fossilize),
    ("discordhook64.dll", Overlay::Discord),
    ("discordhook32.dll", Overlay::Discord),
    ("discordhook.dll", Overlay::Discord),
    ("discordoverlay.dll", Overlay::Discord),
    ("graphics-hook64.dll", Overlay::Obs),
    ("graphics-hook32.dll", Overlay::Obs),
    ("obs-vulkan64.dll", Overlay::Obs),
    ("obs-vulkan32.dll", Overlay::Obs),
    ("reshade64.dll", Overlay::Reshade),
    ("reshade32.dll", Overlay::Reshade),
    ("reshade.dll", Overlay::Reshade),
    ("specialk64.dll", Overlay::SpecialK),
    ("specialk32.dll", Overlay::SpecialK),
    ("nahimicosd.dll", Overlay::Nahimic),
    ("nahimicmsiosd.dll", Overlay::Nahimic),
    ("eosovh-win64-shipping.dll", Overlay::Epic),
    ("eosovh-win32-shipping.dll", Overlay::Epic),
    ("igo64.dll", Overlay::Ea),
    ("igo32.dll", Overlay::Ea),
    ("galaxyoverlay.dll", Overlay::Gog),
    ("overlay_mediator_x64_release.dll", Overlay::Gog),
    ("overlay_mediator_win32_release.dll", Overlay::Gog),
    ("ow-graphics-hook64.dll", Overlay::Overwolf),
    ("ow-graphics-hook32.dll", Overlay::Overwolf),
    ("ow-graphics-vulkan.dll", Overlay::Overwolf),
    ("ow-vulkan-overlay64.dll", Overlay::Overwolf),
    ("ow-vulkan-overlay32.dll", Overlay::Overwolf),
    ("nvspcap64.dll", Overlay::NvidiaCapture),
    ("nvspcap.dll", Overlay::NvidiaCapture),
    ("amdihk64.dll", Overlay::Amd),
    ("amdihk32.dll", Overlay::Amd),
    ("amddvr64.dll", Overlay::Amd),
    ("puretype.dll", Overlay::PureType),
    ("puretype64.dll", Overlay::PureType),
    ("puretype32.dll", Overlay::PureType),
    ("mactype.dll", Overlay::MacType),
    ("mactype64.dll", Overlay::MacType),
];

const SENSOR_APPS: &[(&str, &str)] = &[
    ("icue.exe", "iCUE"),
    ("icuedevicepluginhost.exe", "iCUE"),
    ("corsair.service.exe", "iCUE"),
    ("armourycrate.exe", "Armoury Crate"),
    ("armourycrate.service.exe", "Armoury Crate"),
    ("lightingservice.exe", "ASUS Aura"),
    ("signalrgb.exe", "SignalRGB"),
    ("openrgb.exe", "OpenRGB"),
    ("ledkeeper2.exe", "MSI Mystic Light"),
    ("msi.centralserver.exe", "MSI Center"),
    ("rgbfusion.exe", "RGB Fusion"),
    ("gvledservices.exe", "RGB Fusion"),
    ("nzxt cam.exe", "NZXT CAM"),
    ("lghub_agent.exe", "Logitech G HUB"),
    ("razercentralservice.exe", "Razer Synapse"),
    ("steelseriesgg.exe", "SteelSeries GG"),
];

const UBISOFT_FILES: [&str; 3] = ["overlay64.dll", "overlay32.dll", "overlay.dll"];

fn find<T: Copy>(list: &[(&str, T)], name: &str) -> Option<T> {
    list.iter().find(|(known, _)| *known == name).map(|(_, found)| *found)
}

/// A running tool, by its lower case exe name.
pub fn from_process(exe: &str) -> Option<Overlay> {
    find(PROCESSES, exe)
}

/// A program whose window over the game is an overlay, by its lower case exe name. Discord and the NVIDIA app run all
/// the time, so only their window counts.
pub fn from_window_process(exe: &str) -> Option<Overlay> {
    find(WINDOW_PROCESSES, exe)
}

/// A DLL loaded in the game, by its lower case path. `product`: the file's lower case product name or description, read
/// only for a proxy from outside the Windows folder (`is_proxy`); empty otherwise. ReShade, Special K, OptiScaler and
/// DXVK all load as dxgi.dll, so only the product tells them apart.
pub fn from_module(path: &str, product: &str) -> Option<Overlay> {
    let file = file_name(path);
    let by_product = || {
        let products =
            [("reshade", Overlay::Reshade), ("special k", Overlay::SpecialK), ("optiscaler", Overlay::OptiScaler)];
        products.into_iter().find(|(name, _)| product.contains(name) && is_proxy(file)).map(|(_, overlay)| overlay)
    };
    // The names of Ubisoft Connect's DLLs are too common to go by alone.
    let ubisoft = UBISOFT_FILES.contains(&file) && path.contains("\\ubisoft game launcher\\");
    find(MODULES, file).or_else(by_product).or(ubisoft.then_some(Overlay::Ubisoft))
}

/// An app that reads hardware sensors or drives RGB lighting, by its lower case exe name. Such apps cause frame-time
/// spikes on some PCs.
pub fn sensor_app(exe: &str) -> Option<&'static str> {
    find(SENSOR_APPS, exe)
}

/// Whether the game's environment block ("NAME=value\0...") turns on the every-frame recording of Steam's shader
/// recorder, Fossilize.
pub fn fossilize_every_frame(environment: &str) -> bool {
    environment.split('\0').take_while(|entry| !entry.is_empty()).filter_map(|entry| entry.split_once('=')).any(
        |(name, value)| {
            name.eq_ignore_ascii_case("steam_fossilize_pipeline_use_dump_path")
                && !value.trim_matches([' ', '\t']).is_empty()
        },
    )
}

/// Whether Windows' Fault Tolerant Heap list (full paths, any case) holds this game.
pub fn fth_lists_game<S: AsRef<str>>(paths: &[S], game: &str) -> bool {
    !game.is_empty() && paths.iter().any(|path| lower(path.as_ref()) == lower(game))
}

/// A DLL name that mods load as, in lower case. From outside the Windows folder, the file's product name is worth
/// reading.
pub fn is_proxy(file: &str) -> bool {
    matches!(
        file,
        "dxgi.dll"
            | "d3d9.dll"
            | "d3d10.dll"
            | "d3d11.dll"
            | "d3d12.dll"
            | "opengl32.dll"
            | "dinput8.dll"
            | "ddraw.dll"
            | "winmm.dll"
            | "version.dll"
            | "nvngx.dll"
    )
}

/// A DLL worth reading the game's module list again for when it loads, by its lower case file name: an overlay, a proxy,
/// an upscaler, frame generation, NVIDIA Reflex or an HDR mod.
pub fn is_watched(file: &str) -> bool {
    find(MODULES, file).is_some()
        || is_proxy(file)
        || UBISOFT_FILES.contains(&file)
        || is_phosphor(file)
        || matches!(file, "vulkan-1.dll" | "nvlowlatencyvk.dll" | "nvunityplugin.dll")
        || ["nvngx_", "libxess", "amd_fidelityfx", "ffx_", "sl."].iter().any(|start| file.starts_with(start))
        || frame_gen::tool_of(file) != 0
        || hdr::is_reshade_addon(file)
        || hdr::Tool::from_module(file).is_some()
}

/// The filter DLLs of Phosphor, a CRT filter app.
pub fn is_phosphor(file: &str) -> bool {
    matches!(file, "phosphor_dx.dll" | "phosphor_dx32.dll" | "phosphor_layer.dll")
}

/// RTSS writes a 59.94 limit as 5994 and the denominator 100. Whole frames a second; 0: no limit.
pub fn rtss_limit_fps(limit: i32, denominator: i32) -> i32 {
    (f64::from(limit.max(0)) / f64::from(denominator.max(1))).round() as i32
}

/// What was seen beside the game and in it.
#[derive(Clone, Debug)]
pub struct State {
    /// Running programs.
    pub processes: BTreeSet<Overlay>,
    /// Loaded in the game.
    pub modules: BTreeSet<Overlay>,
    /// Windows over the game.
    pub windows: BTreeSet<Overlay>,
    /// Anti-cheat can block reading the game.
    pub modules_readable: bool,
    /// The game takes a composed way to the screen.
    pub composed: bool,
    /// RTSS's limit for this game; 0: none, None: unknown.
    pub rtss_limit: Option<i32>,
    pub sensor_apps: BTreeSet<&'static str>,
    pub fossilize_every_frame: bool,
    /// Windows' Fault Tolerant Heap is on for this game.
    pub fth_active: bool,
    /// On Windows' list of games; None: unknown, or Game Mode is off.
    pub game_mode_listed: Option<bool>,
    /// Phosphor in this game: whether its filter is on, and its GPU time per frame in ms (0 or less: not measured yet).
    pub phosphor: Option<(bool, f32)>,
}

impl Default for State {
    fn default() -> Self {
        Self {
            processes: BTreeSet::new(),
            modules: BTreeSet::new(),
            windows: BTreeSet::new(),
            modules_readable: true,
            composed: false,
            rtss_limit: None,
            sensor_apps: BTreeSet::new(),
            fossilize_every_frame: false,
            fth_active: false,
            game_mode_listed: None,
            phosphor: None,
        }
    }
}

#[derive(Clone, Copy, Debug, PartialEq, Eq, PartialOrd, Ord)]
pub enum Kind {
    /// Another frame limiter or frame generator that works on the same frames as Flatline's cap.
    Conflict,
    /// Possibly adds delay or frame time.
    Latency,
    /// Only listed, never warned about.
    Info,
}

#[derive(Clone, Debug, PartialEq)]
pub struct Finding {
    pub overlay: Overlay,
    pub kind: Kind,
    /// One plain sentence or two.
    pub summary: Cow<'static, str>,
    /// How to turn it off or make it harmless; may be empty.
    pub steps: Cow<'static, str>,
    /// Flatline may offer to close its program.
    pub closable: bool,
}

#[derive(Default)]
struct Findings(Vec<Finding>);

impl Findings {
    fn add(
        &mut self,
        overlay: Overlay,
        kind: Kind,
        summary: impl Into<Cow<'static, str>>,
        steps: impl Into<Cow<'static, str>>,
    ) -> &mut Finding {
        self.0.push_mut(Finding { overlay, kind, summary: summary.into(), steps: steps.into(), closable: false })
    }

    fn info(
        &mut self,
        when: bool,
        overlay: Overlay,
        summary: impl Into<Cow<'static, str>>,
        steps: impl Into<Cow<'static, str>>,
    ) {
        if when {
            self.add(overlay, Kind::Info, summary, steps);
        }
    }
}

/// Conflicts first, then what may add delay, then the rest.
pub fn assess(s: &State) -> Vec<Finding> {
    let mut out = Findings::default();
    let runs = |overlay| s.processes.contains(&overlay);
    let inside = |overlay| s.modules.contains(&overlay);
    let on_top = |overlay| s.windows.contains(&overlay);
    let afterburner = runs(Overlay::Afterburner);

    // RTSS is a conflict only when it is in this game, or can't be ruled out, and has a limit.
    let rtss = runs(Overlay::Rtss);
    let rtss_inside = inside(Overlay::Rtss) || (rtss && !s.modules_readable);
    if rtss_inside && s.rtss_limit != Some(0) {
        let summary: Cow<str> = match s.rtss_limit {
            Some(fps) => {
                format!("RTSS is also limiting this game to {fps} fps, so two limiters fight over each frame.").into()
            }
            None => "RTSS is in this game and may be limiting its frames too, so two limiters could fight over each \
                     frame."
                .into(),
        };
        let mut steps = String::from(
            "In RTSS, click Add (+) at the bottom left and pick this game's .exe. Then either:\n\
             • Set its Framerate limit to 0, or\n\
             • Set Application detection level to None, so RTSS leaves this game alone\n\
             RTSS can keep running.",
        );
        if afterburner {
            steps.push_str(
                "\n\nAfterburner starts RTSS and reopens it if it's closed, so closing RTSS won't stick. To stop \
                 Afterburner starting it, open Afterburner Settings:\n\
                 • Monitoring: untick \"Show in On-Screen Display\" for every item\n\
                 • Turn off its on-screen display, screen capture, video capture and benchmark hotkeys\n\
                 Your undervolt profile doesn't need RTSS.",
            );
        } else if rtss {
            steps.push_str("\n\nClosing RTSS also works: its hooks leave the game when the game restarts.");
        }
        out.add(Overlay::Rtss, Kind::Conflict, summary, steps).closable = rtss && !afterburner;
    } else if rtss_inside {
        let text = "RTSS is in this game but isn't limiting frames, so it can stay.";
        out.add(Overlay::Rtss, Kind::Info, text, "");
    } else if rtss {
        let text = "RTSS is running but hasn't loaded into this game.";
        out.add(Overlay::Rtss, Kind::Info, text, "");
    }
    if runs(Overlay::SpecialK) || inside(Overlay::SpecialK) {
        let text = "Special K can pace and limit this game's frames on top of Flatline's cap.";
        let steps = "Turn off Special K's frame limiter for this game, or close Special K.\n\
                     If it's loaded in the game, it leaves when the game restarts.";
        out.add(Overlay::SpecialK, Kind::Conflict, text, steps).closable = runs(Overlay::SpecialK);
    }
    if runs(Overlay::LosslessScaling) {
        let text = "Lossless Scaling adds its own frame generation and pacing on top of the game.";
        let steps = "Turn off scaling for this game in Lossless Scaling, or close it.";
        out.add(Overlay::LosslessScaling, Kind::Conflict, text, steps).closable = true;
    }

    for overlay in &s.windows {
        let (kind, effect) = if s.composed {
            (Kind::Latency, ", which can make Windows add about one frame of delay")
        } else {
            (Kind::Info, ", but it isn't slowing it down")
        };
        let summary = format!("The {} is showing over the game{effect}.", overlay.name());
        out.add(*overlay, kind, summary, overlay.window_steps());
    }

    if s.fossilize_every_frame {
        let text = "Steam's shader recorder is in its every-frame mode for this game, which adds CPU time to each \
                    frame.";
        let steps = "Steam > Settings > Downloads > turn off Shader Pre-Caching, then restart the game. If shader \
                     stutter gets worse, turn it back on.";
        out.add(Overlay::Fossilize, Kind::Latency, text, steps);
    }
    if s.fth_active {
        let text = "Windows added extra crash checks (Fault Tolerant Heap) to this game after it crashed before. They \
                    can cause stutter.";
        let steps = "To remove them: press Win+R, type regedit and click Yes. Paste this into the address bar at the \
                     top:\n\
                     HKEY_LOCAL_MACHINE\\SOFTWARE\\Microsoft\\FTH\\State\n\
                     Delete only the entry with this game's path, then restart the game. Windows adds it again only if \
                     the game keeps crashing.";
        out.add(Overlay::FaultTolerantHeap, Kind::Latency, text, steps);
    }
    out.info(afterburner, Overlay::Afterburner, "Afterburner is running. It doesn't limit frames, so it can stay.", "");
    out.info(
        inside(Overlay::Reshade),
        Overlay::Reshade,
        "ReShade is loaded. It costs GPU time for the effects you turn on, and can stay.",
        "To see its cost, toggle its effects off and on and watch Flatline's frame times.",
    );
    out.info(
        inside(Overlay::Steam),
        Overlay::Steam,
        "Steam's overlay is loaded and usually costs very little. If a controller causes hitches, try Steam > \
         right-click the game > Properties > Controller > Disable Steam Input.",
        "To turn it off: in Steam, right-click the game > Properties > General > turn off \"Enable the Steam Overlay \
         while in-game\".",
    );
    out.info(
        inside(Overlay::Discord) && !on_top(Overlay::Discord),
        Overlay::Discord,
        "Discord's in-game overlay is loaded into the game.",
        Overlay::Discord.window_steps(),
    );
    out.info(inside(Overlay::Obs), Overlay::Obs, "OBS is capturing this game. Recording costs some GPU time.", "");
    out.info(
        inside(Overlay::OptiScaler),
        Overlay::OptiScaler,
        "OptiScaler is installed in this game (a mod for upscaling and extra frames).",
        "",
    );
    out.info(
        runs(Overlay::GameBar) && !on_top(Overlay::GameBar),
        Overlay::GameBar,
        "Xbox Game Bar is open.",
        Overlay::GameBar.window_steps(),
    );
    out.info(
        runs(Overlay::Overwolf) && !on_top(Overlay::Overwolf),
        Overlay::Overwolf,
        "Overwolf is running. Its in-game apps draw over games.",
        "",
    );
    out.info(
        runs(Overlay::Medal) && !on_top(Overlay::Medal),
        Overlay::Medal,
        "Medal is running and may be recording in the background.",
        "",
    );
    out.info(
        runs(Overlay::WallpaperEngine),
        Overlay::WallpaperEngine,
        "Wallpaper Engine is running and uses the GPU.",
        "In Wallpaper Engine's settings, set \"Other application fullscreen\" to Pause.",
    );
    out.info(
        runs(Overlay::Nahimic) || inside(Overlay::Nahimic),
        Overlay::Nahimic,
        "Nahimic audio is running. It's a known cause of stutter in some games.",
        "If you see stutter, turn off the Nahimic service in Services (press Win+R, type services.msc), or uninstall \
         Nahimic.",
    );
    out.info(
        inside(Overlay::Epic),
        Overlay::Epic,
        "Epic Games' overlay is loaded in this game. It costs very little unless it shows something.",
        "",
    );
    out.info(
        inside(Overlay::Ea),
        Overlay::Ea,
        "The EA app's overlay is loaded in this game. It costs very little unless it shows something.",
        "EA app > Settings > Application > turn off In-game overlay, then restart the game.",
    );
    out.info(
        inside(Overlay::Ubisoft),
        Overlay::Ubisoft,
        "Ubisoft Connect's overlay is loaded in this game. It costs very little unless it shows something.",
        "Ubisoft Connect > Settings > General > turn off the in-game overlay, then restart the game.",
    );
    out.info(
        inside(Overlay::Gog),
        Overlay::Gog,
        "GOG Galaxy's overlay is loaded in this game. It costs very little unless it shows something.",
        "GOG Galaxy > Settings > Game features > turn off Overlay, then restart the game.",
    );
    out.info(
        inside(Overlay::Overwolf) && !on_top(Overlay::Overwolf) && !runs(Overlay::Overwolf),
        Overlay::Overwolf,
        "Overwolf's overlay is loaded in this game.",
        Overlay::Overwolf.window_steps(),
    );
    out.info(
        inside(Overlay::NvidiaCapture),
        Overlay::NvidiaCapture,
        "NVIDIA's capture helper is loaded. It loads even with NVIDIA's overlay off, and costs very little.",
        "To stop Instant Replay and recording: NVIDIA app > Settings > Features > turn off NVIDIA Overlay. The helper \
         may still load, and that's fine.",
    );
    out.info(
        inside(Overlay::Amd),
        Overlay::Amd,
        "AMD Software's overlay is loaded. It loads while AMD Software runs, even with its overlay off.",
        "Close AMD Software while you play. Turning off its In-Game Overlay (Settings > Preferences) may not unload it.",
    );
    if !s.sensor_apps.is_empty() {
        let names = Vec::from_iter(s.sensor_apps.iter().copied()).join(", ");
        out.info(
            true,
            Overlay::SensorApps,
            format!(
                "Hardware, RGB or sensor apps are running in the background ({names}). On some PCs they cause stutter."
            ),
            "Close them while you play, or stop them from starting with Windows (Task Manager > Startup apps; Startup \
             on Windows 10). Keep any app that runs your fan or pump speeds.",
        );
    }
    out.info(
        runs(Overlay::OledTextFix) && !on_top(Overlay::OledTextFix),
        Overlay::OledTextFix,
        "OLEDTextFix is running and isn't drawing over this game.",
        Overlay::OledTextFix.window_steps(),
    );
    for (overlay, exclude) in [
        (Overlay::PureType, "Settings > Process Blacklist"),
        (Overlay::MacType, "its exclude list (MacType Wizard or its ini file)"),
    ] {
        let name = overlay.name();
        let effect = if inside(overlay) {
            "is changing how this game draws text. Anti-cheat may block or flag it."
        } else if runs(overlay) && !s.modules_readable {
            "is running and may be inside this game, which anti-cheat may block or flag."
        } else {
            continue;
        };
        let steps = format!("Add this game to {name}'s {exclude}, then restart the game.");
        out.info(true, overlay, format!("{name} {effect}"), steps);
    }
    out.info(
        s.game_mode_listed == Some(false),
        Overlay::GameModeList,
        "Windows doesn't recognize this as a game, so Game Mode may stay off for it.",
        "While the game is running, press Win+G, open Settings > General and check \"Remember this is a game\".",
    );
    if let Some((on, gpu_ms)) = s.phosphor {
        out.info(
            true,
            Overlay::Phosphor,
            phosphor_text(on, gpu_ms),
            "Its effect on input lag: Analyzer > Latency compares frames with the filter off and on by itself. Switch \
             it with Ctrl+F10 in the game.",
        );
    }
    out.0.sort_by_key(|finding| finding.kind);
    out.0
}

fn phosphor_text(on: bool, gpu_ms: f32) -> Cow<'static, str> {
    if !on {
        "Phosphor is in this game with its filter off, so it adds nothing.".into()
    } else if gpu_ms > 0.0 {
        let decimals = if gpu_ms < 10.0 { 2 } else { 1 };
        format!("Phosphor's CRT filter is on: it adds about {gpu_ms:.decimals$} ms of GPU time per frame.").into()
    } else {
        "Phosphor's CRT filter is on. Its time per frame shows once it has measured a few frames.".into()
    }
}

/// "RTSS and Special K"; empty when nothing conflicts.
pub fn conflict_names(findings: &[Finding]) -> String {
    let names: Vec<_> = findings.iter().filter(|f| f.kind == Kind::Conflict).map(|f| f.overlay.name()).collect();
    match names.split_last() {
        Some((last, before)) if !before.is_empty() => format!("{} and {last}", before.join(", ")),
        _ => names.concat(),
    }
}

/// For the report: a line for each finding.
pub fn report_text(findings: &[Finding], modules_readable: bool) -> String {
    let mut out = String::new();
    for finding in findings {
        let tag = match finding.kind {
            Kind::Conflict => "Needs fixing: ",
            Kind::Latency => "Might add delay: ",
            Kind::Info => "Fine to keep: ",
        };
        out.extend([tag, &finding.summary, "\n"]);
    }
    if !modules_readable {
        out.push_str(
            "Couldn't check what's loaded inside the game: its anti-cheat blocks it. Apps running beside it were still \
             checked.\n",
        );
    }
    if out.is_empty() {
        out.push_str("No other overlays or frame tools seen.\n");
    }
    out
}
