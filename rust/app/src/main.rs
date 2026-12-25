//! Flatline (Rust preview): shows and flattens a game's frame times.
// The tests write to the console; PowerShell also waits only for console programs.
#![cfg_attr(not(test), windows_subsystem = "windows")]

mod app;
mod autostart;
mod drs;
mod engine;
mod form;
mod game;
mod gamestart;
mod hdr_display;
mod hotkey;
mod import;
mod overlay_tab;
mod other_gpu;
mod limiter;
mod live;
mod others;
mod overlay;
mod pacer;
mod power;
mod probe;
mod sensors;
mod session;
mod settings_tab;
mod shared;
mod sites;
mod trace;
mod vrr;
mod win;

use app::Flatline;
use appkit::AppInfo;
use appkit::portable::{self, Home, Hooks};
use appkit::window::{self, Options};
use flatline_core::file;
use flatline_core::settings::Settings;

static INFO: AppInfo = AppInfo {
    name: "Flatline (Rust preview)",
    id: "Flatline-Rust",
    version: env!("CARGO_PKG_VERSION"),
    settings_file: "Flatline.ini",
    data_files: &["sessions.csv"],
    shipped: &[("LICENSE.txt", "GNU GENERAL PUBLIC LICENSE"), ("README.txt", "Flatline")],
    // Settings of the normal version come in only by the button on the Settings tab.
    import_from: &[],
    update_repo: "EeK9X/Flatline",
    update_branch: "rust-builds",
};

/// Uninstall, after the user agreed: what Flatline changed outside its folder.
fn revert(_home: &Home) -> Result<(), String> {
    autostart::turn_off().map_err(|e| format!("Windows kept the Start with Windows task: {}", e.message()))
}

fn main() {
    let hooks = Hooks { valid: file::is_ours, look: |text| app::look(&Settings::read(text)), revert };
    let Some(started) = portable::start(&INFO, hooks) else { return };
    let options = Options { design: app::DESIGN, ..Options::default() };
    window::run(&INFO, options, |host| Flatline::new(host, started));
}
