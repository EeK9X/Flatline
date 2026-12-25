//! What Flatline does in each game: the cap, how it is held, and the HDR features. One small text file per game,
//! Profiles\Apps\<exe>.ini.

use crate::text::{int_in, lower};
use std::collections::BTreeMap;
use std::fmt::Write as _;

#[derive(Clone, Copy, Debug, Default, PartialEq, Eq)]
pub enum CapMode {
    /// Flatline leaves the game alone.
    #[default]
    Off,
    /// The user's own number.
    Manual,
    /// NVIDIA's Reflex guideline from the display's highest refresh rate.
    Recommended,
}

/// How the cap is held.
#[derive(Clone, Copy, Debug, Default, PartialEq, Eq)]
pub enum Method {
    /// No choice for this game: the app's default.
    #[default]
    Default,
    /// NVIDIA's Max Frame Rate in the game's driver profile: read as the game starts, safe with anti-cheat.
    Driver,
    /// Flatline's own limiter inside the game: applies on the next frame, single-player only.
    Flatline,
    /// Flatline sets no cap. The user sets the target in the game's own limiter, and Flatline checks that it holds.
    Game,
}

impl Method {
    pub fn name(self) -> &'static str {
        match self {
            Self::Default => "default",
            Self::Driver => "NVIDIA driver",
            Self::Flatline => "Flatline",
            Self::Game => "game's own limiter",
        }
    }
}

#[derive(Clone, Copy, Debug, Default, PartialEq, Eq)]
pub enum Pacing {
    /// Before Present: the flattest frame times on screen.
    #[default]
    Smooth,
    /// The game starts each frame a learned lead before its slot.
    LowLatency,
}

/// The highlights SDR to HDR adds.
#[derive(Clone, Copy, Debug, Default, PartialEq, Eq)]
pub enum Highlights {
    #[default]
    Off,
    Normal,
    BrightColors,
}

#[derive(Clone, Debug, PartialEq, Eq)]
pub struct Rule {
    pub mode: CapMode,
    /// The user's own cap; 0: not set yet.
    pub fps: i32,
    pub method: Method,
    /// None follows the choice for all games.
    pub pacing: Option<Pacing>,
    /// The user chose the in-game limiter although the game has anti-cheat.
    pub anti_cheat_override: bool,
    pub hdr_fix: bool,
    /// Gamma 2.2 shadows.
    pub hdr_black_floor: bool,
    /// Highlights fitted to the peak below.
    pub hdr_tonemap: bool,
    /// 0: the display's peak.
    pub hdr_peak: i32,
    pub hdr_brightness: i32,
    /// The peak set in the game's HDR menu; 0: the game has none (10,000); -1: the display's own.
    pub hdr_game_peak: i32,
    pub sdr_hdr: bool,
    /// 0: the default.
    pub sdr_hdr_peak: i32,
    pub sdr_hdr_limit: bool,
    /// Decode with the sRGB curve (lighter shadows) instead of gamma 2.2.
    pub sdr_hdr_srgb: bool,
    pub sdr_hdr_highlights: Highlights,
    /// Another tool in the game (ReShade, Luma) wraps new swap chains, so the limiter joins this game as it starts.
    /// Flatline sets this, never the user.
    pub join_at_start: bool,
    /// The user was told that the HDR features load into this game.
    pub load_told: bool,
    /// Lines this version doesn't know, kept as they are.
    pub other: Vec<(String, String)>,
}

impl Default for Rule {
    fn default() -> Self {
        Self {
            mode: CapMode::Off,
            fps: 0,
            method: Method::Default,
            pacing: None,
            anti_cheat_override: false,
            hdr_fix: false,
            hdr_black_floor: true,
            hdr_tonemap: true,
            hdr_peak: 0,
            hdr_brightness: 100,
            hdr_game_peak: 0,
            sdr_hdr: false,
            sdr_hdr_peak: 0,
            sdr_hdr_limit: true,
            sdr_hdr_srgb: false,
            sdr_hdr_highlights: Highlights::Off,
            join_at_start: false,
            load_told: false,
            other: Vec::new(),
        }
    }
}

/// More lines than this are not from Flatline.
const MAX_OTHER: usize = 100;

impl Rule {
    pub fn loads_features(&self) -> bool {
        self.hdr_fix || self.sdr_hdr
    }

    /// "Flatline anyway" is for the limiter only: the features that load into the game start off and ask on their own.
    pub fn allow_limiter_despite_anti_cheat(&mut self) {
        self.anti_cheat_override = true;
        self.hdr_fix = false;
        self.sdr_hdr = false;
    }

    /// The game's name and rule from its file; None when the text names no game.
    pub fn read(text: &str) -> Option<(String, Self)> {
        let mut exe = String::new();
        let mut rule = Self::default();
        let (mut highlights_seen, mut told_seen) = (false, false);
        for line in text.split('\n') {
            let line = line.trim_end_matches(['\r', ' ']);
            let Some((key, value)) = line.split_once('=') else { continue };
            if line.starts_with('#') {
                continue;
            }
            let key = lower(key);
            let word = lower(value);
            let flag = |default: bool| int_in(value, default.into(), 0, 1) != 0;
            match key.as_str() {
                "exe" => exe = clean(value),
                "mode" => {
                    rule.mode = match word.as_str() {
                        "manual" => CapMode::Manual,
                        "nvidia" => CapMode::Recommended,
                        _ => CapMode::Off,
                    }
                }
                "fps" => rule.fps = int_in(value, 0, 0, 1000),
                "method" => {
                    rule.method = match word.as_str() {
                        "driver" => Method::Driver,
                        "in-game" | "flatline" => Method::Flatline,
                        "game" => Method::Game,
                        _ => Method::Default,
                    }
                }
                "pacing" => {
                    rule.pacing = match word.as_str() {
                        "smooth" => Some(Pacing::Smooth),
                        "low-latency" => Some(Pacing::LowLatency),
                        _ => None,
                    }
                }
                "anticheat-override" => rule.anti_cheat_override = flag(false),
                "hdr-fix" => rule.hdr_fix = flag(false),
                "hdr-black-floor" => rule.hdr_black_floor = flag(true),
                "hdr-tonemap" => rule.hdr_tonemap = flag(true),
                "hdr-peak" => rule.hdr_peak = int_in(value, 0, 0, 10000),
                "hdr-brightness" => rule.hdr_brightness = int_in(value, 100, 50, 200),
                "hdr-game-peak" => rule.hdr_game_peak = int_in(value, 0, -1, 10000),
                "sdr-hdr" => rule.sdr_hdr = flag(false),
                "sdr-hdr-peak" => rule.sdr_hdr_peak = int_in(value, 0, 0, 10000),
                "sdr-hdr-limit" => rule.sdr_hdr_limit = flag(true),
                "sdr-hdr-srgb" => rule.sdr_hdr_srgb = flag(false),
                "sdr-hdr-highlights" => {
                    highlights_seen = true;
                    rule.sdr_hdr_highlights = match word.as_str() {
                        "bright-colors" => Highlights::BrightColors,
                        "normal" => Highlights::Normal,
                        _ => Highlights::Off,
                    }
                }
                "join-at-start" => rule.join_at_start = flag(false),
                "load-told" => {
                    told_seen = true;
                    rule.load_told = flag(false);
                }
                _ => crate::settings::keep_other(&mut rule.other, &key, value, MAX_OTHER),
            }
        }
        if !told_seen {
            // A game saved before 2.01. With the anti-cheat override, the features that load into it were never asked
            // about, so they go off. Elsewhere, a game that has one on needs no notice.
            if rule.anti_cheat_override {
                rule.allow_limiter_despite_anti_cheat();
            } else {
                rule.load_told = rule.loads_features();
            }
        }
        if !highlights_seen && rule.sdr_hdr {
            // Before 1.51, SDR to HDR always added highlights.
            rule.sdr_hdr_highlights = Highlights::Normal;
        }
        (!exe.is_empty()).then_some((exe, rule))
    }

    pub fn write(&self, exe: &str) -> String {
        let exe = clean(exe);
        let mode = match self.mode {
            CapMode::Off => "off",
            CapMode::Manual => "manual",
            CapMode::Recommended => "nvidia",
        };
        let method = match self.method {
            Method::Default => "default",
            Method::Driver => "driver",
            Method::Flatline => "in-game",
            Method::Game => "game",
        };
        let pacing = match self.pacing {
            None => "default",
            Some(Pacing::Smooth) => "smooth",
            Some(Pacing::LowLatency) => "low-latency",
        };
        let highlights = match self.sdr_hdr_highlights {
            Highlights::Off => "off",
            Highlights::Normal => "normal",
            Highlights::BrightColors => "bright-colors",
        };
        let flag = |on: bool| if on { "1" } else { "0" };
        let mut out = format!(
            "# Flatline profile for {exe}. Edited by Flatline; changes here apply on its next start.\n\
             exe={exe}\nmode={mode}\nfps={}\nmethod={method}\npacing={pacing}\n",
            self.fps
        );
        for (key, on) in [
            ("anticheat-override", self.anti_cheat_override),
            ("hdr-fix", self.hdr_fix),
            ("hdr-black-floor", self.hdr_black_floor),
            ("hdr-tonemap", self.hdr_tonemap),
        ] {
            let _ = writeln!(out, "{key}={}", flag(on));
        }
        let _ = writeln!(out, "hdr-peak={}\nhdr-brightness={}", self.hdr_peak, self.hdr_brightness);
        let _ = writeln!(out, "hdr-game-peak={}\nsdr-hdr={}", self.hdr_game_peak, flag(self.sdr_hdr));
        let _ = writeln!(out, "sdr-hdr-peak={}\nsdr-hdr-limit={}", self.sdr_hdr_peak, flag(self.sdr_hdr_limit));
        let _ = writeln!(out, "sdr-hdr-srgb={}\nsdr-hdr-highlights={highlights}", flag(self.sdr_hdr_srgb));
        let _ = writeln!(out, "join-at-start={}\nload-told={}", flag(self.join_at_start), flag(self.load_told));
        for (key, value) in &self.other {
            let _ = writeln!(out, "{key}={value}");
        }
        out
    }
}

/// A name without the letters that would break a line of a settings file.
pub fn clean(name: &str) -> String {
    name.replace(['|', '\r', '\n'], "")
}

/// The file name of a game's profile: "game.exe" gives "game.exe.ini", unsafe letters replaced.
pub fn profile_file_name(exe: &str) -> String {
    let unsafe_letter = |c: char| c < ' ' || "<>:\"/\\|?*".contains(c);
    lower(&clean(exe)).replace(unsafe_letter, "_") + ".ini"
}

/// Every game's rule, by file name in lower case.
#[derive(Clone, Debug, Default, PartialEq, Eq)]
pub struct Rules(BTreeMap<String, Rule>);

impl Rules {
    pub fn get(&self, exe: &str) -> Option<&Rule> {
        self.0.get(&lower(exe))
    }

    pub fn set(&mut self, exe: &str, rule: Rule) {
        let key = lower(&clean(exe));
        if !key.is_empty() {
            self.0.insert(key, rule);
        }
    }

    pub fn iter(&self) -> impl Iterator<Item = (&str, &Rule)> {
        self.0.iter().map(|(exe, rule)| (exe.as_str(), rule))
    }

    pub fn is_empty(&self) -> bool {
        self.0.is_empty()
    }
}

/// The cap NVIDIA Reflex applies by itself with G-SYNC and V-SYNC: refresh - refresh² / 3600, rounded down (138 fps at
/// 144 Hz). 0 when the refresh rate is unknown.
pub fn recommended_cap(max_refresh_hz: f64) -> i32 {
    if max_refresh_hz > 0.0 {
        (max_refresh_hz - max_refresh_hz * max_refresh_hz / 3600.0 + 1e-9).floor() as i32
    } else {
        0
    }
}

/// Does the game hold the target set in its own limiter?
#[derive(Clone, Copy, Debug, Default, PartialEq, Eq)]
pub enum Fit {
    #[default]
    Unknown,
    Holding,
    Above,
    Below,
}

impl Fit {
    /// Within 3% (and at least 2 fps) of the target holds.
    pub fn of(fps: f64, target: i32) -> Self {
        let target = f64::from(target);
        let slack = (target * 0.03).max(2.0);
        match fps {
            _ if fps <= 0.0 || target <= 0.0 => Self::Unknown,
            _ if fps > target + slack => Self::Above,
            _ if fps < target - slack => Self::Below,
            _ => Self::Holding,
        }
    }
}

/// `Fit` over time, fed about once a second. A new answer must hold for 3 seconds, so a loading screen or a short dip
/// doesn't flip the status line back and forth.
#[derive(Clone, Copy, Debug, Default)]
pub struct TargetWatch {
    fit: Fit,
    pending: Option<(Fit, u64)>,
}

impl TargetWatch {
    const SETTLE_MS: u64 = 3000;

    /// The settled answer. `fps` 0 or less: no frames measured, so the last answer stays.
    pub fn update(&mut self, fps: f64, target: i32, now_ms: u64) -> Fit {
        let now = Fit::of(fps, target);
        if now == Fit::Unknown || now == self.fit {
            self.pending = None;
            return self.fit;
        }
        let since = match self.pending {
            Some((fit, since)) if fit == now => since,
            _ => now_ms,
        };
        self.pending = Some((now, since));
        if now_ms.saturating_sub(since) >= Self::SETTLE_MS {
            *self = Self { fit: now, pending: None };
        }
        self.fit
    }
}

/// What a game's NVIDIA profile held before Flatline changed it. Written before the driver is touched, so a crash can
/// always be undone on the next start.
#[derive(Clone, Debug, Default, PartialEq, Eq)]
pub struct DriverValue {
    /// The profile Flatline changed or made.
    pub profile: String,
    /// Flatline made the profile: undoing deletes it.
    pub created: bool,
    /// The value the profile had, if any.
    pub before: Option<u32>,
    /// That value was NVIDIA's own.
    pub predefined: bool,
}

/// The undo file: one line per game, exe|profile|created|had value|value|predefined.
#[derive(Clone, Debug, Default, PartialEq, Eq)]
pub struct DriverBackup(BTreeMap<String, DriverValue>);

impl DriverBackup {
    pub fn get(&self, exe: &str) -> Option<&DriverValue> {
        self.0.get(&lower(exe))
    }

    pub fn set(&mut self, exe: &str, value: DriverValue) {
        let key = lower(&clean(exe));
        if !key.is_empty() {
            self.0.insert(key, DriverValue { profile: clean(&value.profile), ..value });
        }
    }

    pub fn remove(&mut self, exe: &str) {
        self.0.remove(&lower(exe));
    }

    pub fn is_empty(&self) -> bool {
        self.0.is_empty()
    }

    pub fn iter(&self) -> impl Iterator<Item = (&str, &DriverValue)> {
        self.0.iter().map(|(exe, value)| (exe.as_str(), value))
    }

    pub fn read(text: &str) -> Self {
        let mut backup = Self::default();
        for line in text.lines().filter(|line| !line.starts_with('#')) {
            let fields: Vec<&str> = line.split('|').collect();
            let [exe, profile, created, had_value, value, predefined, ..] = fields[..] else { continue };
            let flag = |text| int_in(text, 0, 0, 1) != 0;
            let before = flag(had_value).then(|| value.trim().parse().unwrap_or(0));
            backup.set(
                exe,
                DriverValue { profile: profile.into(), created: flag(created), before, predefined: flag(predefined) },
            );
        }
        backup
    }

    pub fn write(&self) -> String {
        let mut out = String::from(
            "# NVIDIA profile values Flatline changed: exe|profile|created profile|had value|value|predefined\n",
        );
        for (exe, v) in &self.0 {
            let (created, had, predefined) =
                (u8::from(v.created), u8::from(v.before.is_some()), u8::from(v.predefined));
            let _ = writeln!(out, "{exe}|{}|{created}|{had}|{}|{predefined}", v.profile, v.before.unwrap_or(0));
        }
        out
    }
}
