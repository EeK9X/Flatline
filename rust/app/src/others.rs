//! What runs beside a game and in it: overlays, frame tools, sensor apps, and the signs of NVIDIA Reflex.
//!
//! Everything is looked at once when a game is first measured. After that nothing polls: programs that start or stop and
//! DLLs that load arrive with the frame trace. Only without a trace is the list of programs read again, twice a minute.

use crate::game::{Modules, product_of_proxy};
use crate::probe::{self, Phosphor, ReflexScan};
use crate::shared::{Shared, WM_REFLEX};
use crate::trace::System;
use crate::win;
use appkit::sys::{self, ticks};
use flatline_core::frame_gen::{self, tool};
use flatline_core::hdr;
use flatline_core::overlays::{self, Finding, Kind, Overlay, State};
use flatline_core::reflex::{self, Reflex, Sign};
use flatline_core::text::{file_name, lower};
use std::collections::{BTreeMap, BTreeSet};
use std::sync::Arc;
use windows::Win32::Foundation::HWND;
use windows::Win32::System::Threading::{PROCESS_QUERY_LIMITED_INFORMATION, PROCESS_TERMINATE, TerminateProcess};

const RTSS_LOADERS: [&str; 2] = ["rtsshooksloader64.exe", "rtsshooksloader.exe"];
/// Several DLLs load together: read the list once they have settled.
const SETTLE_MS: u64 = 1500;
/// Without a trace, how often the list of programs is read.
const POLL_MS: u64 = 30_000;
/// Without DLL events, when the game's DLLs are read again.
const REREAD_MS: [u64; 2] = [30_000, 120_000];

/// The programs that matter, by number.
#[derive(Default)]
struct Programs {
    tools: BTreeMap<u32, Overlay>,
    /// Closed together with RTSS.
    rtss_loaders: BTreeSet<u32>,
    sensors: BTreeMap<u32, &'static str>,
}

impl Programs {
    /// Whether it is one that matters for the findings.
    fn add(&mut self, pid: u32, exe: &str) -> bool {
        let exe = lower(exe);
        if let Some(tool) = overlays::from_process(&exe) {
            self.tools.insert(pid, tool);
        } else if RTSS_LOADERS.contains(&exe.as_str()) {
            self.rtss_loaders.insert(pid);
            return false;
        } else if let Some(app) = overlays::sensor_app(&exe) {
            self.sensors.insert(pid, app);
        } else {
            return false;
        }
        true
    }

    fn remove(&mut self, pid: u32) -> bool {
        self.rtss_loaders.remove(&pid);
        self.tools.remove(&pid).is_some() | self.sensors.remove(&pid).is_some()
    }

    fn scan() -> Self {
        let mut out = Self::default();
        win::for_each_process(|pid, exe| _ = out.add(pid, exe));
        out
    }

    fn pid_of(&self, tool: Overlay) -> Option<u32> {
        self.tools.iter().find(|(_, t)| **t == tool).map(|(pid, _)| *pid)
    }
}

/// Everything known about one game's surroundings.
#[derive(Default)]
pub struct Others {
    pid: u32,
    window: isize,
    exe: String,
    programs: Programs,
    modules_version: u32,
    state: State,
    frame_gen: u32,
    phosphor: bool,
    fossilize_checked: bool,
    pub hdr_tools: Vec<hdr::Tool>,
    reread_at: u64,
    polled_at: u64,
    started_at: u64,
    /// DLL loads the trace told about.
    pub image_events: u32,
    rereads: usize,
    pub reflex: Reflex,
    pub findings: Vec<Finding>,
    /// "RTSS and Special K"
    pub conflicts: String,
    /// "RTSS", "RTSS + Special K", "3 frame tools"
    pub conflicts_short: String,
    /// The overlay says until then that they run.
    pub notice_until: u64,
    /// The conflicting programs that can be closed.
    pub closable: Vec<(&'static str, u32)>,
}

impl Others {
    pub fn pid(&self) -> u32 {
        self.pid
    }

    pub fn modules_readable(&self) -> bool {
        self.state.modules_readable
    }

    /// The tools that could generate frames in the game, as `frame_gen::tool` bits.
    pub fn frame_gen_tools(&self, amd: bool) -> u32 {
        if self.pid == 0 {
            return 0;
        }
        let lossless = self.programs.pid_of(Overlay::LosslessScaling).is_some();
        self.frame_gen | if lossless { tool::LOSSLESS } else { 0 } | if amd { tool::AMD_DRIVER } else { 0 }
    }

    pub fn lossless_pid(&self) -> u32 {
        self.programs.pid_of(Overlay::LosslessScaling).unwrap_or(0)
    }

    pub fn has_phosphor(&self) -> bool {
        self.phosphor
    }

    pub fn has_reshade(&self) -> bool {
        self.state.modules.contains(&Overlay::Reshade)
    }

    /// Called with each measurement of the game; does next to nothing while nothing changes. True: something shown on
    /// the overlay or in the window changed.
    pub fn update(&mut self, now: Seen, modules: &mut Modules, events: Vec<System>, shared: &Arc<Shared>) -> bool {
        let t = ticks();
        let new = now.pid != self.pid;
        let mut changed = new;
        if new {
            // Events so far belong to the last game.
            *self = Self {
                pid: now.pid,
                exe: lower(file_name(now.path)),
                programs: Programs::scan(),
                polled_at: t,
                started_at: t,
                ..Self::default()
            };
            self.state.rtss_limit = self.rtss_limit();
            self.state.fth_active = probe::fault_tolerant_heap(now.path);
            self.state.game_mode_listed = probe::game_mode_listed(now.path);
            self.scan_for_reflex(now.path, &modules.of(now.pid).paths, shared);
        } else {
            for e in events {
                changed |= self.note(e, t);
            }
            if self.image_events == 0 && REREAD_MS.get(self.rereads).is_some_and(|after| t - self.started_at >= *after)
            {
                self.rereads += 1;
                self.reread_at = if self.reread_at == 0 { t } else { self.reread_at };
            }
            if !now.traced && t - self.polled_at >= POLL_MS {
                self.programs = Programs::scan();
                self.polled_at = t;
                changed = true;
            }
        }
        self.window = now.window;
        if self.reread_at != 0 && t >= self.reread_at {
            self.reread_at = 0;
            modules.read(now.pid);
        }
        if new || modules.of(now.pid).version != self.modules_version {
            self.look_inside(modules);
            changed = true;
        }
        let composed = now.model.starts_with("Composed");
        if composed != self.state.composed {
            self.state.composed = composed;
            self.state.windows = if composed { self.windows_over_game() } else { BTreeSet::new() };
            changed = true;
        }
        if changed {
            self.assess(new);
        }
        changed
    }

    /// Looks at everything again now: "Check other apps".
    pub fn refresh(&mut self, modules: &mut Modules) {
        if self.pid == 0 {
            return;
        }
        self.programs = Programs::scan();
        self.polled_at = ticks();
        self.state.rtss_limit = self.rtss_limit();
        modules.read(self.pid);
        self.look_inside(modules);
        self.state.windows = self.windows_over_game();
        self.assess(false);
    }

    /// True: the game sends Reflex markers, which wasn't known before.
    pub fn note_markers(&mut self, seen: bool) -> bool {
        let news = seen && self.pid != 0 && !self.reflex.markers;
        self.reflex.markers |= news;
        news
    }

    /// The background thread has read the game's files.
    pub fn reflex_scanned(&mut self, pid: u32, found: bool) {
        if pid == self.pid {
            self.reflex.in_files = Some(found);
        }
    }

    fn scan_for_reflex(&self, exe: &str, modules: &[String], shared: &Arc<Shared>) {
        let windows = format!("{}\\", lower(win::windows_folder()));
        let folder = reflex::install_folder(exe);
        let own = modules.iter().filter(|m| reflex::is_games_own(m, &folder, &windows) && lower(m) != lower(exe));
        let files = std::iter::once(exe).chain(own.map(String::as_str)).map(Into::into).collect();
        let (pid, shared) = (self.pid, shared.clone());
        ReflexScan::start(files, move |found| shared.post_engine(WM_REFLEX, pid as usize, found.into()));
    }

    fn note(&mut self, e: System, t: u64) -> bool {
        match e {
            System::Started { pid, exe } => {
                let changed = self.programs.add(pid, &exe);
                if self.programs.tools.get(&pid) == Some(&Overlay::Rtss) {
                    self.state.rtss_limit = self.rtss_limit();
                }
                changed
            }
            System::Stopped { pid } => self.programs.remove(pid),
            System::Loaded { pid, file } if pid == self.pid => {
                self.image_events += 1;
                if self.reread_at == 0 && (file.is_empty() || overlays::is_watched(&lower(&file))) {
                    self.reread_at = t + SETTLE_MS;
                }
                false
            }
            System::Loaded { .. } => false,
        }
    }

    fn rtss_limit(&self) -> Option<i32> {
        probe::rtss_limit(self.programs.pid_of(Overlay::Rtss)?, &self.exe)
    }

    fn look_inside(&mut self, modules: &Modules) {
        self.modules_version = modules.version;
        self.state.modules_readable = modules.readable;
        self.state.modules.clear();
        self.hdr_tools.clear();
        self.phosphor = false;
        self.frame_gen =
            if modules.readable { frame_gen::tools_from_modules(&modules.paths) } else { tool::UNREADABLE };
        for path in &modules.paths {
            let path = lower(path);
            let file = file_name(&path);
            self.state.modules.extend(overlays::from_module(&path, &product_of_proxy(&path)));
            self.phosphor |= overlays::is_phosphor(file);
            if let Some(tool) = hdr::Tool::from_module(file)
                && !self.hdr_tools.contains(&tool)
            {
                self.hdr_tools.push(tool);
            }
        }
        self.reflex.module = Sign::from_modules(&modules.paths);
        // Whether Steam's shader recorder writes on every frame is in the game's environment.
        if self.state.modules.contains(&Overlay::Fossilize) && !self.fossilize_checked {
            self.fossilize_checked = true;
            self.state.fossilize_every_frame =
                probe::environment(self.pid).is_some_and(|e| overlays::fossilize_every_frame(&e));
        }
    }

    fn windows_over_game(&self) -> BTreeSet<Overlay> {
        let game = HWND(self.window as *mut _);
        let Some(area) = win::window_rect(game) else { return BTreeSet::new() };
        win::windows_above(game)
            .into_iter()
            .filter(|(_, r)| win::overlap(r, &area).is_some())
            .map(|(w, _)| win::window_pid(w))
            .filter(|pid| *pid != 0 && *pid != std::process::id())
            .filter_map(|pid| overlays::from_window_process(&lower(file_name(&win::process_path(pid)?))))
            .collect()
    }

    fn assess(&mut self, new: bool) {
        self.state.processes = self.programs.tools.values().copied().collect();
        self.state.sensor_apps = self.programs.sensors.values().copied().collect();
        self.state.phosphor = if self.phosphor {
            Phosphor::open(self.pid).and_then(|p| p.read()).map(|s| (s.drawing, s.gpu_ms))
        } else {
            None
        };
        self.findings = overlays::assess(&self.state);
        let conflicts = || self.findings.iter().filter(|f| f.kind == Kind::Conflict);
        self.closable = conflicts()
            .filter(|f| f.closable)
            .flat_map(|f| {
                let own = self.programs.tools.iter().filter(|(_, t)| **t == f.overlay).map(|(pid, _)| pid);
                let loaders = self.programs.rtss_loaders.iter().filter(|_| f.overlay == Overlay::Rtss);
                own.chain(loaders).map(|pid| (f.overlay.name(), *pid))
            })
            .collect();
        let names: Vec<_> = conflicts().map(|f| f.overlay.name()).collect();
        self.conflicts_short = match names[..] {
            [] => String::new(),
            [one] => one.into(),
            [a, b] => format!("{a} + {b}"),
            _ => format!("{} frame tools", names.len()),
        };
        let text = overlays::conflict_names(&self.findings);
        if !text.is_empty() && (new || text != self.conflicts) {
            self.notice_until = ticks() + 15_000;
        }
        self.conflicts = text;
    }
}

/// The game as it was measured just now.
pub struct Seen<'a> {
    pub pid: u32,
    pub window: isize,
    pub path: &'a str,
    pub model: &'a str,
    /// The trace runs, so events tell about programs.
    pub traced: bool,
}

/// Ends a frame limiter the user said may go. Closing its window would only hide it next to the clock.
pub fn quit(pid: u32) -> bool {
    let Some(process) = win::open_process(pid, PROCESS_TERMINATE | PROCESS_QUERY_LIMITED_INFORMATION) else {
        return !win::is_running(pid);
    };
    let still = win::process_path(pid).is_some_and(|p| may_quit(&p));
    // SAFETY: the handle is open and may do this.
    let ended = still && unsafe { TerminateProcess(process.0, 0) }.is_ok();
    // RTSS's loaders can end by themselves once it is gone.
    ended || !win::is_running(pid)
}

/// A number could be another program's by now.
fn may_quit(path: &str) -> bool {
    let exe = lower(file_name(path));
    overlays::from_process(&exe).is_some() || RTSS_LOADERS.contains(&exe.as_str())
}

/// Asks a program's windows to close, like Alt+F4.
pub fn close_windows(pid: u32) {
    for w in win::windows_of(pid) {
        sys::post(w, windows::Win32::UI::WindowsAndMessaging::WM_CLOSE, 0, 0);
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn quitting_rtss_takes_its_loaders_along() {
        let mut others = Others { pid: 7, ..Others::default() };
        for (pid, exe) in [(10, "RTSS.exe"), (11, "RTSSHooksLoader64.exe"), (12, "RTSSHooksLoader.exe"), (13, "a.exe")]
        {
            others.programs.add(pid, exe);
        }
        others.state.modules_readable = true;
        others.state.modules.insert(Overlay::Rtss);
        others.state.rtss_limit = Some(60);
        others.assess(true);
        // Every one has the name that the question and its answer use.
        assert_eq!(others.closable, [("RTSS", 10), ("RTSS", 11), ("RTSS", 12)]);
        for (path, may) in [("C:\\R\\RTSS.exe", true), ("C:\\R\\RTSSHooksLoader64.exe", true), ("C:\\R\\a.exe", false)]
        {
            assert_eq!(may_quit(path), may, "{path}");
        }
    }
}
