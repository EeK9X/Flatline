//! Test switches: environment variables that only tests set, so a test can open any screen and set the clock without
//! clicking through. Unset, Flatline behaves exactly as without them.
//!
//! - `FLATLINE_TEST_OPEN=<tab>[/<section>]` opens that tab, and on Settings that section, as a click would.
//! - `FLATLINE_TEST_NOW=<unix seconds>` is the clock the once-a-day update check reads.
//! - `FLATLINE_TEST_LINKS=<file>`: web links are added to this file instead of opening the browser.
//! - `FLATLINE_TEST_NO_AUTO_CHECK=1`: no update check at start.
//!
//! The folder and the file must be inside Flatline's own folder; anywhere else they are ignored.

pub const TABS: [&str; 7] = ["overview", "overlay", "analyzer", "gsync", "motion", "hdr", "settings"];
pub const SECTIONS: [&str; 9] =
    ["general", "shortcuts", "display", "detection", "reports", "limiter", "gpu-power", "about", "experimental"];

/// A tab and, on Settings, a section, as places in the two lists above.
pub fn parse_open(text: &str) -> Option<(usize, Option<usize>)> {
    let place = |names: &[&str], name: &str| names.iter().position(|n| *n == name);
    match text.split_once('/') {
        None => Some((place(&TABS, text)?, None)),
        Some(("settings", section)) => Some((TABS.len() - 1, Some(place(&SECTIONS, section)?))),
        Some(_) => None,
    }
}

/// Whole seconds since 1970, and nothing else.
pub fn parse_clock(text: &str) -> Option<i64> {
    let digits = (1..=12).contains(&text.len()) && text.bytes().all(|c| c.is_ascii_digit());
    if digits { text.parse().ok() } else { None }
}
