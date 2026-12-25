//! Which window is a game, and what can be seen of it from outside: its size, its display and its upscaler.

use crate::probe;
use crate::trace::{self, Path as PresentPath};
use crate::win::{self, Mode};
use appkit::sys::{exe_path, ticks};
use flatline_core::games::{self, Verdict};
use flatline_core::overlays;
use flatline_core::presentation::{self, graphics_api, Grade, Info};
use flatline_core::rules::Rules;
use flatline_core::settings::Settings;
use flatline_core::text::{self, file_name, lower, split_list};
use flatline_core::upscaler::{self, DriverDlss, PresetSource, preset_summary};
use std::collections::HashMap;
use std::path::Path;
use windows::Win32::Foundation::HWND;
use windows::Win32::UI::HiDpi::GetDpiForWindow;
use windows::Win32::UI::WindowsAndMessaging::*;

#[derive(Clone, Copy, Debug, Default, PartialEq, Eq)]
pub enum WindowMode {
    #[default]
    Windowed,
    Borderless,
    /// Fills the display, which runs below the mode picked in Windows.
    LikelyExclusive,
}

impl WindowMode {
    pub fn name(self) -> &'static str {
        match self {
            Self::Windowed => "Windowed",
            Self::Borderless => "Borderless",
            Self::LikelyExclusive => "Likely exclusive",
        }
    }
}

/// Where the render size comes from.
#[derive(Clone, Copy, Debug, Default, PartialEq, Eq)]
pub enum RenderFrom {
    #[default]
    Unknown,
    /// The render scale in Settings.
    Scale,
    /// Nothing upscales: the size the game presents at.
    Native,
    /// Read in the game, from DLSS or XeSS.
    Game,
}

pub type Size = (i32, i32);

/// The measured game. None of it is a guess: what isn't known is None or empty.
#[derive(Clone, Debug, Default, PartialEq)]
pub struct Game {
    pub pid: u32,
    /// File name.
    pub exe: String,
    pub path: String,
    pub title: String,
    pub window: isize,
    pub monitor: isize,
    /// `\\.\DISPLAY1`
    pub device: String,
    pub dpi: u32,
    pub display: Size,
    /// The display's mode picked in Windows Settings.
    pub desktop: Size,
    pub client: Size,
    pub hz: i32,
    /// The highest rate at this resolution.
    pub max_hz: i32,
    pub mode: WindowMode,
    /// It runs full screen, but its window has another size than the display.
    pub mismatch: bool,
    pub present: Option<Size>,
    pub render: Option<Size>,
    pub render_from: RenderFrom,
    pub output: Option<Size>,
    /// "DLSS 310.4.0 (driver)"
    pub upscaler: String,
    /// "RR + FG"
    pub upscaler_extra: String,
    /// "Balanced", "Off"
    pub quality: String,
    /// "K", "Default", "—"
    pub preset: String,
    pub runtime: String,
    /// "DX12", from the game's DLLs; empty: not known.
    pub api: String,
    pub model: String,
    pub mpo: Option<bool>,
    pub mpo_off: Option<&'static str>,
    pub trace: trace::State,
    pub trace_error: u32,
}

impl Game {
    pub fn exclusive(&self) -> bool {
        self.mode == WindowMode::LikelyExclusive
    }

    pub fn grade(&self) -> Option<Grade> {
        presentation::grade(&self.model, self.exclusive())
    }

    pub fn info(&self) -> Info<'_> {
        Info {
            game: self.pid != 0,
            model: &self.model,
            exclusive: self.exclusive(),
            mpo: self.mpo,
            mpo_off: self.mpo_off,
            runtime: &self.runtime,
            collector: match self.trace {
                trace::State::Running => "ETW",
                trace::State::Denied => "ETW denied",
                trace::State::Failed | trace::State::Missing => "ETW error",
                _ => "ETW stopped",
            },
        }
    }
}

/// A game's DLLs, read once when it is first seen: a few milliseconds, from outside, so the game isn't paused. Loads
/// after that arrive as events and ask for another reading.
#[derive(Default)]
pub struct Modules {
    pub pid: u32,
    pub paths: Vec<String>,
    /// False when anti-cheat blocks reading the game.
    pub readable: bool,
    /// Changes with every reading.
    pub version: u32,
    read_at: u64,
    reads: u32,
}

impl Modules {
    pub fn read(&mut self, pid: u32) {
        if pid != self.pid {
            self.reads = 0;
        }
        self.pid = pid;
        let paths = probe::module_paths(pid);
        self.readable = paths.is_some();
        self.paths = paths.unwrap_or_default();
        self.version += 1;
        self.reads += 1;
        self.read_at = ticks();
    }

    pub fn of(&mut self, pid: u32) -> &Self {
        if pid != self.pid {
            self.read(pid);
        }
        self
    }
}

/// What the limiter's DLL reads in the game about its upscaler.
#[derive(Clone, Copy, Debug, Default, PartialEq)]
pub struct InGame {
    /// The DLL runs in this game and is new enough to know.
    pub hooked: bool,
    /// The upscaler ran in the last 2 seconds.
    pub recent: bool,
    /// 1 DLSS, 2 DLSS with ray reconstruction, 3 XeSS.
    pub upscaler: u32,
    pub quality: i32,
    pub preset: i32,
    pub render: Size,
    pub output: Size,
}

pub const UPSCALER_DLSS: u32 = 1;
pub const UPSCALER_DLSS_RR: u32 = 2;
pub const UPSCALER_XESS: u32 = 3;

/// Parts of DLSS, one bit each.
pub mod dlss {
    pub const SR: u32 = 1;
    pub const RR: u32 = 2;
    pub const FG: u32 = 4;
}

/// What the NVIDIA driver says about DLSS in this game. Presets in the order SR, RR, FG; -1: not known.
#[derive(Clone, Copy, Debug, PartialEq)]
pub struct DriverSide {
    /// The parts the driver supplies itself.
    pub supplies: u32,
    pub applied: [i32; 3],
    /// Set in the game's driver profile.
    pub forced: [i32; 3],
}

impl Default for DriverSide {
    fn default() -> Self {
        Self { supplies: 0, applied: [-1; 3], forced: [-1; 3] }
    }
}

#[derive(Default)]
struct Upscaling {
    seen: (u32, u32, u32),
    name: String,
    extra: String,
    parts: u32,
}

impl Upscaling {
    /// Worked out again only when the game's DLLs or the driver's part change.
    fn update(&mut self, modules: &Modules, supplies: u32) {
        let seen = (modules.pid, modules.version, supplies);
        if seen == self.seen {
            return;
        }
        *self = Self { seen, ..Self::default() };
        let found = upscaler::detect(&modules.paths);
        let dlss = found.name == "DLSS";
        for (part, on) in [
            (dlss::SR, dlss && found.super_resolution),
            (dlss::RR, dlss && found.ray_reconstruction),
            (dlss::FG, found.frame_generation && (dlss || found.name.is_empty())),
        ] {
            self.parts |= if on { part } else { 0 };
        }
        let extras: Vec<_> = [(found.ray_reconstruction, "RR"), (found.frame_generation, "FG")]
            .into_iter()
            .filter_map(|(on, name)| on.then_some(name))
            .collect();
        self.extra = extras.join(" + ");
        if found.name.is_empty() {
            if !self.extra.is_empty() {
                self.name = "Frame generation".into();
                self.extra.clear();
            }
            return;
        }
        // With the override on, the driver loads its own newest DLSS, not the game's file.
        let rr_only = lower(&found.module).ends_with("nvngx_dlssd.dll");
        let (part, folder) = if rr_only { (dlss::RR, "dlssd") } else { (dlss::SR, "dlss") };
        let from_driver = if !found.driver_module.is_empty() {
            probe::driver_dlss_version(Path::new(&found.driver_module)).or(Some(String::new()))
        } else if dlss && supplies & part != 0 {
            probe::newest_driver_dlss(folder)
        } else {
            None
        };
        let driver = from_driver.is_some();
        let version = from_driver.or_else(|| win::file_version(Path::new(&found.module))).unwrap_or_default();
        self.name = [found.name, &version, if driver { "(driver)" } else { "" }]
            .into_iter()
            .filter(|t| !t.is_empty())
            .collect::<Vec<_>>()
            .join(" ");
    }
}

/// Finds games and measures them. Lives on the engine's thread.
#[derive(Default)]
pub struct Detector {
    pub modules: Modules,
    /// The graphics API, and the DLLs (their version) and runtime it came from.
    api: (u32, String, String),
    lists: (String, String),
    blocked: Vec<String>,
    allowed: Vec<String>,
    /// The last app in front that Flatline left alone, for the report.
    pub skipped: Option<(String, Verdict)>,
    /// Whether the modules last read look like a game's.
    windowed: (u32, bool),
    max_hz: HashMap<(String, i32, i32), i32>,
    upscaling: Upscaling,
    mpo_off: Option<Option<&'static str>>,
}

/// An app in front that may be measured.
pub struct Candidate {
    pub pid: u32,
    pub path: String,
}

impl Detector {
    pub fn verdict(&mut self, set: &Settings, path: &str) -> Verdict {
        if (&self.lists.0, &self.lists.1) != (&set.exclusions, &set.always_games) {
            self.lists = (set.exclusions.clone(), set.always_games.clone());
            self.blocked = split_list(&set.exclusions);
            self.allowed = split_list(&set.always_games);
        }
        let windows = if path.contains(['\\', '/']) { win::windows_folder() } else { "" };
        games::classify(path, windows, &self.blocked, &self.allowed)
    }

    /// The display's modes can be others now.
    pub fn displays_changed(&mut self) {
        self.max_hz.clear();
    }

    /// The parts of DLSS the game has loaded.
    pub fn dlss_parts(&self) -> u32 {
        self.upscaling.parts
    }

    pub fn candidate(&mut self, w: HWND, set: &Settings, rules: &Rules, picked: &str) -> Option<Candidate> {
        // SAFETY: questions about a window; one that is gone answers with zeros.
        let usable = unsafe {
            IsWindowVisible(w).as_bool()
                && !IsIconic(w).as_bool()
                && GetAncestor(w, GA_ROOT) == w
                && GetWindowLongPtrW(w, GWL_EXSTYLE) as u32 & WS_EX_TOOLWINDOW.0 == 0
        };
        if !usable || win::is_cloaked(w) {
            return None;
        }
        let pid = win::window_pid(w);
        if pid == 0 || pid == std::process::id() {
            return None;
        }
        let path = win::process_path(pid)?;
        let verdict = self.verdict(set, &path);
        if verdict.is_blocked() {
            let name = file_name(&path);
            if self.skipped.as_ref().is_none_or(|s| s.0 != name) {
                self.skipped = Some((name.to_owned(), verdict));
            }
            return None;
        }
        let r = win::client_rect(w)?;
        if r.right - r.left < 320 || r.bottom - r.top < 200 {
            return None;
        }
        let game = verdict == Verdict::UserAllowed || self.looks_like_game(w, pid, &path, rules, picked);
        game.then_some(Candidate { pid, path })
    }

    /// Full-screen windows, games with a profile and the picked app are games. A smaller window counts when its program
    /// has a 3D runtime loaded and isn't a common desktop app.
    fn looks_like_game(&mut self, w: HWND, pid: u32, path: &str, rules: &Rules, picked: &str) -> bool {
        if let (Some(r), Some(m)) = (win::window_rect(w), win::monitor(win::monitor_of_window(w))) {
            let a = m.area;
            if r.left <= a.left && r.top <= a.top && r.right >= a.right && r.bottom >= a.bottom {
                return true;
            }
        }
        let name = file_name(path);
        if lower(name) == lower(picked) || rules.get(name).is_some() {
            return true;
        }
        // Its 3D runtime may still be loading: look again every 10 seconds for its first minute in front.
        let m = &mut self.modules;
        let known = m.pid == pid && self.windowed.0 == m.version;
        if !known {
            m.of(pid);
        } else if !self.windowed.1 && m.reads < 7 && ticks() - m.read_at >= 10_000 {
            m.read(pid);
        }
        if self.windowed.0 != m.version {
            self.windowed = (m.version, games::looks_like_windowed_game(path, &m.paths));
        }
        self.windowed.1
    }

    pub fn measure(
        &mut self,
        w: HWND,
        app: Candidate,
        set: &Settings,
        path: PresentPath,
        inside: InGame,
        driver: DriverSide,
    ) -> Option<Game> {
        let client = win::client_rect(w)?;
        let handle = win::monitor_of(&client);
        let monitor = win::monitor(handle)?;
        let (now, desktop) = win::display_modes(&monitor.device)?;
        let area = monitor.area;
        let near = |a: i32, b: i32| (a - b).abs() <= 2;
        let fills = near(client.left, area.left)
            && near(client.top, area.top)
            && near(client.right, area.right)
            && near(client.bottom, area.bottom);
        let pixels = |m: Mode| i64::from(m.width) * i64::from(m.height);
        let mode = match fills {
            false => WindowMode::Windowed,
            true if pixels(now) < pixels(desktop) => WindowMode::LikelyExclusive,
            true => WindowMode::Borderless,
        };
        let client = (client.right - client.left, client.bottom - client.top);
        let version = self.modules.of(app.pid).version;
        if (self.api.0, &self.api.1) != (version, &path.runtime) {
            let name = graphics_api(&self.modules.paths, &path.runtime, 0, win::windows_folder());
            self.api = (version, path.runtime.clone(), name);
        }
        let mut g = Game {
            pid: app.pid,
            exe: file_name(&app.path).to_owned(),
            title: win::window_title(w),
            window: w.0 as isize,
            monitor: handle.0 as isize,
            // SAFETY: asks about a window; 0 when it is gone.
            dpi: match unsafe { GetDpiForWindow(w) } {
                0 => 96,
                dpi => dpi,
            },
            display: (now.width, now.height),
            desktop: (desktop.width, desktop.height),
            client,
            hz: now.hz,
            max_hz: *self
                .max_hz
                .entry((monitor.device.clone(), now.width, now.height))
                .or_insert_with(|| win::max_refresh(&monitor.device, now)),
            mode,
            mismatch: fills
                && !(near(client.0, area.right - area.left) && near(client.1, area.bottom - area.top)),
            present: path.size,
            runtime: path.runtime,
            api: self.api.2.clone(),
            model: path.model,
            mpo: path.mpo,
            // Changes only with a restart of Windows' desktop or of the PC.
            mpo_off: *self.mpo_off.get_or_insert_with(|| {
                presentation::mpo_off_setting(
                    win::machine_u32("SYSTEM\\CurrentControlSet\\Control\\GraphicsDrivers", "DisableOverlays"),
                    win::machine_u32("SOFTWARE\\Microsoft\\Windows\\Dwm", "OverlayTestMode"),
                )
            }),
            trace: path.state,
            trace_error: path.error,
            device: monitor.device,
            path: app.path,
            ..Game::default()
        };
        self.modules.of(g.pid);
        self.upscaling.update(&self.modules, driver.supplies);
        describe_upscaler(&mut g, &self.upscaling, inside, driver);
        if g.render_from == RenderFrom::Unknown
            && set.render_scale_pct > 0
            && let Some((w, h)) = g.present
        {
            let scaled = |size| presentation::scaled_dimension(size, set.render_scale_pct);
            g.render = Some((scaled(w), scaled(h)));
            g.render_from = RenderFrom::Scale;
        }
        g.output = g.output.or(g.present);
        Some(g)
    }
}

/// The upscaler, its quality and its preset, and the sizes the DLL reads in the game.
fn describe_upscaler(g: &mut Game, found: &Upscaling, inside: InGame, driver: DriverSide) {
    g.upscaler = found.name.clone();
    g.upscaler_extra = found.extra.clone();
    let mut parts = found.parts;
    let sized = |s: Size| (s.0 > 0 && s.1 > 0).then_some(s);
    let mut game_preset = [-1; 2];
    if inside.hooked && inside.recent && sized(inside.render).is_some() {
        g.render = sized(inside.render);
        g.render_from = RenderFrom::Game;
        g.output = sized(inside.output);
        let dlss = inside.upscaler != UPSCALER_XESS;
        if g.upscaler.is_empty() {
            g.upscaler = if dlss { "DLSS" } else { "XeSS" }.into();
        }
        g.quality = match upscaler::quality_name(inside.quality, dlss) {
            "" => "—",
            name => name,
        }
        .into();
        if dlss {
            g.preset = "—".into();
            let rr = inside.upscaler == UPSCALER_DLSS_RR;
            game_preset[usize::from(rr)] = inside.preset;
            parts |= if rr { dlss::RR } else { dlss::SR };
        }
    } else if inside.hooked
        && !inside.recent
        && g.present.is_some()
        && (g.upscaler.is_empty() || g.upscaler.starts_with("DLSS") || g.upscaler.starts_with("XeSS"))
    {
        // DLSS and XeSS are watched and idle. FSR and a game's own scaler can't be seen, so they stay unknown.
        g.render = g.present;
        g.render_from = RenderFrom::Native;
        if !g.upscaler.is_empty() {
            g.quality = "Off".into();
            if g.upscaler.starts_with("DLSS") {
                g.preset = "—".into();
            }
        }
    }
    let source = |i: usize, part: u32| PresetSource {
        used: parts & part != 0,
        applied: driver.applied[i],
        forced: driver.forced[i],
        game: game_preset.get(i).copied().unwrap_or(-1),
    };
    let preset = preset_summary(&source(0, dlss::SR), &source(1, dlss::RR), &source(2, dlss::FG));
    if !preset.is_empty() {
        g.preset = preset;
    }
}

/// The DLSS part a file of the driver holds, as a bit.
pub fn part_bit(part: DriverDlss) -> u32 {
    match part {
        DriverDlss::SuperResolution => dlss::SR,
        DriverDlss::RayReconstruction => dlss::RR,
        DriverDlss::FrameGeneration => dlss::FG,
    }
}

/// Windows with a title, one per app, for the app picker.
pub fn running_apps(detector: &mut Detector, set: &Settings) -> Vec<(u32, String, String)> {
    let mut out: Vec<(u32, String, String)> = Vec::new();
    // SAFETY: the window at the front of the list, then each one below it.
    let mut at = unsafe { GetTopWindow(None) }.unwrap_or_default();
    for _ in 0..4096 {
        if at.is_invalid() {
            break;
        }
        // SAFETY: questions about a window.
        let shown = unsafe {
            IsWindowVisible(at).as_bool() && GetWindowLongPtrW(at, GWL_EXSTYLE) as u32 & WS_EX_TOOLWINDOW.0 == 0
        };
        let title = if shown && !win::is_cloaked(at) { win::window_title(at) } else { String::new() };
        let pid = win::window_pid(at);
        if !title.is_empty()
            && pid != std::process::id()
            && !out.iter().any(|a| a.0 == pid)
            && let Some(path) = win::process_path(pid)
            && !detector.verdict(set, &path).is_blocked()
        {
            out.push((pid, file_name(&path).to_owned(), title));
        }
        // SAFETY: a window that is gone ends the walk.
        at = unsafe { GetWindow(at, GW_HWNDNEXT) }.unwrap_or_default();
    }
    out.sort_by_key(|a| lower(&a.1));
    out
}

/// Whether a file name is one of ours.
pub fn is_ours(path: &str) -> bool {
    exe_path().file_name().is_some_and(|n| n.eq_ignore_ascii_case(text::file_name(path)))
}

/// Proxy DLLs (dxgi.dll beside a game) say what they are in their product name.
pub fn product_of_proxy(path: &str) -> String {
    let file = lower(file_name(path));
    let windows = format!("{}\\", lower(win::windows_folder()));
    if overlays::is_proxy(&file) && !lower(path).starts_with(&windows) {
        win::file_product(Path::new(path)).unwrap_or_default()
    } else {
        String::new()
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    fn game() -> Game {
        Game { pid: 5, present: Some((3840, 2160)), ..Game::default() }
    }

    #[test]
    fn what_the_dll_reads_in_the_game_comes_first() {
        let found = Upscaling { name: "DLSS 310.4.0".into(), parts: dlss::SR | dlss::FG, ..Upscaling::default() };
        let inside = InGame {
            hooked: true,
            recent: true,
            upscaler: UPSCALER_DLSS,
            quality: 5,
            preset: 11,
            render: (2227, 1253),
            output: (3840, 2160),
        };
        let mut g = game();
        describe_upscaler(&mut g, &found, inside, DriverSide::default());
        assert_eq!((g.render, g.render_from), (Some((2227, 1253)), RenderFrom::Game));
        assert_eq!((g.quality.as_str(), g.preset.as_str()), ("Balanced", "SR\u{A0}K · FG\u{A0}—"));

        // The driver's own answer wins over the game's.
        let driver = DriverSide { applied: [13, -1, 2], ..DriverSide::default() };
        describe_upscaler(&mut g, &found, inside, driver);
        assert_eq!(g.preset, "SR\u{A0}M · FG\u{A0}B");
    }

    #[test]
    fn an_idle_upscaler_means_native_size() {
        let found = Upscaling { name: "DLSS 3.7.0".into(), parts: dlss::SR, ..Upscaling::default() };
        let inside = InGame { hooked: true, ..InGame::default() };
        let mut g = game();
        describe_upscaler(&mut g, &found, inside, DriverSide::default());
        assert_eq!((g.render, g.render_from), (g.present, RenderFrom::Native));
        assert_eq!((g.quality.as_str(), g.preset.as_str()), ("Off", "—"));

        // FSR can't be seen from there.
        let found = Upscaling { name: "FSR".into(), ..Upscaling::default() };
        let mut g = game();
        describe_upscaler(&mut g, &found, inside, DriverSide::default());
        assert_eq!((g.render, g.render_from), (None, RenderFrom::Unknown));
    }

    #[test]
    fn lists_in_settings_decide_first() {
        let mut d = Detector::default();
        let mut set = Settings::default();
        assert!(d.verdict(&set, "C:\\Program Files\\Mozilla Firefox\\firefox.exe").is_blocked());
        set.always_games = "firefox.exe".into();
        assert!(!d.verdict(&set, "C:\\Program Files\\Mozilla Firefox\\firefox.exe").is_blocked());
        set.exclusions = "mygame.exe".into();
        assert!(d.verdict(&set, "D:\\Games\\mygame.exe").is_blocked());
    }
}
