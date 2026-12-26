//! The text report: everything Flatline knows, to copy or save.

use crate::app::Flatline;
use crate::engine::{Ask, Live};
use crate::limiter;
use crate::overlay_rows::{self, Here, Kind as RowKind};
use crate::sensors::Values;
use crate::shared::Config;
use crate::win;
use appkit::dialog::{self, CANCEL, Dialog, OK};
use appkit::fsx;
use appkit::portable::Home;
use appkit::sys::{self, Wide, from_wide, ticks};
use appkit::ui::Kind;
use appkit::window::Item;
use flatline_core::osd::{self, Design};
use flatline_core::settings::{ReportAction, Settings};
use flatline_core::text::{lower, split_list};
use flatline_core::{file, gsync, overlays};
use std::fmt::Write as _;
use std::path::{Path, PathBuf};
use windows::Win32::Foundation::HWND;
use windows::Win32::UI::Controls::Dialogs::*;
use windows::Win32::UI::WindowsAndMessaging::GetForegroundWindow;
use windows::core::{PCWSTR, PWSTR};

/// Reports of the normal version have another name, so deleting reports never touches those.
const PREFIX: &str = "Flatline-Rust-report-";
const ACTIONS: [(ReportAction, &str); 3] =
    [(ReportAction::Copy, "Copy"), (ReportAction::Save, "Save"), (ReportAction::Both, "Copy and save")];
/// How long the Overview says what became of a report.
const SAID_MS: u64 = 8000;
pub const TIMER_SAID: u32 = 2;

/// Windows' own "Save as". Asks before it overwrites a file.
pub fn save_as(
    owner: Option<HWND>,
    title: &str,
    name: &str,
    kind: &str,
    pattern: &str,
    folder: Option<&Path>,
) -> Option<PathBuf> {
    if let Some(p) = std::env::var_os("APPKIT_TEST_PICK") {
        return Some(p.into());
    }
    let title = Wide::new(title);
    let folder = Wide::new(folder.unwrap_or(Path::new("")));
    let extension = Wide::new(pattern.trim_start_matches("*."));
    let filter: Vec<u16> = format!("{kind} ({pattern})\0{pattern}\0\0").encode_utf16().collect();
    let mut file: Vec<u16> = name.encode_utf16().collect();
    file.resize(32768, 0);
    let mut o = OPENFILENAMEW {
        lStructSize: size_of::<OPENFILENAMEW>() as u32,
        hwndOwner: owner.unwrap_or_default(),
        lpstrFilter: PCWSTR(filter.as_ptr()),
        lpstrFile: PWSTR(file.as_mut_ptr()),
        nMaxFile: file.len() as u32,
        lpstrInitialDir: folder.p(),
        lpstrTitle: title.p(),
        lpstrDefExt: extension.p(),
        Flags: OFN_OVERWRITEPROMPT | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR | OFN_EXPLORER,
        ..Default::default()
    };
    // SAFETY: every buffer in the struct outlives the call and its length is given.
    let ok = unsafe { GetSaveFileNameW(&mut o) }.as_bool();
    ok.then(|| from_wide(&file).into())
}

fn folder(set: &Settings, home: &Home) -> PathBuf {
    if set.report_folder.is_empty() { home.dir.join("Reports") } else { (&set.report_folder).into() }
}

/// At uninstall: saved reports are deleted only when the user says so here.
pub fn ask_delete_all(home: &Home) {
    let text = std::fs::read_to_string(home.data.join(home.info.settings_file)).unwrap_or_default();
    let folder = folder(&Settings::read(&text), home);
    let files = reports_in(&folder);
    let heading = match files.len() {
        0 => return,
        1 => "Delete your saved report too?".into(),
        n => format!("Delete your {n} saved reports too?"),
    };
    let delete = Dialog::new(home.info.name, &heading, &format!("In {}", folder.display()))
        .button(CANCEL, "Keep", Kind::Normal)
        .button(OK, "Delete", Kind::Danger)
        .default(CANCEL)
        .show(None);
    if delete.id == OK {
        files.iter().for_each(|f| _ = fsx::delete_file(f));
        if folder == home.dir.join("Reports") {
            fsx::remove_if_empty(&folder);
        }
    }
}

/// Flatline's own reports in a folder.
fn reports_in(folder: &Path) -> Vec<PathBuf> {
    let Ok(files) = std::fs::read_dir(folder) else { return Vec::new() };
    let ours = |name: &str| lower(name).starts_with(&lower(PREFIX)) && lower(name).ends_with(".txt");
    files
        .flatten()
        .filter(|f| f.file_type().is_ok_and(|t| t.is_file()) && ours(&f.file_name().to_string_lossy()))
        .map(|f| f.path())
        .collect()
}

fn size_text(bytes: u64) -> String {
    if bytes < 1 << 20 { format!("{} KB", bytes.div_ceil(1024)) } else { format!("{:.1} MB", bytes as f64 / 1048576.0) }
}

fn write_file(path: &Path, text: &str) -> std::io::Result<()> {
    if let Some(folder) = path.parent() {
        std::fs::create_dir_all(folder)?;
    }
    // The mark at the start tells older editors that the text is UTF-8.
    std::fs::write(path, format!("\u{FEFF}{}", text.replace('\n', "\r\n")))
}

/// What the Overview says for a moment.
#[derive(Default)]
pub struct Said {
    pub text: String,
    until: u64,
}

impl Said {
    pub fn now(&self) -> Option<&str> {
        (ticks() < self.until).then_some(&*self.text)
    }
}

/// A report that was asked for and isn't there yet.
#[derive(Default)]
pub struct Reports {
    seen: u32,
    /// Chosen in the window; without it the shortcut asked.
    chosen: Option<ReportAction>,
}

impl Flatline {
    pub fn report_folder(&self) -> PathBuf {
        folder(&self.shared.config().set, &self.home)
    }

    /// The button and the tray menu: what to do with the report, the last choice first in line for Enter.
    pub fn export_report(&mut self, at: Option<(f32, f32)>) {
        let last = self.shared.config().set.report_last_choice;
        let mut title = Item::new(1, "Export report");
        title.disabled = true;
        let mut items = vec![title, Item::line()];
        for (i, (action, name)) in ACTIONS.into_iter().enumerate() {
            let mut item = Item::new(10 + i as u32, name);
            item.main = action == last;
            items.push(item);
        }
        let Some(id @ 10..) = self.host.menu_at(&items, at) else { return };
        let Some((action, _)) = ACTIONS.get(id as usize - 10).copied() else { return };
        self.change(|c| c.set.report_last_choice = action);
        self.reports.chosen = Some(action);
        self.shared.ask(Ask::Report);
    }

    /// The engine filled `Live` for a report.
    pub fn report_ready(&mut self) {
        let live = self.shared.live();
        if live.reports == self.reports.seen {
            return;
        }
        self.reports.seen = live.reports;
        let config = self.shared.config();
        let chosen = self.reports.chosen.take();
        let action = chosen.unwrap_or(config.set.report_action);
        let text = self.report_text(&live, &config);
        let copy = action != ReportAction::Save;
        if copy {
            // There is no main window while Flatline has only been in the tray.
            sys::copy_to_clipboard(self.host.hidden_window(), &text);
        }
        let name = format!("{PREFIX}{}.txt", win::file_time_stamp());
        let folder = self.report_folder();
        let path = match action {
            ReportAction::Copy => None,
            _ if chosen.is_none() => Some(folder.join(&name)),
            _ => {
                _ = std::fs::create_dir_all(&folder);
                save_as(self.host.main_window(), "Save report", &name, "Text", "*.txt", Some(&folder))
            }
        };
        let saved = path.map(|p| write_file(&p, &text).is_ok());
        let (long, short) = match (saved, copy) {
            (Some(false), _) => ("Couldn't save report", "Not saved"),
            (Some(true), true) => ("Report copied and saved", "Copied and saved"),
            (Some(true), false) => ("Report saved", "Saved"),
            (None, true) => ("Report copied", "Copied"),
            (None, false) => return,
        };
        self.say(long);
        if chosen.is_none() {
            if saved == Some(false) {
                self.beep();
            }
            if live.in_front && osd::Item::Notices.shown_in(config.set.items) {
                self.shared.ask(Ask::Say(format!("REPORT   {short}")));
            }
        }
    }

    fn say(&mut self, text: &str) {
        self.said = Said { text: text.into(), until: ticks() + SAID_MS };
        self.host.timer(TIMER_SAID, SAID_MS as u32 + 20, 200);
        self.host.repaint();
    }

    pub fn delete_reports(&mut self, owner: Option<HWND>) {
        let files = reports_in(&self.report_folder());
        if files.is_empty() {
            return dialog::info(owner, "Flatline", "No reports to delete", "There are none in the reports folder.");
        }
        let bytes = files.iter().filter_map(|f| f.metadata().ok()).map(|m| m.len()).sum();
        let heading = match files.len() {
            1 => format!("Delete 1 report ({})?", size_text(bytes)),
            n => format!("Delete {n} reports ({})?", size_text(bytes)),
        };
        if dialog::confirm(owner, "Flatline", &heading, "This can't be undone.", "Delete", Kind::Danger) {
            let failed = files.iter().filter(|f| std::fs::remove_file(f).is_err()).count();
            self.say(if failed == 0 { "Reports deleted" } else { "Some reports couldn't be deleted" });
        }
    }

    fn report_text(&self, live: &Live, c: &Config) -> String {
        let (set, m) = (&c.set, &live.measured);
        let on = |b: bool| if b { "on" } else { "off" };
        let mut o = String::new();
        // SAFETY: only asks for the window in front.
        let front = unsafe { GetForegroundWindow() } == self.host.main_window().unwrap_or_default();
        let _ = write!(
            o,
            "Flatline report\nCreated: {}\nVersion: {} (Rust preview)\nWindows: {}\nGPU: {}\nDisplays:\n{}\
             Flatline window: {}, text size {}%{}\nMonitoring: {}, game in front: {}\nNot games: yours: {}, always games: {}, last \
             skipped: {}\n",
            win::local_time_text(),
            self.home.info.version,
            win::windows_version(),
            win::display_cards().join(", "),
            displays(),
            if self.host.is_visible() { "visible" } else { "in tray" },
            set.text_size,
            if front { ", in front" } else { "" },
            if live.paused { "paused" } else { "on" },
            if live.in_front { "yes" } else { "no" },
            split_list(&set.exclusions).len(),
            split_list(&set.always_games).len(),
            if live.skipped.is_empty() { "none" } else { &live.skipped },
        );
        if live.game.is_some() {
            let _ = writeln!(o, "NVIDIA Reflex: {}", reflex_text(live));
        }
        let _ = writeln!(o, "{}", overlay_line(set));

        o += "\n== Game ==\n";
        o += &game_text(live, c);

        let _ = write!(
            o,
            "\n== Frame analysis ==\nSession: {}\nVRR minimum: {} Hz{}\n{}\n",
            if m.pid == 0 { "none".into() } else { format!("{} (PID {}), started {}", m.exe, m.pid, live.started) },
            set.vrr_min_hz,
            if m.truncated { ", oldest frames dropped" } else { "" },
            m.loss.report()
        );
        gsync_text(&mut o, live, set);
        if let Some(card) = &live.other_gpu {
            o += &card.report();
        }
        let _ = write!(
            o,
            "{}\n\n{}\n\n== Latency ==\n{}",
            m.recent.report("LAST 10 SECONDS", &m.generated.0),
            m.whole.report("WHOLE SESSION", &m.generated.1),
            live.latency_report
        );
        o += "\n== GPU and CPU (overlay readings, once a second) ==\n";
        o += &sensors_text(&live.sensors);
        let _ = write!(o, "\n== Flatline CPU use ==\n{}Start with Windows: {}\n", live.cpu_use, on(self.autostart));
        o += &power_text(live, set);
        let _ = write!(o, "\n== Limiter ==\n{}", limiter::report(&live.limiter, c));
        o += "\n== Other overlays and frame tools ==\n";
        if live.others.pid == 0 {
            o += "Not checked: no game measured.\n";
        } else {
            o += &overlays::report_text(&live.others.findings, live.others.modules_readable);
        }
        o += "\n== Last verification against PresentMon ==\n";
        if m.verified.report.is_empty() {
            o += &newest_verification(&self.home.data).unwrap_or("None yet.".into());
        } else {
            o += &m.verified.report;
        }
        let _ = write!(o, "\n\n== Settings ==\n{}", file::write(set, &c.rules));
        o
    }
}

fn displays() -> String {
    let mut o = String::new();
    for m in win::monitors() {
        let Some((now, _)) = win::display_modes(&m.device) else { continue };
        let dpi = win::monitor_dpi(m.handle);
        let _ = writeln!(
            o,
            "  {}: {}x{} @ {} Hz, scaling {}%{}",
            m.device,
            now.width,
            now.height,
            now.hz,
            dpi * 100 / 96,
            if m.primary { ", primary" } else { "" }
        );
    }
    o
}

pub fn reflex_text(live: &Live) -> String {
    let reflex = &live.others.reflex;
    match (reflex.supported(), reflex.sign()) {
        (Some(true), Some(sign)) => format!("found ({})", sign.text()),
        (Some(true), None) => "found".into(),
        (Some(false), _) => "not found".into(),
        (None, _) if live.others.pid != 0 => "checking".into(),
        _ => "no game".into(),
    }
}

fn overlay_line(set: &Settings) -> String {
    let style = set.style();
    let design = match set.design {
        Design::Tiles => format!("Tiles {}", set.tile_theme.name()),
        Design::Classic => "Classic".into(),
    };
    format!(
        "Overlay: {}, corner {:?}, {} pt, margin {}, background {}%, graph {} s, items {:#x}, style {design}, updates {}, \
         OLED shift {}",
        if set.overlay_shown { "shown" } else { "hidden" },
        set.corner,
        style.pt,
        set.margin,
        style.opacity_pct,
        set.graph_span,
        set.items,
        osd::RATES.get(set.rate).map_or("", |r| r.0),
        if set.oled_shift { "on" } else { "off" },
    )
}

/// Every row the overlay has, whichever are ticked, and what Windows says about the path to the display.
fn game_text(live: &Live, c: &Config) -> String {
    let Some(game) = &live.game else { return "No game in front\n".into() };
    let mut all = c.clone();
    all.set.items = osd::Mask::MAX & !osd::Item::Clock.bit();
    all.set.design = Design::Tiles;
    let mut o = String::new();
    for block in overlay_rows::build(live, &all, &Here::default()) {
        for row in block.rows.iter().filter(|r| r.kind != RowKind::Graph) {
            let _ = writeln!(o, "{}", format!("{} {} {}", block.title, row.label, row.value).trim());
        }
    }
    let info = game.info();
    let _ = write!(
        o,
        "Title: {}\nHighest refresh rate: {} Hz\n\n== Presentation ==\n{}\n{}\n{}\n",
        game.title,
        game.max_hz,
        info.heading(),
        info.summary(),
        info.path_text()
    );
    o
}

fn gsync_text(o: &mut String, live: &Live, set: &Settings) {
    let Some(card) = &live.gsync else { return };
    o.push_str("G-SYNC driver values:");
    for (tweak, value) in gsync::TWEAKS.iter().zip(card.tweaks) {
        let value = value.map_or("default".into(), |v| format!("{v:#X}"));
        let _ = write!(o, " {}={value}", tweak.value_name);
    }
    if set.gsync.is_some_and(|g| g.pending) {
        o.push_str(" (waiting for a driver restart)");
    }
    o.push('\n');
    let hz = live.game.as_ref().map_or(0, |g| g.hz);
    let split = gsync::TWEAKS[gsync::FRAME_DOUBLING].effective(card.tweaks[gsync::FRAME_DOUBLING]);
    let d = gsync::doubling(hz.into(), set.vrr_min_hz.into(), split);
    if d.on_fps > 0.0 {
        let (on, off) = (gsync::fps_text(d.on_fps), gsync::fps_text(d.off_fps));
        let _ = writeln!(o, "Frame doubling starts below {on} FPS, stops above {off} FPS");
    }
    for other in &card.others {
        let _ = writeln!(o, "Changed outside Flatline: {other}");
    }
}

fn sensors_text(v: &Values) -> String {
    if v.tick == 0 {
        return "Not read: no GPU or CPU item is shown in the overlay.\n".into();
    }
    let int = |v: Option<i32>, unit: &str| v.map_or("not read".into(), |v| format!("{v}{unit}"));
    let num = |v: Option<f64>, unit: &str| v.map_or("not read".into(), |v| format!("{v:.1}{unit}"));
    let gpu = match v.gpu_error {
        Some(why) => format!("unavailable: {why}"),
        None if v.gpu_name.is_empty() => "not read".into(),
        None => v.gpu_name.clone(),
    };
    format!(
        "GPU: {gpu}\nGPU usage {}, {}, core {}, memory {}, fan {} / {}, VRAM {} / {}\nGPU power {}, voltage {}\nCPU {} \
         (busiest core {}), {}, RAM {} / {}\n",
        int(v.gpu_load_pct, "%"),
        int(v.gpu_temp_c, " °C"),
        int(v.gpu_clock_mhz, " MHz"),
        int(v.memory_clock_mhz, " MHz"),
        int(v.fan_rpm, " RPM"),
        int(v.fan_pct, "%"),
        num(v.vram_used_mb, " MB"),
        num(v.vram_total_mb, " MB"),
        num(v.power_w, " W"),
        num(v.voltage_mv, " mV"),
        int(v.cpu_load_pct, "%"),
        int(v.cpu_busiest_core_pct, "%"),
        int(v.cpu_clock_mhz, " MHz"),
        num(v.ram_used_gb, " GB"),
        num(v.ram_total_gb, " GB"),
    )
}

fn power_text(live: &Live, set: &Settings) -> String {
    let p = &set.power;
    let on = |b: bool| if b { "on" } else { "off" };
    let watts = |w: i32| if w > 0 { format!("{w} W") } else { "off".into() };
    format!(
        "GPU power colors: yellow {} · red {}\nGPU power alert: {} · sound {} · lower cap {} · overlay {} after {} s · cap \
         after {} s · close game {} after {} s, countdown {} s · last {}\n",
        watts(p.yellow_w),
        watts(p.red_w),
        watts(p.alert_w),
        on(p.sound),
        if p.cap { format!("{} FPS", p.cap_fps) } else { "off".into() },
        on(p.overlay_alert),
        p.alert_delay,
        p.cap_delay,
        on(p.close),
        p.close_delay,
        p.countdown,
        live.sensors.power_w.map_or("not read".into(), |w| format!("{w:.0} W")),
    )
}

fn newest_verification(data: &Path) -> Option<String> {
    let files = std::fs::read_dir(data.join("Verify")).ok()?;
    let newest = files
        .flatten()
        .filter(|f| lower(&f.file_name().to_string_lossy()).ends_with(".txt"))
        .max_by_key(|f| f.metadata().and_then(|m| m.modified()).ok())?;
    let text = std::fs::read(newest.path()).ok()?;
    Some(format!("{}(from {})", String::from_utf8_lossy(&text), newest.file_name().to_string_lossy()))
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn deletes_only_its_own_reports() {
        let folder = crate::drs::test_folder("reports");
        let files =
            ["Flatline-Rust-report-2026.txt", "Flatline-report-2026.txt", "Flatline-Rust-report-notes.docx", "a.txt"];
        std::fs::create_dir_all(folder.join("Flatline-Rust-report-folder.txt")).unwrap();
        for name in files {
            std::fs::write(folder.join(name), "x").unwrap();
        }
        assert_eq!(reports_in(&folder), [folder.join(files[0])]);
        assert!(reports_in(&folder.join("missing")).is_empty());
    }

    #[test]
    fn writes_text_for_notepad() {
        let path = crate::drs::test_folder("report-text").join("Reports").join("r.txt");
        write_file(&path, "a\nb").unwrap();
        assert_eq!(std::fs::read(path).unwrap(), b"\xEF\xBB\xBFa\r\nb");
        assert_eq!(size_text(1), "1 KB");
        assert_eq!(size_text(3 << 20), "3.0 MB");
    }

    #[test]
    fn tells_what_the_overlay_knows() {
        let text = game_text(&crate::demo::live(), &Config::default());
        assert!(text.contains("== Presentation =="), "{text}");
        assert!(text.contains("SampleRacer") || text.contains("Sample Racer"), "{text}");
        assert!(sensors_text(&Values::default()).starts_with("Not read"));
    }
}
