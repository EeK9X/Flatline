//! Shortcuts: the defaults, and what the in-game ones do.
//!
//! The overlay's Alt+F opens a menu in most Windows apps, so Flatline takes it, and the in-game shortcuts, only while a
//! game is in front. None of the common game tools uses them by default: NVIDIA (Alt+Z, Alt+R, Alt+F1 to F12), AMD
//! (Alt+R, Alt+Z, Ctrl+Shift and a letter), Steam (Shift+Tab, F12), Xbox Game Bar (Win+G, Win+Alt and a key),
//! Discord (Shift+`).

use crate::rules::{CapMode, Pacing, Rule};

pub const OVERLAY: &str = "Alt+F";
pub const REPORT: &str = "Ctrl+Alt+D";
pub const NOT_A_GAME: &str = "Ctrl+Alt+N";
/// The = / + key.
pub const CAP_UP: &str = "Alt+Plus";
pub const CAP_DOWN: &str = "Alt+Minus";
pub const CAP_TOGGLE: &str = "Alt+0";
pub const PACING: &str = "Alt+P";

pub const CAP_STEP: i32 = 1;
pub const MIN_CAP: i32 = 20;
pub const MAX_CAP: i32 = 500;

/// The same keys, whatever the spacing and case ("ctrl + alt + r").
pub fn same_keys(a: &str, b: &str) -> bool {
    let plain = |text: &str| text.split_whitespace().collect::<String>().to_ascii_lowercase();
    plain(a) == plain(b)
}

/// One step up or down from the cap in use now (0 when off: then from the recommended cap, or 120 while the display is
/// unknown). The result is always a cap of the user's own.
pub fn step_cap(current: i32, recommended: i32, step: i32) -> (CapMode, i32) {
    let from = [current, recommended].into_iter().find(|fps| *fps > 0).unwrap_or(120);
    (CapMode::Manual, (from + step).clamp(MIN_CAP, MAX_CAP))
}

/// Off when a cap is on; the next press brings back the same cap: the user's own number (kept while off), or the
/// recommended one.
pub fn toggle_cap(rule: &Rule) -> (CapMode, i32) {
    match rule.mode {
        CapMode::Manual => (CapMode::Off, rule.fps),
        // Forgets an older number of the user's own, so the recommended cap comes back.
        CapMode::Recommended => (CapMode::Off, 0),
        CapMode::Off if rule.fps > 0 => (CapMode::Manual, rule.fps),
        CapMode::Off => (CapMode::Recommended, 0),
    }
}

/// The overlay message. `fps`: the cap now in use (0 for off). `driver_cap`: the NVIDIA driver holds it, which some
/// games read only as they start.
pub fn cap_text(mode: CapMode, fps: i32, driver_cap: bool) -> String {
    let cap = match mode {
        CapMode::Manual if fps > 0 => format!("Cap {fps} fps"),
        CapMode::Recommended if fps > 0 => format!("Cap {fps} fps (recommended)"),
        _ => "Cap off".into(),
    };
    let restart = if driver_cap && mode != CapMode::Off { " · driver cap: some games need a restart" } else { "" };
    format!("{cap} · saved for this game{restart}")
}

pub fn pacing_text(pacing: Pacing, flatlines_limiter: bool) -> String {
    let name = match pacing {
        Pacing::Smooth => "Smooth",
        Pacing::LowLatency => "Low latency",
    };
    let limiter = if flatlines_limiter { "" } else { " · used with Flatline's own limiter" };
    format!("Pacing: {name} · saved for this game{limiter}")
}
