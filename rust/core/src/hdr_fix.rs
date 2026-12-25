//! Fixes for games with their own HDR: the values the limiter DLL's shader gets. It fits the game's highlights under the
//! display's peak with the curve of ITU-R BT.2390, starting from the game's own peak.

/// The HDR standard's white for graphics (ITU-R BT.2408). Below it, the black floor turns the sRGB curve into gamma 2.2.
pub const REFERENCE_WHITE_NITS: f64 = 203.0;
/// The brightest a game can send.
pub const MAX_NITS: f64 = 10_000.0;

/// The brightest the game sends, for the peak set in its HDR menu (0: it has none) and Flatline's brightness factor.
pub fn source_nits(game_peak: i32, gain: f64) -> f64 {
    let peak = if game_peak > 0 { f64::from(game_peak).min(MAX_NITS) } else { MAX_NITS };
    (peak * gain).clamp(1.0, MAX_NITS)
}

/// Whether highlights up to `source` need fitting under `target`; 0: the display's peak isn't known.
pub fn needs_fit(source: f64, target: f64) -> bool {
    target >= 100.0 && source > target + 0.5
}
