//! SDR to HDR: the values the limiter DLL's shader gets.

pub const DEFAULT_PEAK_NITS: i32 = 500;
pub const MIN_PEAK_NITS: i32 = 200;

/// What the bright-scene limiter keeps the screen's average under: the display's full-screen brightness when Windows
/// knows it, otherwise 40% of the peak, never below the SDR white. 0: no limit.
pub fn budget_nits(limit: bool, full_frame: f64, sdr_white: f64, peak: f64) -> f64 {
    let budget = if full_frame > 0.0 { full_frame } else { 0.4 * peak };
    if limit { budget.max(sdr_white) } else { 0.0 }
}

/// The peak in use, for the chosen one (0: none) and the display's.
pub fn peak_for(chosen: i32, display_peak: i32) -> i32 {
    let chosen = if chosen > 0 { chosen } else { DEFAULT_PEAK_NITS };
    chosen.clamp(MIN_PEAK_NITS, display_peak.max(MIN_PEAK_NITS))
}
