//! Web pages Flatline opens, always in the user's browser.

use appkit::{AppInfo, sys};
use flatline_core::feedback;
use std::io::Write as _;
use std::path::Path;

pub const REPO: &str = "EeK9X/Flatline";

/// In tests, the address goes to a file in Flatline's own folder instead (`FLATLINE_TEST_LINKS`).
pub fn open(home: &Path, url: &str) {
    if let Some(file) = std::env::var_os("FLATLINE_TEST_LINKS") {
        let file = Path::new(&file);
        if flatline_core::paths::is_inside(&home.to_string_lossy(), &file.to_string_lossy())
            && let Ok(mut f) = std::fs::OpenOptions::new().append(true).create(true).open(file)
        {
            _ = writeln!(f, "{url}");
        }
        return;
    }
    sys::open(url);
}

pub fn open_ko_fi(home: &Path) {
    open(home, "https://ko-fi.com/eek9x");
}

pub fn open_feedback(home: &Path, info: &AppInfo) {
    let windows = feedback::windows_name(&crate::win::windows_version());
    open(home, &feedback::feedback_url(REPO, &format!("{} (Rust preview)", info.version), &windows));
}
