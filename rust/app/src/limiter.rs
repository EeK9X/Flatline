//! Which cap applies to which game, how it is held, and what is said about it.
//!
//! `View` is what is known now. The engine works from it, and the window and the overlay show a copy of it, so what
//! they say is what happens.

use crate::drs::{self, Driver, Job, Profile};
use crate::pacer::{GpuCut, HdrFix, Hooks, Pacer, SdrHdr, State, Status, api};
use crate::shared::Config;
use crate::win;
use flatline_core::driver_pacing::{self, Situation, State as DriverPacing};
use flatline_core::hdr;
use flatline_core::hdr_fix::REFERENCE_WHITE_NITS;
use flatline_core::join;
use flatline_core::other_gpu::Vendor;
use flatline_core::rules::{CapMode, Fit, Highlights, Method, Pacing, Rule, TargetWatch, recommended_cap};
use flatline_core::sdr_hdr;
use flatline_core::text::lower;
use std::collections::BTreeSet;
use std::path::PathBuf;

pub const CAPS: std::ops::RangeInclusive<i32> = 20..=500;

#[derive(Clone, Copy, Debug, Default, PartialEq, Eq)]
pub enum Tone {
    #[default]
    Neutral,
    Good,
    Busy,
    Bad,
}

/// Other programs that limit the game's frames too.
#[derive(Clone, Debug, Default, PartialEq)]
pub struct Conflicts {
    pub count: usize,
    /// "RTSS", "RTSS + Special K", "3 frame tools"
    pub short: String,
    /// "RTSS and Special K"
    pub names: String,
}

#[derive(Clone, Debug, Default, PartialEq)]
pub struct View {
    /// The game the limiter is about; stays after it closed. Empty: none yet.
    pub exe: String,
    /// 0: it isn't running.
    pub pid: u32,
    /// The user picked it, instead of the game in front.
    pub picked: bool,
    pub max_hz: f64,
    /// The slider's value while it moves; 0: it doesn't.
    pub drag: i32,
    /// What Flatline does about this game's anti-cheat, for the overlay, and until when (`appkit::sys::ticks`).
    pub anti_cheat_notice: (&'static str, u64),
    /// The power guard's lower cap for this run of the game.
    pub power_cap: Option<i32>,
    /// Average over the last 2 seconds; 0: not measured.
    pub recent_fps: f64,
    /// Whether the game holds the target set in its own limiter.
    pub fit: Fit,
    pub live: Status,
    pub dll_here: bool,
    /// Loaded, but no frame came through although the game shows some.
    pub no_frames: bool,
    pub conflicts: Conflicts,
    /// The game's own Reflex.
    pub reflex: Option<bool>,

    pub driver: Driver,
    /// An AMD or Intel card and no NVIDIA one.
    pub other_card: Option<Vendor>,
    /// What the driver has for the game; None: not read yet.
    pub profile: Option<Profile>,
    pub driver_error: String,
    pub needs_restart: bool,
    /// The normal Flatline runs too: the games are left to it.
    pub normal_runs: bool,
}

impl View {
    pub fn has_game(&self) -> bool {
        !self.exe.is_empty()
    }

    pub fn running(&self) -> bool {
        self.has_game() && self.pid != 0
    }

    pub fn rule(&self, c: &Config) -> Rule {
        rule_for(c, &self.exe)
    }

    pub fn mode(&self, c: &Config) -> CapMode {
        if self.has_game() { self.rule(c).mode } else { CapMode::Off }
    }

    pub fn method(&self, c: &Config) -> Method {
        let own = if self.has_game() { self.rule(c).method } else { Method::Default };
        if own == Method::Default { c.set.default_method } else { own }
    }

    pub fn pacing(&self, c: &Config) -> Pacing {
        self.has_game().then(|| self.rule(c).pacing).flatten().unwrap_or(c.set.pacing)
    }

    pub fn recommended(&self) -> i32 {
        recommended_cap(self.max_hz)
    }

    /// The cap the user asks for; 0: none, or the display isn't known yet.
    pub fn desired(&self, c: &Config) -> i32 {
        if !self.has_game() {
            return 0;
        }
        let rule = self.rule(c);
        match rule.mode {
            CapMode::Off => 0,
            CapMode::Recommended => self.recommended(),
            CapMode::Manual if rule.fps > 0 => rule.fps.clamp(*CAPS.start(), *CAPS.end()),
            CapMode::Manual => self.recommended(),
        }
    }

    /// Why Flatline's own limiter can't run in this game: a few words, and the whole story. None: it can.
    pub fn fallback(&self) -> Option<(&'static str, String)> {
        let live = &self.live;
        Some(match live.state {
            _ if self.normal_runs => (
                "normal Flatline runs",
                "The normal Flatline is running. Both would hold the same game, so this preview leaves the cap to it. \
                 Close the normal one to cap games here."
                    .into(),
            ),
            _ if !self.dll_here => (
                "limiter file missing",
                "FlatlineRustPacer.dll is missing. Keep it in the same folder as Flatline-Rust.exe.".into(),
            ),
            State::Blocked => ("anti-cheat found", live.reason.clone()),
            State::Failed => ("Flatline limiter failed", live.reason.clone()),
            _ if self.join_missed() => ("restart the game", join::wait_text(&live.dxgi_wrapper)),
            _ if self.no_frames => (
                "API not supported",
                "No frame reached Flatline's limiter. The game may draw with an older API it doesn't hook, such as \
                 DirectDraw or Direct3D 8."
                    .into(),
            ),
            _ => return None,
        })
    }

    /// Another tool wraps the game's swap chains, and it made its own before Flatline came: only a restart helps.
    fn join_missed(&self) -> bool {
        let live = &self.live;
        live.state == State::Running && live.dxgi_join == join::WAITING && live.presents == 0 && self.recent_fps > 10.0
    }

    /// Flatline's own limiter holds the cap.
    pub fn using_live(&self, c: &Config) -> bool {
        self.method(c) == Method::Flatline && self.fallback().is_none()
    }

    /// The game's own limiter does: picked, or the user's choice for games with anti-cheat.
    pub fn using_game(&self, c: &Config) -> bool {
        self.has_game()
            && match self.method(c) {
                Method::Game => true,
                Method::Flatline => c.set.anti_cheat_method == Method::Game && self.blocked(),
                _ => false,
            }
    }

    fn blocked(&self) -> bool {
        self.live.state == State::Blocked && !self.live.anti_cheat.is_empty()
    }

    pub fn ready(&self) -> bool {
        self.live.state == State::Running && self.live.hooks == Hooks::Ready
    }

    /// The cap Flatline's own limiter should hold: the slider's while it moves, so a drag shows in the game at once.
    pub fn live_cap(&self, c: &Config) -> i32 {
        let cap = match self.mode(c) {
            CapMode::Manual if self.drag > 0 => self.drag.clamp(*CAPS.start(), *CAPS.end()),
            _ => self.desired(c),
        };
        match self.power_cap {
            Some(power) if cap > 0 => cap.min(power),
            Some(power) => power,
            None => cap,
        }
    }

    /// The same, 0 while it holds none.
    pub fn live_cap_now(&self, c: &Config) -> i32 {
        let wanted = self.mode(c) != CapMode::Off || self.power_cap.is_some();
        if wanted && self.running() && self.using_live(c) { self.live_cap(c) } else { 0 }
    }

    /// Whether the power guard can lower this game's cap while it runs.
    pub fn can_lower(&self, c: &Config) -> bool {
        self.running() && self.using_live(c)
    }

    pub fn gpu_cut_wanted(&self, c: &Config) -> bool {
        c.set.gpu_cut && self.reflex != Some(true)
    }

    fn driver_cap(&self) -> Option<i32> {
        self.profile.as_ref().map(|p| p.cap)
    }

    fn no_nvidia(&self) -> Option<&str> {
        if let Driver::Missing(why) = &self.driver { Some(why) } else { None }
    }

    /// Whether the Overview shows the check box for pacing by the NVIDIA driver.
    pub fn driver_pacing_offered(&self, c: &Config) -> bool {
        let here = self.live.pid == self.pid && self.live.state == State::Running;
        Situation {
            setting_on: c.set.driver_pacing,
            flatline_paces: self.live_cap_now(c) > 0,
            low_latency: self.pacing(c) == Pacing::LowLatency,
            nvidia: matches!(self.driver, Driver::Here(_)),
            game64: here && self.live.game64,
            present_api: if here { self.live.present_api } else { 0 },
            reflex: self.reflex,
        }
        .offered()
    }

    // ---- words ----

    pub fn tone(&self, c: &Config) -> Tone {
        if self.mode(c) == CapMode::Off {
            Tone::Neutral
        } else if self.conflicts.count > 0 {
            Tone::Busy
        } else if self.using_game(c) {
            match self.fit {
                Fit::Holding => Tone::Good,
                Fit::Above => Tone::Busy,
                _ => Tone::Neutral,
            }
        } else if self.using_live(c) {
            match (self.running(), self.ready()) {
                (false, _) => Tone::Neutral,
                (_, true) => Tone::Good,
                _ => Tone::Busy,
            }
        } else if self.other_card.is_some() || !self.driver_error.is_empty() || self.no_nvidia().is_some() {
            Tone::Bad
        } else if self.needs_restart || self.driver_cap() != Some(self.desired(c)) {
            Tone::Busy
        } else {
            Tone::Good
        }
    }

    /// The overlay's CAP value; empty while there is no cap.
    pub fn overlay_line(&self, c: &Config) -> String {
        const UNKNOWN: &str = "waiting for display";
        let mode = self.mode(c);
        if mode == CapMode::Off {
            return self
                .power_cap
                .filter(|_| self.live_cap_now(c) > 0)
                .map(|p| format!("{p} power"))
                .unwrap_or_default();
        }
        let whose = if mode == CapMode::Recommended { "NVIDIA" } else { "manual" };
        let desired = self.desired(c);
        if self.using_game(c) {
            let above = if self.fit == Fit::Above { " · above" } else { "" };
            return if desired <= 0 { UNKNOWN.into() } else { format!("{desired} in game{above}") };
        }
        if self.using_live(c) {
            return match self.live_cap(c) {
                ..=0 => UNKNOWN.into(),
                _ if !self.ready() => "starting".into(),
                cap => format!("{cap} {whose}"),
            };
        }
        if self.other_card.is_some() {
            "no driver cap".into()
        } else if self.no_nvidia().is_some() {
            "no NVIDIA driver".into()
        } else if !self.driver_error.is_empty() {
            "driver write failed".into()
        } else if desired <= 0 {
            UNKNOWN.into()
        } else if self.driver_cap() != Some(desired) {
            format!("saving {desired}")
        } else {
            format!("{desired} {whose}{}", if self.needs_restart { " · restart game" } else { "" })
        }
    }

    /// The Overview's status line and its tooltip.
    pub fn status(&self, c: &Config) -> (String, String) {
        let say = |line: &str, tip: &str| (line.to_owned(), tip.to_owned());
        if !self.has_game() {
            return say("Start a game to set its frame cap", "Remembered per game");
        }
        if self.mode(c) == CapMode::Off {
            if let Some(cap) = self.power_cap.filter(|_| self.live_cap_now(c) > 0) {
                return say(&format!("Flatline · {cap} fps from the power guard"), "Until the game closes.");
            }
            let line = if !self.driver_error.is_empty() {
                "Off · NVIDIA profile not restored"
            } else if self.method(c) != Method::Driver {
                "Off · drag Cap to set your own"
            } else if self.other_card.is_some() {
                "Off"
            } else {
                "Off · NVIDIA profile restored"
            };
            let tip = if self.driver_error.is_empty() { "Remembered per game" } else { &self.driver_error };
            return say(line, tip);
        }
        if self.conflicts.count > 0 {
            let verb = if self.conflicts.count == 1 { "also limits" } else { "also limit" };
            return (
                format!("⚠ Conflict: {} · click to fix", self.conflicts.short),
                format!("{} {verb} the game's frames, making the cap uneven", self.conflicts.names),
            );
        }
        if self.using_game(c) {
            return self.game_status(c);
        }
        if self.method(c) != Method::Flatline {
            return self.driver_status(c);
        }
        let Some((brief, why)) = self.fallback() else { return self.live_status(c) };
        // The NVIDIA driver's cap takes over; say why first.
        let (line, tip) = self.driver_status(c);
        if self.blocked() {
            let cap = if self.other_card.is_some() { "No cap" } else { "Driver cap" };
            return (format!("{cap} · {} found", self.live.anti_cheat), "Anti-cheat found. Click for options".into());
        }
        if self.other_card.is_some() {
            return (line, format!("{why}\n{tip}"));
        }
        (format!("Driver cap · {brief}"), format!("{why}\nFlatline uses the NVIDIA driver cap instead. {tip}"))
    }

    fn live_status(&self, c: &Config) -> (String, String) {
        let live = &self.live;
        let cap = self.live_cap(c);
        if cap <= 0 {
            return waiting_for_display();
        }
        if !self.running() {
            return (format!("Flatline · {cap} fps when the game runs"), "Starts with the game.".into());
        }
        if !self.ready() {
            return ("Starting Flatline's limiter…".into(), "Checking for anti-cheat.".into());
        }
        let mut line = format!("Flatline · {cap} fps");
        if !live.anti_cheat.is_empty() {
            line += " · AC override";
        }
        let low_latency = self.pacing(c) == Pacing::LowLatency;
        let mut tip = "Flatline paces this game itself".to_owned();
        if !live.last_hook.is_empty() {
            tip += &format!(" ({})", live.last_hook);
        }
        tip += if low_latency { ", low-latency pacing." } else { ", smooth pacing." };
        if live.late_frames > 0 {
            tip += &format!(" Late frames so far: {}.", live.late_frames);
        }
        let cutting = low_latency && live.gpu_cut == GpuCut::Cutting;
        let by_driver = low_latency && live.driver_pacing == DriverPacing::Active;
        if by_driver {
            line += " · NVIDIA driver paces";
        }
        if let Some(text) = live.driver_pacing.text().filter(|_| low_latency) {
            tip += &format!("\n{text}");
        }
        if cutting {
            line += " · GPU maxed out, lag cut";
            tip += "\nThe GPU is maxed out, so each frame starts just in time and nothing waits in line for it";
            if live.gpu_frame_us > 0 {
                tip += &format!(" (GPU {:.1} ms per frame)", f64::from(live.gpu_frame_us) / 1000.0);
            }
            tip += ".";
        } else if self.recent_fps > 0.0 && self.recent_fps < f64::from(cap - 3) && live.anti_cheat.is_empty() {
            line += " · game below cap";
            tip += " The game runs below the cap.";
        }
        if low_latency && !cutting && !by_driver {
            if c.set.gpu_cut && self.reflex == Some(true) {
                tip += "\nThis game has NVIDIA Reflex: turn it on in the game's settings for the lowest lag. \
                        Flatline's GPU lag cut stays off so the two don't clash.";
            } else if !c.set.gpu_cut {
                tip += "\nCut extra lag when the GPU is maxed out is off (Settings > Limiter).";
            } else if live.gpu_cut == GpuCut::NoFence {
                tip += "\nCutting extra lag when the GPU is maxed out needs DirectX 11 or 12.";
            }
        }
        if !live.anti_cheat.is_empty() {
            tip = format!("{} found. You chose Flatline's limiter anyway. Click to change", live.anti_cheat);
        }
        (line, tip)
    }

    /// Flatline sets no cap: the line says what to set in the game and whether the game holds it.
    fn game_status(&self, c: &Config) -> (String, String) {
        let target = self.desired(c);
        if target <= 0 {
            return waiting_for_display();
        }
        let mut tip = format!(
            "Flatline sets no cap here.\nSet the game's own frame limit to {target} fps, or the nearest value below \
             it. Flatline checks that it holds."
        );
        if self.method(c) == Method::Flatline {
            let who = if self.live.anti_cheat.is_empty() { "Anti-cheat" } else { &self.live.anti_cheat };
            tip = format!("{who} found, so Flatline's own limiter can't run.\n{tip}\nClick for options.");
        }
        let mut line = format!("Set {target} fps in game");
        if !self.running() {
            line += " · when the game runs";
            return (line, tip);
        }
        match self.fit {
            Fit::Holding => line += " · holding",
            Fit::Above => {
                line += &match self.recent_fps {
                    fps if fps > 0.0 => format!(" · at {fps:.0}, above"),
                    _ => " · above".into(),
                };
                tip += "\nThe game runs faster than the target: check its frame limit.";
            }
            Fit::Below => {
                line += " · below target";
                tip += "\nThe game runs below the target, so the limit isn't what holds it back.";
            }
            Fit::Unknown => (),
        }
        (line, tip)
    }

    fn driver_status(&self, c: &Config) -> (String, String) {
        if let Some(card) = self.other_card {
            let chill = if card == Vendor::Amd { ", or with Radeon Chill in AMD Software." } else { "." };
            let tip = "Flatline's own limiter works on any graphics card. Games with anti-cheat don't allow it: set \
                       the cap in the game instead";
            return ("No driver cap on this card".into(), format!("{tip}{chill}"));
        }
        if let Some(why) = self.no_nvidia() {
            return ("No NVIDIA driver found".into(), why.to_owned());
        }
        if !self.driver_error.is_empty() {
            let tip = format!("{} Pick Off and then your mode again to retry.", self.driver_error);
            return ("Couldn't write the NVIDIA profile".into(), tip);
        }
        let desired = self.desired(c);
        if desired <= 0 {
            return waiting_for_display();
        }
        if self.driver_cap() != Some(desired) {
            let line = format!("Saving {desired} fps to the NVIDIA profile…");
            return (line.clone(), line);
        }
        const STAYS: &str = "Stays in the NVIDIA profile until you pick Off.";
        if !self.running() {
            return (format!("Saved · {desired} fps from the next game start"), STAYS.into());
        }
        if self.needs_restart {
            return ("Saved · restart the game to apply".into(), "Restart the game once to apply the cap.".into());
        }
        let below = self.recent_fps > 0.0 && self.recent_fps < f64::from(desired - 3);
        let (more, tip) = if below { (" · game below cap", " The game runs below the cap.") } else { ("", "") };
        (format!("Active · {desired} fps{more}"), format!("{STAYS}{tip}"))
    }
}

fn waiting_for_display() -> (String, String) {
    ("Waiting for the display's refresh rate".into(), "Bring the game to the front.".into())
}

/// What "Driver cap" means on this PC.
pub fn driver_cap_text(other_card: bool) -> &'static str {
    if other_card {
        "needs an NVIDIA card, so this game would have no cap."
    } else {
        "the NVIDIA driver holds the cap. Safe with anti-cheat."
    }
}

/// The saved rule. A game without one starts at NVIDIA's recommendation, unless Settings says otherwise.
pub fn rule_for(c: &Config, exe: &str) -> Rule {
    c.rules.get(exe).cloned().unwrap_or_else(|| Rule {
        mode: if c.set.cap_new_games { CapMode::Recommended } else { CapMode::Off },
        ..Rule::default()
    })
}

/// Changes the rule of one game, which it gets if it had none.
pub fn change_rule(c: &mut Config, exe: &str, change: impl FnOnce(&mut Rule)) {
    if !exe.is_empty() {
        let mut rule = rule_for(c, exe);
        change(&mut rule);
        c.rules.set(exe, rule);
    }
}

pub fn set_mode(c: &mut Config, view: &View, mode: CapMode) {
    change_rule(c, &view.exe, |rule| {
        if mode == CapMode::Manual && rule.fps <= 0 {
            rule.fps = if view.recommended() > 0 { view.recommended() } else { 120 };
        }
        rule.mode = mode;
    });
}

// ---- the HDR features, which run in the same DLL ----

fn hdr_fix_for(rule: &Rule, compare: bool, display_peak: i32) -> HdrFix {
    if !rule.hdr_fix {
        return HdrFix::default();
    }
    HdrFix {
        on: true,
        black_floor: rule.hdr_black_floor,
        target: match (rule.hdr_tonemap, rule.hdr_peak) {
            (false, _) => 0,
            (_, ..=0) => -1,
            (_, peak) => peak,
        },
        brightness: rule.hdr_brightness.clamp(50, 200),
        white: REFERENCE_WHITE_NITS.round() as i32,
        game_peak: if rule.hdr_game_peak < 0 { display_peak } else { rule.hdr_game_peak },
        compare,
    }
}

fn sdr_hdr_for(rule: &Rule, display: &hdr::Display) -> SdrHdr {
    if !rule.sdr_hdr {
        return SdrHdr::default();
    }
    let white = sdr_white(display);
    let base = SdrHdr { on: true, white, srgb: rule.sdr_hdr_srgb, highlights: 1, ..SdrHdr::default() };
    if rule.sdr_hdr_highlights == Highlights::Off {
        // The SDR picture at paper white: nothing is stretched, so nothing needs a limit either.
        return SdrHdr { peak: white, ..base };
    }
    let peak = sdr_hdr::peak_for(rule.sdr_hdr_peak, display_peak(display));
    let full = if display.hdr_on { f64::from(display.full_frame_nits) } else { 0.0 };
    let budget = sdr_hdr::budget_nits(rule.sdr_hdr_limit, full, f64::from(white), f64::from(peak));
    let highlights = if rule.sdr_hdr_highlights == Highlights::BrightColors { 2 } else { 1 };
    SdrHdr { peak, full_frame: budget.round() as i32, highlights, ..base }
}

/// Windows' SDR brightness; 200 nits when it isn't known.
pub fn sdr_white(display: &hdr::Display) -> i32 {
    if display.sdr_white_nits >= 80 { display.sdr_white_nits } else { 200 }
}

/// The display's peak; 800 nits when it isn't known.
pub fn display_peak(display: &hdr::Display) -> i32 {
    if display.hdr_on && display.peak_nits >= 200 { display.peak_nits } else { 800 }
}

// ---- the engine's part ----

/// What the engine sees at a tick.
pub struct Facts<'a> {
    /// The game being measured.
    pub session: Option<(u32, &'a str)>,
    /// Its display's highest refresh rate, or the last measured game's.
    pub max_hz: f64,
    /// Its average over the last 2 seconds; 0: too few frames.
    pub recent_fps: f64,
    /// Its Reflex support.
    pub reflex: Option<bool>,
    /// The game's display.
    pub display: hdr::Display,
    pub now: u64,
}

pub struct Limiter {
    pub view: View,
    pub pacer: Pacer,
    pub drs: drs::Worker,
    data: PathBuf,
    /// The first half of the picture shows the game without the HDR fixes.
    pub hdr_compare: bool,
    picked: Option<(u32, String)>,
    watch: TargetWatch,
    /// The mode and method the driver's part last worked for.
    seen: Option<(CapMode, Method)>,
    requested: i32,
    /// Flatline's own driver cap was looked at once for this run of the game, so it can't hold the game too.
    driver_cleared: bool,
    /// The user has just picked another mode or method for this game.
    picked_method: bool,
    /// Games Flatline's own limiter couldn't hold, by lower case name: the driver's cap is for their next start too.
    refused: BTreeSet<String>,
    /// A game that Flatline has to join as it starts from now on: for its rule.
    pub join_next: Option<String>,
    /// Joined as it started, and not in front yet: only its HDR features matter so far.
    joined: Option<(u32, String)>,
    cap_since: u64,
    over_since: u64,
    ready_since: Option<(u64, u64)>,
    looked_at: u64,
    /// Games the user was told about anti-cheat in.
    told: BTreeSet<String>,
}

impl Limiter {
    pub fn new(data: PathBuf, pacer: Pacer, drs: drs::Worker) -> Self {
        Self {
            view: View { dll_here: Pacer::available(), ..View::default() },
            pacer,
            drs,
            data,
            hdr_compare: false,
            picked: None,
            watch: TargetWatch::default(),
            seen: None,
            requested: 0,
            driver_cleared: false,
            picked_method: false,
            refused: BTreeSet::new(),
            join_next: None,
            joined: None,
            cap_since: 0,
            over_since: 0,
            ready_since: None,
            looked_at: 0,
            told: BTreeSet::new(),
        }
    }

    /// The user picked an app the limiter should work on; None: the game in front.
    pub fn pick(&mut self, app: Option<(u32, String)>) {
        if app.is_none() && self.picked.is_some() {
            // Let go of it now, even when no game is in front.
            self.pacer.detach(false);
            self.view.pid = 0;
            self.new_run();
        }
        self.picked = app;
    }

    /// The HDR features just became wanted or not, or their numbers changed.
    pub fn send_hdr(&self, c: &Config, display: &hdr::Display) {
        let rule = match &self.joined {
            Some((_, exe)) => rule_for(c, exe),
            None if self.view.running() => self.view.rule(c),
            None => Rule::default(),
        };
        self.pacer.hdr_fix(hdr_fix_for(&rule, self.hdr_compare, display_peak(display)));
        self.pacer.sdr_hdr(sdr_hdr_for(&rule, display));
    }

    /// Another run of a game: what the DLL did in the last one says nothing.
    fn new_run(&mut self) {
        self.driver_cleared = false;
        self.view.no_frames = false;
        self.view.needs_restart = false;
        self.view.power_cap = None;
        self.view.reflex = None;
        self.view.live = Status::default();
        self.ready_since = None;
        self.over_since = 0;
    }

    fn new_game(&mut self, exe: &str) {
        let view = &mut self.view;
        view.exe = exe.to_owned();
        view.max_hz = 0.0;
        view.drag = 0;
        view.anti_cheat_notice.1 = 0;
        view.recent_fps = 0.0;
        view.fit = Fit::Unknown;
        view.profile = None;
        view.driver_error.clear();
        self.watch = TargetWatch::default();
        self.seen = None;
        self.picked_method = false;
        self.requested = 0;
        self.cap_since = 0;
    }

    /// Once a second, and when something changed.
    pub fn tick(&mut self, c: &Config, facts: &Facts) {
        // A game that is starting needs its numbers before it makes its swap chain.
        self.pacer.finish();
        if self.view.normal_runs {
            self.pacer.release_all();
        }
        self.follow(c, facts);
        if self.picked.is_some() && self.view.max_hz <= 0.0
            || facts.session.is_some_and(|(pid, _)| pid == self.view.pid)
        {
            self.view.max_hz = facts.max_hz;
        }
        self.view.driver = self.drs.driver();
        if self.joined.as_ref().is_some_and(|(pid, _)| *pid == self.view.pid || *pid != self.pacer.pid()) {
            self.joined = None;
        }
        if !self.view.has_game() {
            if self.joined.is_some() {
                self.send_hdr(c, &facts.display);
            }
            return;
        }
        let measured = self.view.running() && facts.session.is_some_and(|(pid, _)| pid == self.view.pid);
        self.view.recent_fps = if measured { facts.recent_fps } else { 0.0 };
        if measured && facts.reflex.is_some() {
            self.view.reflex = facts.reflex;
        }
        self.in_game(c, facts);
        self.driver_side(c, facts.now);
    }

    /// Which game it is about.
    fn follow(&mut self, c: &Config, facts: &Facts) {
        if self.picked.as_ref().is_some_and(|(pid, _)| !win::is_running(*pid)) {
            self.picked = None;
        }
        self.view.picked = self.picked.is_some();
        let old = self.view.pid;
        let alive = old != 0 && win::is_running(old);
        let target = self
            .picked
            .clone()
            .or_else(|| facts.session.map(|(pid, exe)| (pid, exe.to_owned())))
            .or_else(|| if alive { None } else { self.capped_in_background(c, facts.now) });
        match target {
            Some((pid, exe)) if pid != old => {
                if lower(&exe) != lower(&self.view.exe) {
                    self.new_game(&exe);
                }
                // The last game keeps its cap while it runs in the background. One Flatline joined as it started
                // is kept as it is.
                if self.pacer.pid() != pid {
                    self.pacer.detach(alive);
                }
                self.new_run();
                self.view.pid = pid;
                self.cap_since = facts.now;
                self.drs.ask(Job::Profile { exe: self.view.exe.clone() });
            }
            None if old != 0 && !alive => {
                // Not when it is already in a game that is starting.
                if self.pacer.pid() == old {
                    self.pacer.detach(false);
                }
                self.view.pid = 0;
                self.view.recent_fps = 0.0;
                self.new_run();
            }
            _ => (),
        }
        self.pacer.forget_ended();
    }

    /// A game with a saved cap that runs without being in front gets it as soon as its graphics are loaded. Looked for
    /// every 5 seconds, only while no game is limited.
    fn capped_in_background(&mut self, c: &Config, now: u64) -> Option<(u32, String)> {
        if now.saturating_sub(self.looked_at) < 5000 {
            return None;
        }
        self.looked_at = now;
        let capped: BTreeSet<_> =
            c.rules.iter().filter(|(_, rule)| rule.mode != CapMode::Off).map(|(exe, _)| lower(exe)).collect();
        if capped.is_empty() {
            return None;
        }
        let mut running = Vec::new();
        win::for_each_process(|pid, exe| {
            if capped.contains(&lower(exe)) {
                running.push((pid, exe.to_owned()));
            }
        });
        let blocked = flatline_core::text::split_list(&c.set.exclusions);
        let allowed = flatline_core::text::split_list(&c.set.always_games);
        running.into_iter().find(|(pid, exe)| {
            !flatline_core::games::classify(exe, "", &blocked, &allowed).is_blocked()
                && crate::probe::module_paths(*pid).is_some_and(|m| flatline_core::games::has_graphics_runtime(&m))
        })
    }

    /// Flatline's own limiter and the HDR features.
    fn in_game(&mut self, c: &Config, facts: &Facts) {
        let rule = self.view.rule(c);
        let method = self.view.method(c);
        let capped = rule.mode != CapMode::Off || self.view.power_cap.is_some();
        // Never in a game before the user has read what that means.
        let wanted = c.set.limiter_notice_accepted && (method == Method::Flatline && capped || rule.loads_features());
        self.view.dll_here = Pacer::available();
        if wanted && !self.view.normal_runs && self.view.running() && self.view.dll_here {
            self.pacer.attach(self.view.pid, rule.anti_cheat_override, false);
        } else if self.pacer.pid() != self.view.pid {
            // It may still have its cap from when it was in the background.
            self.pacer.release(self.view.pid);
        }
        self.send_hdr(c, &facts.display);
        let status = self.pacer.status();
        // It can be in another game that is starting.
        self.view.live = if status.pid == self.view.pid { status } else { Status::default() };
        let live = &self.view.live;
        if !live.anti_cheat.is_empty() && self.told.insert(lower(&self.view.exe)) {
            let text = if rule.anti_cheat_override {
                "Anti-cheat found · Flatline limiter on (override)"
            } else if c.set.anti_cheat_method == Method::Game {
                "Anti-cheat found · set the cap in the game"
            } else if self.view.other_card.is_some() {
                "Anti-cheat found · no cap on this card"
            } else {
                "Anti-cheat found · using driver cap"
            };
            self.view.anti_cheat_notice = (text, facts.now + 10_000);
        }
        if self.view.ready() {
            let live = &self.view.live;
            let (since, presents) = *self.ready_since.get_or_insert((facts.now, live.presents));
            if live.dxgi_join != join::WAITING
                && live.presents == presents
                && self.view.recent_fps > 10.0
                && facts.now - since >= 4000
            {
                self.view.no_frames = true;
            }
            // Another tool wraps this game's swap chains: join it as it starts from now on.
            let dxgi = matches!(live.present_api, api::D3D10 | api::D3D11 | api::D3D12);
            if (self.view.join_missed() || live.dxgi_join == join::FOUND && dxgi) && !rule.join_at_start {
                self.join_next = Some(self.view.exe.clone());
            }
        }
        self.send_cap(c);
    }

    /// The cap as it is wanted now, the slider's while it moves included.
    pub fn send_cap(&self, c: &Config) {
        let view = &self.view;
        let cap = view.live_cap_now(c);
        let pacing = view.pacing(c);
        self.pacer.cap(cap.into(), pacing, true);
        self.pacer.gpu_cut(view.gpu_cut_wanted(c));
        let by_driver =
            driver_pacing::request(c.set.driver_pacing, pacing == Pacing::LowLatency, cap.into(), view.reflex);
        self.pacer.driver_pacing(by_driver);
    }

    /// The driver's cap: brought in line with the rule, and out of the way of the other methods.
    fn driver_side(&mut self, c: &Config, now: u64) {
        let mode = self.view.mode(c);
        let method = self.view.method(c);
        if self.seen != Some((mode, method)) {
            // Also the way to try again after an error.
            self.picked_method = self.seen.is_some();
            self.seen = Some((mode, method));
            self.requested = 0;
            self.driver_cleared = false;
            self.view.driver_error.clear();
            self.view.needs_restart = false;
            self.over_since = 0;
        }
        let Some(cap) = self.view.driver_cap().filter(|_| !self.view.normal_runs) else { return };
        let live = self.view.using_live(c);
        if live && mode != CapMode::Off {
            // The driver reads its cap as a game starts, so it must not go before Flatline's limiter is known to work.
            let works = self.view.ready() && self.view.live.presents > 0;
            if works {
                self.refused.remove(&lower(&self.view.exe));
            } else if !self.picked_method || self.refused.contains(&lower(&self.view.exe)) {
                self.view.needs_restart = false;
                self.over_since = 0;
                return;
            }
        } else if !live && method == Method::Flatline && self.view.running() {
            self.refused.insert(lower(&self.view.exe));
        }
        let elsewhere = mode == CapMode::Off || self.view.using_game(c) || live;
        if elsewhere {
            self.view.needs_restart = false;
            self.over_since = 0;
            if !self.driver_cleared && cap > 0 {
                self.driver_cleared = true;
                match drs::capped_games(&self.data) {
                    Ok(games) if games.contains(&lower(&self.view.exe)) => {
                        self.requested = 0;
                        self.drs.ask(Job::Uncap { exe: self.view.exe.clone() });
                    }
                    Ok(_) => (),
                    Err(why) => self.view.driver_error = why,
                }
            }
            if self.view.using_game(c) {
                self.view.fit = self.watch.update(self.view.recent_fps, self.view.desired(c), now);
            }
            return;
        }
        self.driver_cleared = false;
        let desired = self.view.desired(c);
        let can = matches!(self.view.driver, Driver::Here(_)) && self.view.driver_error.is_empty();
        if can && desired > 0 && desired != cap && desired != self.requested {
            self.requested = desired;
            self.drs.ask(Job::Cap { exe: self.view.exe.clone(), fps: desired });
        }
        // The driver reads the cap as the game starts. Frames that still come faster for a while: a restart applies it.
        let fps = self.view.recent_fps;
        if desired <= 0 || cap != desired {
            self.over_since = 0;
            self.view.needs_restart = false;
        } else if fps > 0.0 && now.saturating_sub(self.cap_since) >= 3000 {
            if fps > f64::from(desired) * 1.03 + 1.0 {
                if self.over_since == 0 {
                    self.over_since = now;
                }
                if now - self.over_since >= 5000 {
                    self.view.needs_restart = true;
                }
            } else if fps <= f64::from(desired) + 1.0 {
                self.over_since = 0;
                self.view.needs_restart = false;
            }
        }
    }

    /// An answer from the driver. False: it isn't about a cap or a game's profile.
    pub fn answer(&mut self, done: &drs::Done, now: u64) -> bool {
        let current = |exe: &str| !self.view.exe.is_empty() && lower(exe) == lower(&self.view.exe);
        match done {
            drs::Done::Driver => self.view.driver = self.drs.driver(),
            drs::Done::Cap { exe, result } if current(exe) => match result {
                Ok(cap) => {
                    if let Some(profile) = &mut self.view.profile {
                        (profile.cap, profile.name) = (cap.fps, cap.profile.clone());
                    }
                    self.cap_since = now;
                    self.over_since = 0;
                    // It may no longer be wanted.
                    self.driver_cleared = false;
                    self.view.needs_restart = false;
                    self.view.driver_error.clear();
                }
                Err(why) => {
                    self.requested = 0;
                    self.view.driver_error = why.clone();
                }
            },
            drs::Done::Uncap { exe, result } if current(exe) => self.uncapped(result.as_ref().err()),
            drs::Done::UncapAll(result) => self.uncapped(result.as_ref().err()),
            drs::Done::Profile { exe, result } if current(exe) => {
                // Without a driver there is no cap either.
                self.view.profile = Some(result.clone().unwrap_or(Profile {
                    name: String::new(),
                    cap: 0,
                    sr_preset: -1,
                    rr_preset: -1,
                    fg_preset: -1,
                    driver_dlss: Default::default(),
                    rtx_hdr: false,
                }));
            }
            drs::Done::Cap { .. } | drs::Done::Uncap { .. } | drs::Done::Profile { .. } => (),
            _ => return false,
        }
        true
    }

    fn uncapped(&mut self, error: Option<&String>) {
        self.requested = 0;
        self.view.driver_error = error.cloned().unwrap_or_default();
        if self.view.has_game() {
            self.drs.ask(Job::Profile { exe: self.view.exe.clone() });
        }
    }

    /// Whether programs that start need watching: some games have to be joined before they set up their graphics.
    pub fn watches_starts(c: &Config) -> bool {
        Pacer::available()
            && c.rules.iter().any(|(_, r)| r.loads_features() || join::joins_at_start(r, c.set.default_method))
    }

    /// A program has just started.
    pub fn started(&mut self, c: &Config, pid: u32, display: &hdr::Display) {
        let Some(path) = win::process_path(pid) else { return };
        let exe = flatline_core::text::file_name(&path);
        let Some(rule) = c.rules.get(exe) else { return };
        let wanted = c.set.limiter_notice_accepted
            && (rule.loads_features() || join::joins_at_start(rule, c.set.default_method));
        // One game at a time: it stays in the one it works in.
        let busy = self.pacer.pid();
        if !wanted || busy != 0 && busy != pid && win::is_running(busy) {
            return;
        }
        self.pacer.attach(pid, rule.anti_cheat_override, true);
        // Sent again as soon as the DLL answers, before the game makes its swap chain.
        self.joined = Some((pid, exe.to_owned()));
        self.send_hdr(c, display);
    }

    pub fn data(&self) -> PathBuf {
        self.data.clone()
    }

    /// The app is no longer a game: no cap, and its driver profile goes back to how it was.
    pub fn forget(&mut self) {
        self.pick(None);
        self.pacer.detach(false);
        let exe = std::mem::take(&mut self.view.exe);
        if drs::capped_games(&self.data).is_ok_and(|games| games.contains(&lower(&exe))) {
            self.drs.ask(Job::Uncap { exe });
        }
        self.view.pid = 0;
        self.new_game("");
        self.new_run();
    }

    /// The end: every game gets its own frame rate and picture back.
    pub fn stop(&mut self) {
        self.pacer.release_all();
    }
}

/// "Remove all caps": no game keeps one, the one in use included. A game without a rule of its own gets one here only if
/// new games are capped, or its cap would come right back.
pub fn remove_all_caps(c: &mut Config, exe: &str) -> usize {
    let capped: Vec<String> =
        c.rules.iter().filter(|(_, rule)| rule.mode != CapMode::Off).map(|(exe, _)| exe.to_owned()).collect();
    for exe in &capped {
        change_rule(c, exe, |rule| rule.mode = CapMode::Off);
    }
    if !exe.is_empty() && rule_for(c, exe).mode != CapMode::Off {
        change_rule(c, exe, |rule| rule.mode = CapMode::Off);
    }
    capped.len()
}

/// The report's lines about the limiter.
pub fn report(view: &View, c: &Config) -> String {
    let (line, _) = view.status(c);
    let live = &view.live;
    let mut out = format!("Status: {line}\nMethod: {}\n", view.method(c).name());
    if live.state != State::Idle {
        out += &format!(
            "In-game limiter: {:?} {:?}, DLL {}, {} presents, {} paced, {} late, average wait {} µs, last {}\n",
            live.state,
            live.hooks,
            live.dll_version,
            live.presents,
            live.paced_frames,
            live.late_frames,
            live.avg_wait_us,
            if live.last_hook.is_empty() { "none" } else { &live.last_hook },
        );
        out += &format!("Join: {}\n", join::report_text(live.dxgi_join, &live.dxgi_wrapper));
        if !live.reason.is_empty() {
            out += &format!("Reason: {}\n", live.reason);
        }
        if live.lead_us > 0 {
            out += &format!(
                "Low latency: starts {} µs early, GPU cut {:?}, GPU {} µs per frame, {} µs extra wait\n",
                live.lead_us, live.gpu_cut, live.gpu_frame_us, live.gpu_cut_wait_us,
            );
        }
    }
    if let Some(profile) = &view.profile {
        out += &format!(
            "Driver profile: {}, cap {}\n",
            if profile.name.is_empty() { "none" } else { &profile.name },
            profile.cap
        );
    }
    out
}

#[cfg(test)]
mod tests {
    use super::*;

    fn game_config() -> Config {
        let mut c = Config::default();
        c.set.cap_new_games = true;
        c.set.default_method = Method::Flatline;
        c.set.anti_cheat_method = Method::Driver;
        c
    }

    fn game() -> (View, Config) {
        let c = game_config();
        let view = View { exe: "Game.exe".into(), pid: 7, max_hz: 144.0, dll_here: true, ..View::default() };
        (view, c)
    }

    fn running(view: &mut View) {
        view.live = Status { state: State::Running, hooks: Hooks::Ready, pid: 7, ..Status::default() };
    }

    #[test]
    fn a_new_game_gets_the_recommended_cap() {
        let (mut view, mut c) = game();
        assert_eq!(view.desired(&c), 138);
        assert_eq!(view.status(&c).0, "Starting Flatline's limiter…");
        running(&mut view);
        assert_eq!(view.live_cap_now(&c), 138);
        assert_eq!(view.status(&c).0, "Flatline · 138 fps");
        assert_eq!(view.overlay_line(&c), "138 NVIDIA");
        c.set.cap_new_games = false;
        assert_eq!((view.desired(&c), view.live_cap_now(&c)), (0, 0));
        assert_eq!(view.overlay_line(&c), "");
    }

    #[test]
    fn a_drag_shows_at_once_and_the_power_guard_only_lowers() {
        let (mut view, mut c) = game();
        running(&mut view);
        set_mode(&mut c, &view, CapMode::Manual);
        assert_eq!(view.live_cap_now(&c), 138);
        view.drag = 90;
        assert_eq!(view.live_cap_now(&c), 90);
        view.power_cap = Some(100);
        assert_eq!(view.live_cap_now(&c), 90);
        view.drag = 0;
        assert_eq!(view.live_cap_now(&c), 100);
        // Without a cap of the user's, the guard's own applies.
        set_mode(&mut c, &view, CapMode::Off);
        assert_eq!(view.live_cap_now(&c), 100);
        assert_eq!(view.overlay_line(&c), "100 power");
    }

    #[test]
    fn anti_cheat_hands_the_cap_to_the_chosen_method() {
        let (mut view, mut c) = game();
        view.live = Status {
            state: State::Blocked,
            pid: 7,
            anti_cheat: "BattlEye".into(),
            reason: "no".into(),
            ..Status::default()
        };
        view.driver = Driver::Here("1".into());
        assert!(!view.using_live(&c) && !view.using_game(&c));
        assert_eq!(view.live_cap_now(&c), 0);
        assert_eq!(view.status(&c).0, "Driver cap · BattlEye found");
        assert_eq!(view.overlay_line(&c), "saving 138");
        c.set.anti_cheat_method = Method::Game;
        assert!(view.using_game(&c));
        assert_eq!(view.status(&c).0, "Set 138 fps in game");
        view.other_card = Some(Vendor::Amd);
        c.set.anti_cheat_method = Method::Driver;
        assert_eq!(view.status(&c).0, "No cap · BattlEye found");
        assert_eq!(view.tone(&c), Tone::Bad);
    }

    #[test]
    fn removing_all_caps_holds_for_the_game_in_use() {
        let (view, mut c) = game();
        change_rule(&mut c, "other.exe", |r| r.mode = CapMode::Manual);
        assert_eq!(remove_all_caps(&mut c, &view.exe), 1);
        assert_eq!(view.mode(&c), CapMode::Off);
        assert_eq!(rule_for(&c, "other.exe").mode, CapMode::Off);
        // The next new game still gets one.
        assert_eq!(rule_for(&c, "new.exe").mode, CapMode::Recommended);
    }

    #[test]
    fn hdr_features_send_nothing_while_off() {
        let display = hdr::Display::default();
        assert_eq!(hdr_fix_for(&Rule::default(), true, 1000), HdrFix::default());
        assert_eq!(sdr_hdr_for(&Rule::default(), &display), SdrHdr::default());
        let rule = Rule { sdr_hdr: true, ..Rule::default() };
        let plain = sdr_hdr_for(&rule, &display);
        assert_eq!((plain.on, plain.peak, plain.white, plain.full_frame), (true, 200, 200, 0));
        let bright = sdr_hdr_for(&Rule { sdr_hdr_highlights: Highlights::Normal, ..rule }, &display);
        assert_eq!((bright.peak, bright.full_frame, bright.highlights), (500, 200, 1));
    }

    /// A limiter with a made-up driver, and a program that stands in for a game.
    struct Bench {
        limiter: Limiter,
        news: std::sync::mpsc::Receiver<Option<u32>>,
        game: std::process::Child,
        c: Config,
        data: PathBuf,
        now: u64,
    }

    impl Bench {
        fn new(name: &str, own_cap: u32) -> Self {
            let data = std::env::temp_dir().join(format!("flatline-limiter-{name}-{}", std::process::id()));
            _ = std::fs::remove_dir_all(&data);
            let (worker, news) = drs::made_up(data.clone(), own_cap);
            let game = std::process::Command::new("cmd")
                .stdin(std::process::Stdio::piped())
                .stdout(std::process::Stdio::null())
                .spawn()
                .unwrap();
            let mut c = game_config();
            c.set.limiter_notice_accepted = true;
            Self { limiter: Limiter::new(data.clone(), Pacer::new(|| ()), worker), news, game, c, data, now: 10_000 }
        }

        fn tick(&mut self, in_front: bool) {
            let facts = Facts {
                session: in_front.then(|| (self.game.id(), "Game.exe")),
                max_hz: 144.0,
                recent_fps: 0.0,
                reflex: None,
                display: hdr::Display::default(),
                now: self.now,
            };
            self.limiter.tick(&self.c, &facts);
            self.now += 1000;
        }

        /// Ticks until the driver has nothing more to answer.
        fn settle(&mut self, in_front: bool) {
            while self.news.recv_timeout(std::time::Duration::from_millis(300)).is_ok() {
                self.answers();
                self.tick(in_front);
            }
        }

        fn answers(&mut self) {
            for done in self.limiter.drs.take() {
                self.limiter.answer(&done, self.now);
            }
        }

        fn capped(&self) -> usize {
            drs::capped_games(&self.data).unwrap().len()
        }
    }

    impl Drop for Bench {
        fn drop(&mut self) {
            _ = self.game.kill();
            _ = self.game.wait();
            _ = std::fs::remove_dir_all(&self.data);
        }
    }

    #[test]
    fn a_driver_cap_stays_for_the_next_start_of_a_game_with_anti_cheat() {
        let mut b = Bench::new("anti-cheat", 0);
        b.tick(true);
        for _ in 0..4 {
            b.limiter.pacer.block_for_test(b.game.id());
            b.settle(true);
            b.tick(true);
        }
        assert_eq!(b.capped(), 1);
        _ = b.game.kill();
        _ = b.game.wait();
        for _ in 0..4 {
            b.tick(false);
            b.settle(false);
        }
        assert_eq!((b.limiter.view.pid, b.capped()), (0, 1));
    }

    #[test]
    fn a_driver_cap_goes_when_turned_off_while_it_is_written() {
        let mut b = Bench::new("off", 200);
        b.c.set.default_method = Method::Driver;
        while b.limiter.requested == 0 {
            b.tick(true);
            b.answers();
            std::thread::sleep(std::time::Duration::from_millis(5));
        }
        let view = b.limiter.view.clone();
        set_mode(&mut b.c, &view, CapMode::Off);
        b.tick(true);
        b.settle(true);
        assert_eq!((b.capped(), b.limiter.view.driver_cap()), (0, Some(200)));
    }

    #[test]
    fn a_game_that_is_starting_gets_its_answer_without_being_in_front() {
        let mut b = Bench::new("starting", 0);
        let path = win::process_path(b.game.id()).unwrap();
        change_rule(&mut b.c, flatline_core::text::file_name(&path), |rule| rule.sdr_hdr = true);
        b.limiter.started(&b.c, b.game.id(), &hdr::Display::default());
        assert_eq!(b.limiter.pacer.pid(), b.game.id());
        for _ in 0..100 {
            std::thread::sleep(std::time::Duration::from_millis(50));
            b.tick(false);
            // Failed without the DLL, running with it.
            if matches!(b.limiter.pacer.state_for_test(), State::Failed | State::Running) {
                return;
            }
        }
        panic!("no answer");
    }

    #[test]
    fn a_background_cap_goes_with_the_rule_and_when_the_normal_flatline_runs() {
        let mut b = Bench::new("background", 0);
        let pid = b.game.id();
        b.limiter.pacer.hold_for_test(pid);
        b.limiter.view.normal_runs = true;
        b.tick(false);
        assert_eq!(b.limiter.pacer.holds_for_test(), 0);
        b.limiter.view.normal_runs = false;
        b.limiter.pacer.hold_for_test(pid);
        remove_all_caps(&mut b.c, "Game.exe");
        b.tick(true);
        assert_eq!(b.limiter.pacer.holds_for_test(), 0);
    }
}
