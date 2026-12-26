//! Flatline (Rust preview): shows and flattens a game's frame times.
// The tests write to the console; PowerShell also waits only for console programs.
#![cfg_attr(not(test), windows_subsystem = "windows")]

mod analyzer_tab;
mod app;
mod autostart;
#[cfg(any(test, feature = "demo"))]
mod demo;
mod drs;
mod engine;
mod form;
mod game;
mod gamestart;
mod gsync_tab;
mod hdr_display;
mod hdr_mods;
mod hdr_tab;
mod hotkey;
mod import;
mod limiter;
mod live;
mod other_gpu;
mod others;
mod overlay;
mod overlay_draw;
mod overlay_layout;
mod overlay_rows;
mod overlay_tab;
mod overview_tab;
mod pacer;
mod power;
mod probe;
mod report;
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
use appkit::dialog;
use appkit::portable::{self, Home, Hooks};
use appkit::ui::Kind;
use appkit::window::{self, Options};
use flatline_core::file;
use flatline_core::settings::Settings;
use std::path::{Path, PathBuf};
use std::sync::{Mutex, PoisonError};
use windows::Win32::UI::WindowsAndMessaging::{ChangeWindowMessageFilter, MSGFLT_ADD, RegisterWindowMessageW};
use windows::core::w;

static INFO: AppInfo = AppInfo {
    name: "Flatline (Rust preview)",
    id: "Flatline-Rust",
    version: env!("CARGO_PKG_VERSION"),
    settings_file: "Flatline.ini",
    data_files: &[
        "sessions.csv",
        drs::CAPS_NOTE,
        drs::FIXED_NOTE,
        drs::PRESENT_NOTE,
        vrr::NOTE,
        "Verify\\presentmon-*.csv",
        "Verify\\presentmon-*.txt",
    ],
    shipped: &[
        ("LICENSE.txt", "GNU GENERAL PUBLIC LICENSE"),
        ("README.txt", "Flatline (Rust preview)"),
        ("THIRD-PARTY.txt", "Third-party software in this app"),
        ("FlatlineTrace.dll", ""),
        ("FlatlineRustPacer.dll", ""),
        ("FlatlineRustPacer32.dll", ""),
        ("PresentMon.exe", ""),
    ],
    // Settings of the normal version come in only by the button on the Settings tab.
    import_from: &[],
    update_repo: "EeK9X/Flatline",
    update_branch: "rust-builds",
};

/// Uninstall, after the user agreed: puts back what Flatline changed outside its folder. The undo notes stay until it is
/// done, and what can't be put back is the user's choice.
fn revert(home: &Home) -> Result<(), String> {
    // A game that still runs would get its cap right back.
    engine::stop();
    let mut failed = Vec::new();
    if autostart::is_on()
        && let Err(e) = autostart::turn_off()
    {
        failed.push(format!("Windows kept the Start with Windows task: {}", e.message()));
    }
    let mut driver = drs::Drs::new(home.data.clone());
    failed.extend(driver.uncap_all().err());
    failed.extend(driver.fixed_refresh_off().err());
    if drs::present_method_changed(&home.data) {
        failed.extend(driver.prefer_layered(false).err());
    }
    let gsync = vrr::changed(&home.data);
    match vrr::restore(&home.data) {
        Err(why) => failed.push(why),
        Ok(()) if gsync => dialog::info(
            None,
            INFO.name,
            "Restart Windows when you can",
            "The G-SYNC driver settings are back as they were. They apply once Windows restarts.",
        ),
        Ok(()) => (),
    }
    let mut text = failed.iter().map(|why| format!("\u{2022} {why}")).collect::<Vec<_>>().join("\n");
    hold_notes(&home.data);
    if !NEEDED.lock().unwrap_or_else(PoisonError::into_inner).is_empty() {
        text += &format!(
            "\n\nIf you uninstall anyway, the old driver values stay noted in this folder, so don't delete it:\n{}\nTo put \
             them back later, put Flatline back where it was and uninstall it once more.",
            home.data.display()
        );
    }
    let ask = "Some changes couldn't be put back";
    if failed.is_empty()
        || dialog::confirm(
            None,
            INFO.name,
            ask,
            &format!("{text}\n\nWithout Flatline they stay as they are."),
            "Uninstall anyway",
            Kind::Danger,
        )
    {
        report::ask_delete_all(home);
        Ok(())
    } else {
        Err("Flatline stays, so you can try again.".into())
    }
}

/// Undo notes that uninstalling must not take along, with the texts to put them back.
static NEEDED: Mutex<Vec<(PathBuf, Vec<u8>)>> = Mutex::new(Vec::new());

/// What names the Data folder as this app's: without it Flatline would refuse the folder when it is put back there.
const FOLDER_NOTE: &str = "about this folder.txt";

/// The notes of driver values that are still changed, before their files go.
fn hold_notes(data: &Path) {
    let read = |name| std::fs::read(data.join(name)).ok().map(|text| (data.join(name), text));
    let mut notes: Vec<_> =
        [drs::CAPS_NOTE, drs::FIXED_NOTE, drs::PRESENT_NOTE, vrr::NOTE].into_iter().filter_map(read).collect();
    if !notes.is_empty() {
        notes.extend(read(FOLDER_NOTE));
    }
    *NEEDED.lock().unwrap_or_else(PoisonError::into_inner) = notes;
}

/// Once the app's files are gone: nobody could put the driver's old values back without the notes.
fn keep_notes() {
    for (file, text) in NEEDED.lock().unwrap_or_else(PoisonError::into_inner).drain(..) {
        _ = file.parent().map(std::fs::create_dir_all);
        _ = std::fs::write(file, text);
    }
}

fn main() {
    // Start with Windows opens no window when Flatline is open already.
    let quiet = std::env::args_os().any(|arg| arg.eq_ignore_ascii_case("/autostart"));
    if quiet && appkit::sys::find_window(&INFO.tray_class()).is_some() {
        return;
    }
    // Explorer isn't an administrator: without this its news that the icons next to the clock are gone doesn't come in.
    // SAFETY: names one harmless message for this program's windows.
    unsafe { _ = ChangeWindowMessageFilter(RegisterWindowMessageW(w!("TaskbarCreated")), MSGFLT_ADD) };
    let hooks = Hooks { valid: file::is_ours, look: |text| app::look(&Settings::read(text)), revert };
    let Some(started) = portable::start(&INFO, hooks) else { return keep_notes() };
    let options = Options { design: app::DESIGN, ..Options::default() };
    window::run(&INFO, options, |host| Flatline::new(host, started));
}
