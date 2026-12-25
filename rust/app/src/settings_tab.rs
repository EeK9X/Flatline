//! The Settings tab: sections that open and close.

use crate::app::Flatline;
use crate::form::{Form, Shown, button};
use crate::{autostart, hotkey, import, sites};
use appkit::canvas::{Canvas as _, Font, LEFT};
use appkit::dialog::{self, Dialog};
use appkit::geom::{Rect, rect};
use appkit::theme::Mode;
use appkit::ui::{Id, Kind, TextBox, Ui};
use appkit::{sys, update};
use flatline_core::rules::Method;
use flatline_core::settings::{Power, ReportAction, Settings, ThemeMode};
use flatline_core::{games, keys, text};
use windows::Win32::UI::Input::KeyboardAndMouse::*;

pub const SCROLL: Id = 799;
const SECTION: Id = 700;
const THEME: Id = 710;
const TEXT_SIZE: Id = 713;
const TO_TRAY: Id = 720;
const AUTOSTART: Id = 721;
const COPY: Id = 722;
const IMPORT: Id = 723;
const OPEN_DATA: Id = 724;
const UNINSTALL: Id = 725;
const KEYS: Id = 730;
const REPORT_ACTION: Id = 740;
const GAME_KEYS: Id = 741;
const VRR: Id = 742;
const RENDER_SCALE: Id = 743;
const LISTS: Id = 745;
const BUILT_IN: Id = 747;
const ADD_APP: Id = 748;
const REPORT_CHANGE: Id = 750;
const REPORT_OPEN: Id = 751;
const REPORT_DELETE: Id = 752;
const CAP_NEW: Id = 753;
const GPU_CUT: Id = 754;
const ANTI_CHEAT: Id = 755;
const REMOVE_CAPS: Id = 756;
const POWER: Id = 760;
const SUPPORT: Id = 780;
const FEEDBACK: Id = 781;
const LICENSE: Id = 782;
const ADMIN: Id = 783;
const UPDATES: Id = 785;

pub const SECTIONS: [&str; 8] =
    ["General", "Shortcuts", "Display", "Detection", "Reports", "Limiter", "GPU power", "About"];
pub const ABOUT: usize = 7;

const LABELS: [&str; 6] = ["Overlay", "Report action", "VRR minimum", "Render scale", "Text size", "Cap on and off"];
const RENDER_SCALES: [i32; 7] = [0, 33, 50, 58, 67, 77, 100];
const WATTS: [i32; 20] =
    [0, 250, 275, 300, 325, 350, 375, 400, 425, 450, 475, 500, 525, 550, 575, 600, 625, 650, 675, 700];
const CAPS: [i32; 5] = [30, 45, 60, 90, 120];
const ALERT_DELAYS: [i32; 6] = [1, 3, 5, 10, 15, 30];
const CAP_DELAYS: [i32; 7] = [1, 5, 10, 15, 30, 60, 120];
const CLOSE_DELAYS: [i32; 7] = [5, 10, 15, 30, 60, 120, 300];
const COUNTDOWNS: [i32; 5] = [0, 5, 10, 15, 30];

/// The shortcut fields: label, tip, and where each is kept.
const SHORTCUTS: [(&str, &str); 7] = [
    ("Overlay", "Shows or hides the overlay.\nWorks while a game is in front; in other apps the keys stay theirs."),
    ("Not a game", "Stops treating the app in front as a game, or undoes it."),
    ("Report", "Copies or saves a report of the game in front."),
    ("Cap up", "Raises this game's cap by 1 fps. Hold to keep going."),
    ("Cap down", "Lowers this game's cap by 1 fps. Hold to keep going."),
    ("Cap on and off", "Turns this game's cap off, and back on at the same number."),
    ("Pacing", "Switches this game between Smooth and Low latency pacing."),
];

fn shortcut(set: &mut Settings, i: usize) -> &mut String {
    match i {
        0 => &mut set.overlay_key,
        1 => &mut set.not_a_game_key,
        2 => &mut set.report_key,
        3 => &mut set.cap_up_key,
        4 => &mut set.cap_down_key,
        5 => &mut set.cap_toggle_key,
        _ => &mut set.pacing_key,
    }
}

impl Flatline {
    pub fn settings_tab(&mut self, ui: &mut Ui, area: Rect) {
        let config = self.shared.config();
        let mut set = config.set.clone();
        ui.scroll(SCROLL, area, |ui, page| {
            let mut f = Form::new(ui, Rect { w: page.w - 12.0, ..page }, &LABELS);
            for i in 0..SECTIONS.len() {
                if !self.section(ui, &mut f, i) {
                    continue;
                }
                match i {
                    0 => self.general(ui, &mut f, &mut set),
                    1 => self.shortcuts(ui, &mut f, &mut set),
                    2 => display(ui, &mut f, &mut set),
                    3 => self.detection(ui, &mut f, &mut set),
                    4 => self.reports(ui, &mut f),
                    5 => self.limiter_section(ui, &mut f, &mut set),
                    6 => power(ui, &mut f, &mut set),
                    _ => self.about(ui, &mut f),
                }
                f.space(8.0);
            }
            f.height()
        });
        if set != config.set {
            self.change(|c| c.set = set);
        }
    }

    /// A section's header; true while the section is open.
    fn section(&mut self, ui: &mut Ui, f: &mut Form, i: usize) -> bool {
        let r = f.row(36.0);
        let id = SECTION + i as Id;
        if ui.click(id, r) {
            self.sections[i] ^= true;
        }
        let (p, open) = (ui.colors(), self.sections[i]);
        ui.c.fill_round(r, 8.0, if ui.hovered(id) { p.surface3 } else { p.surface });
        let (x, y) = (r.x + 18.0, r.y + 18.0);
        let points = if open {
            [(x - 4.0, y - 2.0), (x, y + 2.0), (x + 4.0, y - 2.0)]
        } else {
            [(x - 2.0, y - 4.0), (x + 2.0, y), (x - 2.0, y + 4.0)]
        };
        ui.c.line(points[0], points[1], p.text2, 1.5);
        ui.c.line(points[1], points[2], p.text2, 1.5);
        ui.text(SECTIONS[i], rect(r.x + 36.0, r.y, r.w - 48.0, r.h), Font::Bold, p.text, LEFT);
        if i == ABOUT && self.updater.news().is_some() {
            let x = r.x + 36.0 + ui.c.text_width(SECTIONS[i], Font::Bold) + 14.0;
            ui.c.fill_circle(x, y, 4.0, p.accent);
        }
        ui.ring(id, r, 8.0);
        open
    }

    fn general(&mut self, ui: &mut Ui, f: &mut Form, set: &mut Settings) {
        let r = f.label(ui, "Theme");
        if let Some(mode) = ui.theme_choice(THEME, r) {
            set.theme = match mode {
                Mode::Dark => ThemeMode::Dark,
                Mode::Light => ThemeMode::Light,
                Mode::Windows => ThemeMode::MatchWindows,
            };
            ui.apply_look(mode, set.text_size as u32);
        }
        let r = f.label(ui, "Text size");
        if let Some(size) = ui.text_size_choice(TEXT_SIZE, r) {
            set.text_size = size as i32;
            ui.apply_look(appkit::theme::mode(), size);
        }
        ui.tip("Size of Flatline's text and window. Dragging the window's edge also resizes everything.");
        if f.check(ui, TO_TRAY, "Keep running in the tray when closed", set.close_to_tray) {
            set.close_to_tray ^= true;
        }
        if f.check(ui, AUTOSTART, "Start with Windows", self.autostart) {
            self.toggle_autostart(ui);
        }
        ui.tip("Opens Flatline in the tray when you sign in to Windows.");
        f.space(4.0);
        let mut info = "Everything is kept in Flatline's own folder.".to_owned();
        if let Some(copy) = &self.home.copy {
            info += &format!(" A copy of your settings is kept in {}.", copy.display());
        }
        info += "\n\nTo remove Flatline completely, use Uninstall. Deleting the folder can leave Start with Windows, driver caps and G-SYNC settings behind.";
        f.note(ui, &info);
        if let Some(problem) = &self.save_problem {
            let color = ui.colors().warning;
            f.colored(ui, problem, color);
        }
        let pressed = f.buttons(
            ui,
            &[
                button(COPY, "Settings copy...", "Keeps a copy of your settings outside this folder. It survives deleting the folder, and the next Flatline offers to restore it."),
                button(IMPORT, "Import settings...", "Loads settings and per-game caps from another Flatline folder or a kept copy. That folder is only read."),
                button(OPEN_DATA, "Open settings folder", "Flatline.ini holds the settings and every game's choices."),
                button(UNINSTALL, "Uninstall Flatline...", "Removes Flatline and everything it wrote. Asks first."),
            ],
        );
        let owner = ui.host().main_window();
        match pressed {
            Some(COPY) => {
                self.save_now();
                self.home.ask_copy(owner);
                if self.store.set_copy(self.home.copy.clone()).is_err() {
                    self.save_problem = Some("The settings copy couldn't be updated.".into());
                }
            }
            Some(IMPORT) => {
                if let Some(imported) = import::ask(owner, &set.report_folder) {
                    *set = imported.set.clone();
                    self.import(ui, imported);
                }
            }
            Some(OPEN_DATA) => sys::open(&self.home.data.to_string_lossy()),
            Some(UNINSTALL) => self.uninstall(ui),
            _ => {}
        }
    }

    fn toggle_autostart(&mut self, ui: &Ui) {
        let owner = ui.host().main_window();
        let done = if self.autostart {
            autostart::turn_off()
        } else {
            if !autostart::is_protected(&self.home.dir) {
                let sure = dialog::confirm(
                    owner,
                    "Start with Windows",
                    "Start from this folder?",
                    "Start with Windows runs Flatline as administrator without asking you. In its current folder, any program on this PC could replace Flatline and get those rights too.\n\nSafer: put the Flatline folder in C:\\Program Files, where only an administrator can change files, and turn this on there.",
                    "Turn it on here",
                    Kind::Normal,
                );
                if !sure {
                    return;
                }
            }
            autostart::turn_on()
        };
        match done {
            Ok(()) => self.autostart ^= true,
            Err(e) => dialog::info(
                owner,
                "Start with Windows",
                "Windows didn't accept the startup task",
                &e.message().to_string(),
            ),
        }
    }

    fn shortcuts(&mut self, ui: &mut Ui, f: &mut Form, set: &mut Settings) {
        for i in 0..3 {
            shortcut_field(ui, f, set, i);
        }
        let names = ["Copy", "Save to folder", "Copy and save"];
        if let Some(i) = f.list(ui, REPORT_ACTION, "Report action", &names, set.report_action as usize) {
            set.report_action = [ReportAction::Copy, ReportAction::Save, ReportAction::Both][i];
        }
        ui.tip("What the report shortcut does.");
        if f.check(ui, GAME_KEYS, "In-game shortcuts for the cap and pacing", set.game_keys) {
            set.game_keys ^= true;
        }
        ui.tip("Change this game's cap and pacing without leaving the game; the overlay says what changed.\nWorks while a game is in front; in other apps the keys stay theirs.");
        if set.game_keys {
            for i in 3..SHORTCUTS.len() {
                shortcut_field(ui, f, set, i);
            }
        }
    }

    /// A key while a shortcut field has the focus. True when the field used it.
    pub fn shortcut_key(&mut self, ui: &mut Ui, vk: u16, (ctrl, shift, alt): (bool, bool, bool)) -> bool {
        let Some(i) = ui.focus().checked_sub(KEYS).map(|i| i as usize).filter(|i| *i < SHORTCUTS.len()) else {
            return false;
        };
        let key = VIRTUAL_KEY(vk);
        if key == VK_TAB || (alt && key == VK_F4) {
            return false;
        }
        // SAFETY: reads the state of the Windows keys.
        let win = unsafe { GetKeyState(VK_LWIN.0.into()) < 0 || GetKeyState(VK_RWIN.0.into()) < 0 };
        let plain = !(ctrl || alt || shift || win);
        let text = match key {
            VK_ESCAPE if plain => {
                ui.set_focus(0);
                return true;
            }
            VK_BACK | VK_DELETE if plain => String::new(),
            _ => match hotkey::pressed(vk, ctrl, alt, shift, win) {
                hotkey::Pressed::Wait => return true,
                hotkey::Pressed::Refused => {
                    self.beep();
                    return true;
                }
                hotkey::Pressed::Keys(text) => text,
            },
        };
        self.set_shortcut(ui, i, text);
        true
    }

    fn set_shortcut(&mut self, ui: &Ui, i: usize, new: String) {
        let mut set = self.shared.config().set.clone();
        if *shortcut(&mut set, i) == new {
            return;
        }
        let used = if set.game_keys { SHORTCUTS.len() } else { 3 };
        let taken = (0..used).find(|j| *j != i && keys::same_keys(shortcut(&mut set, *j), &new));
        let problem = match taken {
            Some(j) if !new.is_empty() => Some(format!("That's the {} shortcut. Pick another.", SHORTCUTS[j].0)),
            _ if !new.is_empty() && !hotkey::is_free(ui.host().hidden_window(), &new) => {
                Some(format!("{new} is already used by another application. Pick another one."))
            }
            _ => None,
        };
        match problem {
            Some(text) => dialog::info(ui.host().main_window(), "Flatline", "Shortcut unavailable", &text),
            None => self.change(|c| *shortcut(&mut c.set, i) = new),
        }
    }

    fn detection(&mut self, ui: &mut Ui, f: &mut Form, set: &mut Settings) {
        let names = RENDER_SCALES.map(|v| if v == 0 { "Off".into() } else { format!("{v}%") });
        if let Some(v) = numbers(ui, f, RENDER_SCALE, "Render scale", (&RENDER_SCALES, &names), set.render_scale_pct) {
            set.render_scale_pct = v;
        }
        ui.tip("Used for the render size when the game doesn't report it.");
        f.space(4.0);
        let built_in = games::DESKTOP_APPS.iter().map(|g| g.1.len()).sum::<usize>();
        let hint = format!(
            "Flatline stays off in these apps. It already skips {built_in} common apps (browsers, launchers, chat, media and more) and everything in the Windows folder.\nAdd your own: one per line, or separated by commas."
        );
        for (i, (title, hint, lines)) in [
            ("Never treat as games", hint.as_str(), 3.0),
            (
                "Always treat as games",
                "For games Flatline misses. These are always measured, even if a list above includes them.\nOne per line, or separated by commas.",
                2.0,
            ),
        ]
        .into_iter()
        .enumerate()
        {
            let p = ui.colors();
            let r = f.row(20.0);
            ui.text(title, r, Font::Bold, p.text, LEFT);
            f.note(ui, hint);
            let list = if i == 0 { &mut set.exclusions } else { &mut set.always_games };
            let r = f.row(lines * 19.0 + 14.0);
            // The box keeps what is typed as it is; the list in the settings is separated by commas.
            let typed = &mut self.lists[i];
            if !text::items(typed).eq(text::items(list)) {
                *typed = text::items(list).collect::<Vec<_>>().join("\n");
            }
            if ui.text_box(LISTS + i as Id, r, typed, TextBox { multiline: true, ..Default::default() }).is_some() {
                *list = text::items(typed).collect::<Vec<_>>().join(", ");
            }
            let add = button(ADD_APP + i as Id, "Add app...", "Pick a program (.exe) to add to this list.");
            let see = button(BUILT_IN, "See built-in list...", "");
            let owner = ui.host().main_window();
            let buttons = [add, see];
            match f.buttons(ui, &buttons[..2 - i]) {
                Some(BUILT_IN) => dialog::info(
                    owner,
                    "Flatline",
                    "Apps Flatline always skips",
                    &format!(
                        "These .exe names are skipped, plus every program in the Windows folder.\n\n{}\nTo measure one of these anyway, add it under \"Always treat as games\".",
                        games::built_in_list_text()
                    ),
                ),
                Some(_) => {
                    if let Some(path) = sys::pick_file(owner, title, "Applications (*.exe)", "*.exe")
                        && let Some(name) = path.file_name()
                    {
                        let name = text::lower(&name.to_string_lossy());
                        if !text::items(list).any(|item| text::lower(item) == name) {
                            *list += if list.is_empty() { "" } else { ", " };
                            *list += &name;
                        }
                    }
                }
                None => {}
            }
        }
    }

    fn reports(&mut self, ui: &mut Ui, f: &mut Form) {
        let folder = self.report_folder();
        let p = ui.colors();
        let mut r = f.row(24.0);
        let left = r.take_left(ui.c.text_width("Folder", Font::Body) + 12.0);
        ui.text("Folder", left, Font::Body, p.text2, LEFT);
        ui.text_cut(&folder.to_string_lossy(), r, Font::Body, p.text, LEFT);
        let owner = ui.host().main_window();
        let buttons = [
            button(REPORT_CHANGE, "Change...", "Where reports are saved."),
            button(REPORT_OPEN, "Open folder", ""),
            button(REPORT_DELETE, "Delete all reports...", "Asks first. Deletes only Flatline's own reports."),
        ];
        match f.buttons(ui, &buttons) {
            Some(REPORT_CHANGE) => {
                if let Some(folder) = sys::pick_folder(owner, "Where should Flatline save reports?") {
                    self.change(|c| c.set.report_folder = folder.to_string_lossy().into_owned());
                }
            }
            Some(REPORT_OPEN) => {
                _ = std::fs::create_dir_all(&folder);
                sys::open(&folder.to_string_lossy());
            }
            Some(REPORT_DELETE) => self.delete_reports(owner),
            _ => {}
        }
    }

    fn limiter_section(&mut self, ui: &mut Ui, f: &mut Form, set: &mut Settings) {
        if f.check(ui, CAP_NEW, "Cap new games at the recommended rate", set.cap_new_games) {
            set.cap_new_games ^= true;
        }
        ui.tip("Games without their own setting start at NVIDIA's recommended cap.");
        if f.check(ui, GPU_CUT, "Cut extra lag when the GPU is maxed out", set.gpu_cut) {
            set.gpu_cut ^= true;
        }
        ui.tip("Low latency pacing only.\nFrames no longer wait in line for the GPU, so your input shows up sooner.\n\u{2022} Costs a few % fps.\n\u{2022} Can rarely cause small stutters.");
        let now = usize::from(set.anti_cheat_method == Method::Game);
        if let Some(i) = f.list(ui, ANTI_CHEAT, "Anti-cheat", &["Driver cap", "Game's own limiter"], now) {
            set.anti_cheat_method = [Method::Driver, Method::Game][i];
        }
        ui.tip(&format!(
            "What games with anti-cheat use (Flatline's own limiter can't load into them):\n\u{2022} Driver cap: {}\n\u{2022} Game's own limiter: Flatline sets no cap and shows the target to set in the game.",
            self.driver_cap_text()
        ));
        f.note(ui, "Driver caps stay in each game's NVIDIA profile after Flatline closes, until you pick Off for the game or remove them here.");
        let live = self.shared.live();
        let mut remove =
            button(REMOVE_CAPS, "Remove all Flatline caps...", "Restores every NVIDIA profile Flatline changed.");
        remove.on = live.capped_games > 0;
        if f.buttons(ui, &[remove]).is_some() {
            self.remove_caps(ui.host().main_window(), live.capped_games);
        }
        if !live.caps_message.is_empty() {
            f.note(ui, &live.caps_message);
        }
    }

    fn about(&mut self, ui: &mut Ui, f: &mut Form) {
        let info = self.home.info;
        let p = ui.colors();
        let line = f.row(20.0);
        ui.text(&info.title(), line, Font::Bold, p.text, LEFT);
        f.y -= 6.0;
        f.colored(ui, "Developed by EeK9X\nLicense: GPL-3.0 \u{B7} \u{A9} 2026 EeK9X", p.text);
        f.note(ui, "A preview of Flatline rewritten in Rust. It runs next to the normal Flatline, with its own folder and settings.");
        for (id, text, tip, url) in [
            (SUPPORT, "Support me on Ko-fi: ko-fi.com/eek9x", "Opens ko-fi.com/eek9x in your browser.", None),
            (
                FEEDBACK,
                "Send feedback",
                "Opens a new GitHub issue in your browser, with your Flatline and Windows versions filled in.\nNothing is sent until you submit it there.",
                Some(()),
            ),
        ] {
            let r = f.row(20.0);
            if ui.link(id, r.x, r.y, text, Font::Body).0 {
                match url {
                    None => sites::open_ko_fi(&self.home.dir),
                    Some(()) => sites::open_feedback(&self.home.dir, info),
                }
            }
            ui.tip(tip);
        }
        let r = f.row(update::UPDATE_ROW_H);
        ui.card(r);
        update::row(ui, UPDATES, r, &mut self.updater);
        let owner = ui.host().main_window();
        let buttons = [button(LICENSE, "View license", ""), button(ADMIN, "Why administrator rights?", "")];
        match f.buttons(ui, &buttons) {
            Some(LICENSE) => sys::open_in_notepad(&self.home.dir.join("LICENSE.txt")),
            Some(ADMIN) => {
                Dialog::new("Flatline", "Why Flatline asks for administrator rights", ADMIN_REASONS)
                    .button(dialog::OK, "OK", Kind::Primary)
                    .show(owner);
            }
            _ => {}
        }
        f.space(4.0);
        f.note(ui, CREDITS);
    }
}

fn shortcut_field(ui: &mut Ui, f: &mut Form, set: &mut Settings, i: usize) {
    let (label, tip) = SHORTCUTS[i];
    let id = KEYS + i as Id;
    let r = f.label(ui, label);
    let r = Rect { w: r.w.min(180.0), ..r };
    if ui.click(id, r) {
        ui.set_focus(id);
    }
    let p = ui.colors();
    let waiting = ui.focus() == id;
    ui.c.fill_round(r, 8.0, if ui.hovered(id) { p.surface3 } else { p.surface2 });
    ui.c.stroke_round(r, 8.0, if waiting { p.accent } else { p.control }, 1.0);
    let keys = shortcut(set, i);
    let (text, ink) = match (keys.is_empty(), waiting) {
        (true, true) => ("Press keys", p.text2),
        (true, false) => ("None", p.text2),
        _ => (keys.as_str(), p.text),
    };
    ui.text(text, rect(r.x + 12.0, r.y, r.w - 24.0, r.h), Font::Body, ink, LEFT);
    ui.ring(id, r, 8.0);
    ui.tip(&format!("{tip}\nClick, then press keys. Backspace clears."));
}

fn display(ui: &mut Ui, f: &mut Form, set: &mut Settings) {
    let shown = format!("{} Hz", set.vrr_min_hz);
    if let Some(v) = f.slider(ui, VRR, "VRR minimum", (30, 90), 1, Shown(set.vrr_min_hz, &shown)) {
        set.vrr_min_hz = v;
    }
    f.note(ui, "Bottom of your screen's VRR range (48 Hz is typical for HDMI TVs).\n\nBelow it, frames get doubled (LFC), the worst cause of OLED flicker. The G-SYNC tab sets how early NVIDIA starts doubling.");
}

/// A list of numbers; a value from elsewhere shows as the closest one.
fn numbers(ui: &mut Ui, f: &mut Form, id: Id, label: &str, list: (&[i32], &[String]), now: i32) -> Option<i32> {
    let (values, names) = list;
    let sel = closest(values, now);
    let names: Vec<&str> = names.iter().map(String::as_str).collect();
    f.list(ui, id, label, &names, sel).map(|i| values[i])
}

fn closest(values: &[i32], now: i32) -> usize {
    (0..values.len()).min_by_key(|i| (values[*i] - now).abs()).unwrap_or(0)
}

fn power(ui: &mut Ui, f: &mut Form, set: &mut Settings) {
    const DELAY_W: f32 = 84.0;
    let watts: Vec<String> = WATTS.iter().map(|w| if *w == 0 { "Off".into() } else { format!("{w} W") }).collect();
    let watts: Vec<&str> = watts.iter().map(String::as_str).collect();
    let left = 156.0;
    let p = &mut set.power;
    let list = |ui: &mut Ui, id: Id, r: Rect, values: &[i32], names: &[&str], value: &mut i32, tip: &str| {
        if let Some(i) = ui.dropdown(id, r, names, closest(values, *value)) {
            *value = values[i];
        }
        ui.tip(tip);
    };
    let ink = ui.colors().text;
    // "Alert at [500 W] after [5 s]": a label or check box, a value, and how long.
    let row = |f: &mut Form| {
        let r = f.row(32.0);
        let value = rect(r.x + left, r.y, 96.0, r.h);
        let after = rect(value.right() + 12.0, r.y, 40.0, r.h);
        let delay = rect(after.right(), r.y, DELAY_W, r.h);
        (rect(r.x, r.y, left - 8.0, r.h), value, after, delay)
    };
    let seconds = |values: &[i32]| -> Vec<String> {
        values.iter().map(|s| if *s == 0 { "Off".into() } else { format!("{s} s") }).collect()
    };
    let delay = |ui: &mut Ui, id: Id, after: Rect, r: Rect, values: &[i32], value: &mut i32, tip: &str| {
        ui.text("after", after, Font::Body, ink, LEFT);
        let names = seconds(values);
        let names: Vec<&str> = names.iter().map(String::as_str).collect();
        if let Some(i) = ui.dropdown(id, r, &names, closest(values, *value)) {
            *value = values[i];
        }
        ui.tip(tip);
    };

    for (id, label, value, tip) in [
        (
            POWER,
            "Yellow from",
            &mut p.yellow_w,
            "The overlay's POWER value turns yellow at or above this. Color only, no alert.",
        ),
        (
            POWER + 1,
            "Red from",
            &mut p.red_w,
            "The overlay's POWER value turns red at or above this. Color only, no alert.",
        ),
    ] {
        let (name, r, _, _) = row(f);
        ui.text(label, name, Font::Body, ink, LEFT);
        list(ui, id, r, &WATTS, &watts, value, tip);
    }
    f.space(8.0);
    let how_long = "How long power must stay at or above the alert first.";
    let (name, r, after, wait) = row(f);
    ui.text("Alert at", name, Font::Body, ink, LEFT);
    list(
        ui,
        POWER + 2,
        r,
        &WATTS,
        &watts,
        &mut p.alert_w,
        "Starts the alert and the safeguards below.\nReads power even if POWER is hidden, which can cause stutter on some drivers.",
    );
    let on = p.alert_w > 0;
    ui.enabled(on, |ui| {
        delay(ui, POWER + 3, after, wait, &ALERT_DELAYS, &mut p.alert_delay, how_long);
        if f.check(ui, POWER + 4, "Alert in the overlay", p.overlay_alert) {
            p.overlay_alert ^= true;
        }
        ui.tip("Red line in the overlay while power is over the alert.");
        if f.check(ui, POWER + 5, "Alert sound", p.sound) {
            p.sound ^= true;
        }
        ui.tip("Plays the Windows warning sound once when the alert starts.");

        let (name, r, after, wait) = row(f);
        if ui.check(POWER + 6, name, "Lower FPS cap to", Some(p.cap)) {
            p.cap ^= true;
        }
        ui.tip("Caps the game until it exits.\nNeeds the frame limiter on for this game.");
        ui.enabled(on && p.cap, |ui| {
            let names = CAPS.map(|c| format!("{c} FPS"));
            let names: Vec<&str> = names.iter().map(String::as_str).collect();
            list(ui, POWER + 7, r, &CAPS, &names, &mut p.cap_fps, "");
            delay(ui, POWER + 8, after, wait, &CAP_DELAYS, &mut p.cap_delay, how_long);
        });

        let (name, _, after, wait) = row(f);
        if ui.check(POWER + 9, name, "Close the game", Some(p.close)) {
            p.close ^= true;
        }
        ui.tip("Asks the game to close. Unsaved progress may be lost.");
        ui.enabled(on && p.close, |ui| {
            let long = "How long power must stay at or above the alert before the countdown starts.";
            delay(ui, POWER + 10, after, wait, &CLOSE_DELAYS, &mut p.close_delay, long);
            let (name, r, _, _) = row(f);
            ui.text("Close countdown", rect(name.x + 28.0, name.y, name.w - 28.0, name.h), Font::Body, ink, LEFT);
            let names = seconds(&COUNTDOWNS);
            let names: Vec<&str> = names.iter().map(String::as_str).collect();
            let tip = "Warning in the overlay after the delay, before the game is asked to close.\nThe overlay shortcut cancels it.";
            list(ui, POWER + 11, r, &COUNTDOWNS, &names, &mut p.countdown, tip);
        });
    });
    let hint = power_hint(p, &set.overlay_key);
    f.note(ui, &hint);
}

fn power_hint(p: &Power, overlay_key: &str) -> String {
    let mut lines = Vec::new();
    if p.yellow_w > 0 && p.red_w > 0 && p.red_w <= p.yellow_w {
        lines.push("Yellow never shows: red is at or below it.".to_owned());
    }
    if !overlay_key.is_empty() {
        lines.push(format!("{overlay_key} cancels a lowered cap or a pending close."));
    }
    lines.push("For real protection, also set an 80% power limit in MSI Afterburner.".into());
    lines.join("\n")
}

const ADMIN_REASONS: &str = "Windows lets only administrators do these, and Flatline needs them:\n\
\u{2022} Measure frame timing: Flatline reads the same Windows event trace PresentMon and CapFrameX use. Windows starts it only for administrators.\n\
\u{2022} Limit a game's frame rate: Flatline's limiter loads into the game you play, and many games run with rights only an administrator can reach.\n\
\u{2022} Change NVIDIA driver settings you ask for (G-SYNC, frame caps, Apps that flicker). Windows protects them, and Flatline saves the old values first.\n\
\u{2022} Start with Windows, if you turn it on: a Windows scheduled task starts Flatline with these rights at sign-in, without asking each time.\n\n\
Flatline doesn't install a service or driver and sends nothing anywhere. It only goes online to check for updates (once a day when it starts, unless you turn that off) and when you click Find HDR mods. Uninstall puts back everything it changed. The source code is public under GPL-3.0.\n\n\
What works without them: nothing. Without the event trace Flatline couldn't measure a single frame, and every other feature builds on that. If you choose No when Windows asks, Flatline doesn't open.";

const CREDITS: &str = "Third-party code: PresentMon (Intel, MIT), NVAPI (NVIDIA, MIT), MinHook (BSD 2-clause), Vulkan-Headers (Apache 2.0 and MIT), AMD Display Library definitions (AMD, MIT) and Rust's windows package (Microsoft, MIT or Apache 2.0).\n\n\
Overlay: the OLED pixel shift comes from CapFrameX (MIT), and Tiles follows its design.\n\
Make this game HDR: the highlight curve from PumboAutoHDR by Filippo Tarpini (MIT), with a color blend by MaxG3D.\n\
G-SYNC research: Orbmu2k (NvidiaGsyncTweaks) and u/PykeFeed.\n\
Low latency pacing ideas: ReLimiter (MIT), LatencyFleX (Apache 2.0).\n\
In-game limiter and driver pacing ideas: RTSS and Special K.\n\
Stutter analysis ideas: Stuttometer (pauses, uneven pacing) and stutter-guard (dropped frame data, the second MPO setting).\n\
Check other apps: ideas from ZeroHook.\n\
HDR ideas: Luma by Filippo Tarpini.\n\n\
NVIDIA and Reflex are trademarks of NVIDIA Corporation. Flatline isn't made or endorsed by NVIDIA.\n\n\
The license files are in the Flatline folder.";
