//! The HDR tab: what the display and the game do with HDR, the fixes and "Make this game HDR" that run in the game,
//! ReShade presets, and HDR mods.

use crate::app::Flatline;
use crate::engine::{Ask, Live};
use crate::form::{Button, Form, button};
use crate::gsync_tab::{Label, list_width};
use crate::hdr_mods::{self, Finder, Found, Wanted};
use crate::limiter::{View, change_rule, display_peak, rule_for, sdr_white};
use crate::pacer::{self, State};
use crate::shared::{Config, NEWS};
use crate::{hdr_display, sites, win};
use appkit::canvas::{Canvas as _, Font, LEFT};
use appkit::dialog::{self, CANCEL, Dialog, OK};
use appkit::geom::{Rect, rect};
use appkit::ui::{Id, Kind, Ui};
use appkit::{fsx, sys};
use flatline_core::anticheat::{self, LoadAsk, load_ask};
use flatline_core::hdr::{self, Display, MadeBy, NoteKind, Tool, is_allowed_link, is_download_link};
use flatline_core::hdr_fix::{needs_fit, source_nits};
use flatline_core::reshade_preset::{self, Change, Import};
use flatline_core::rules::{Highlights, Rule};
use flatline_core::sdr_hdr::{MIN_PEAK_NITS, peak_for};
use std::path::Path;

const SCROLL: Id = 1799;
const CALIBRATE: Id = 1600;
const WINDOWS: Id = 1601;
// A list takes as many numbers as it has lines.
const FIX: Id = 1610;
const FIX_BLACK: Id = 1611;
const FIX_FIT: Id = 1612;
const FIX_GAME_PEAK: Id = 1660;
const FIX_PEAK: Id = 1614;
const FIX_GAIN: Id = 1615;
const FIX_COMPARE: Id = 1616;
const SDR: Id = 1630;
const SDR_HIGHLIGHTS: Id = 1680;
const SDR_PEAK: Id = 1632;
const SDR_LIMIT: Id = 1633;
const SDR_SRGB: Id = 1634;
const IMPORT: Id = 1640;
const FIND: Id = 1641;
const MODS: Id = 1650;

const INDENT: f32 = 24.0;
const STEP_NITS: i32 = 50;
/// Presets are a few KB.
const MAX_PRESET: usize = 1 << 20;
const CALIBRATION_APP: &str = "ms-windows-store://pdp/?ProductId=9N7F2SM5D1LR";
/// What games' HDR menus usually offer. The list has "no setting" and the display's own before them.
const GAME_PEAKS: [i32; 10] = [400, 500, 600, 700, 800, 1000, 1200, 1500, 2000, 4000];
/// `Rule::hdr_game_peak`: the same as the display.
const AS_DISPLAY: i32 = -1;
const LABELS: [&str; 4] = ["Game's peak brightness", "Brightest highlights", "Overall brightness", "Highlights"];
const HIGHLIGHTS: [(&str, Highlights); 3] = [
    ("Off (SDR brightness)", Highlights::Off),
    ("Brighter highlights", Highlights::Normal),
    ("Brighter highlights and colors", Highlights::BrightColors),
];
const FIX_NAME: &str = "The HDR fix";
const SDR_NAME: &str = "SDR to HDR";

/// `pacer::Status::hdr_fix_state`, as in pacer_protocol.h.
mod fix {
    pub const RUNNING: i32 = 1;
    pub const WAITING_FOR_HDR: i32 = 2;
    pub const UNSUPPORTED: i32 = 3;
    pub const FAILED: i32 = 4;
    pub const LATE_LOAD: i32 = 5;
    pub const MADE_HDR: i32 = 6;
}

/// `pacer::Status::sdr_hdr_state` and `sdr_hdr_reason`, from the same place.
mod sdr {
    pub const RUNNING: i32 = 1;
    pub const WAITING: i32 = 2;
    pub const NATIVE_HDR: i32 = 3;
    pub const UNSUPPORTED: i32 = 4;
    pub const BLOCKED: i32 = 5;
    pub const DISPLAY_SDR: i32 = 6;
    pub const FAILED: i32 = 7;

    pub const API: i32 = 1;
    pub const FRAME_GENERATION: i32 = 4;
    pub const SPECIAL_K: i32 = 5;
    pub const HDR_MOD: i32 = 6;
    pub const VKD3D: i32 = 7;
    pub const DXVK: i32 = 8;
    pub const PHOSPHOR: i32 = 9;
    pub const WRAPPER: i32 = 10;
}

#[derive(Default)]
pub struct Hdr {
    height: f32,
    finder: Finder,
    found: Found,
    /// What the last import did, and for which game.
    preset: (String, String),
}

impl Flatline {
    pub fn hdr_tab(&mut self, ui: &mut Ui, area: Rect) {
        let (config, live) = (self.shared.config(), self.shared.live());
        // Results belong to one game.
        let exe = &live.limiter.exe;
        if let Some(found) = self.hdr.finder.take() {
            self.hdr.found = found;
        }
        if self.hdr.found.exe != *exe {
            self.hdr.found = Found::default();
        }
        if self.hdr.preset.0 != *exe {
            self.hdr.preset = Default::default();
        }
        let was = self.hdr.height;
        ui.scroll(SCROLL, area, |ui, page| {
            let page = Rect { w: page.w - if was > page.h { 12.0 } else { 0.0 }, ..page };
            let mut f = Form::new(ui, page, &[]);
            self.facts(ui, &mut f, &live);
            f.space(12.0);
            self.fixes(ui, &mut f, &live, &config);
            f.space(12.0);
            self.sdr_to_hdr(ui, &mut f, &live, &config);
            f.space(12.0);
            self.presets(ui, &mut f, &live);
            f.space(12.0);
            self.mods(ui, &mut f, &live);
            self.hdr.height = f.height();
            f.height()
        });
    }

    fn open_page(&self, url: &str) {
        // Tests get the address in a file; everyone else opens it without administrator rights.
        if std::env::var_os("FLATLINE_TEST_LINKS").is_some() {
            sites::open(&self.home.dir, url);
        } else if !hdr_display::open_link(url) {
            let text = format!("You can open it yourself:\n\n{url}");
            dialog::info(self.host.main_window(), "Flatline", "Flatline couldn't open this page", &text);
        }
    }

    // ---- what is ----

    fn facts(&mut self, ui: &mut Ui, f: &mut Form, live: &Live) {
        let p = ui.colors();
        let (display, game) = (live.display.as_ref(), live.hdr_game.as_ref());
        f.note(
            ui,
            "How your display and the game you play use HDR. Flatline only reads these values here and changes nothing.",
        );
        let notes = hdr::notes(display, game);
        let of = |kind| notes.iter().filter(|n| n.kind == kind).map(|n| &*n.text).collect::<Vec<_>>().join("\n\n");
        f.colored(ui, &of(NoteKind::Warning), p.warning);
        f.space(4.0);
        f.heading(ui, "Display");
        f.colored(ui, &hdr::display_summary(display), p.text);
        f.note(ui, &of(NoteKind::Display));
        let calibrated = display.is_some_and(|d| d.calibrated == Some(true));
        let calibrate = if calibrated { "Calibrate again…" } else { "Get Windows HDR Calibration…" };
        let pressed = f.buttons(
            ui,
            &[
                Button { on: display.is_some_and(|d| d.hdr_on), ..button(CALIBRATE, calibrate, "") },
                button(WINDOWS, "Windows HDR settings…", ""),
            ],
        );
        match pressed {
            Some(CALIBRATE) => self.open_page(CALIBRATION_APP),
            Some(_) => self.open_page("ms-settings:display-hdr"),
            None => (),
        }
        f.space(12.0);
        f.heading(ui, "Game");
        f.colored(ui, &hdr::game_summary(game), p.text);
        f.note(ui, &of(NoteKind::Game));
    }

    // ---- what Flatline does in the game ----

    fn set_rule(&self, exe: &str, change: impl FnOnce(&mut Rule)) {
        self.change(|c| change_rule(c, exe, change));
    }

    fn fixes(&mut self, ui: &mut Ui, f: &mut Form, live: &Live, c: &Config) {
        let view = &live.limiter;
        let exe = &view.exe;
        let (has, rule) = saved(view, c);
        let on = has && rule.hdr_fix;
        let display = live.display.unwrap_or_default();
        f.heading(ui, "Fixes for HDR games");
        f.note(
            ui,
            "For HDR that looks gray in the dark or loses detail in bright highlights: a game's own HDR, or a mod's in \
             the game (RenoDX, Luma). Saved for each game, off by default. Works in most DirectX 11, 12 and Vulkan \
             games. Not in games with anti-cheat.",
        );
        if ui.enabled(has, |ui| f.check(ui, FIX, "Fix this game's HDR", rule.hdr_fix))
            && (rule.hdr_fix || self.may_load(view, FIX_NAME))
        {
            self.set_rule(exe, |r| (r.hdr_fix, r.load_told) = (!rule.hdr_fix, r.load_told || !rule.hdr_fix));
        }
        let check = |ui: &mut Ui, f: &mut Form, id, label: &str, checked: bool, tip: &str| {
            let mut hit = false;
            f.indented(INDENT, |f| hit = ui.enabled(on, |ui| f.check(ui, id, label, checked)));
            if !tip.is_empty() {
                ui.tip(tip);
            }
            hit
        };
        let tip = "Many HDR games show dark scenes gray on OLED TVs.\nThis gives shadows the depth they have in SDR.\n\
                   Uses the HDR standard white (203 nits).";
        if check(ui, f, FIX_BLACK, "Deeper blacks (gamma 2.2)", rule.hdr_black_floor, tip) {
            self.set_rule(exe, |r| r.hdr_black_floor ^= true);
        }
        let tip = "For games that send brighter highlights than your display shows.\nKeeps detail in the sky, lights and \
                   the sun instead of a flat white.";
        if check(ui, f, FIX_FIT, "Fit highlights to the display", rule.hdr_tonemap, tip) {
            self.set_rule(exe, |r| r.hdr_tonemap ^= true);
        }

        let fit = on && rule.hdr_tonemap;
        let column = column(ui);
        let label = |text, on| Label { text, indent: INDENT, column, on };
        let own = format!("Same as this display ({})", nits_text(display_peak(&display)));
        let mut names = vec!["No setting in the game (10,000 nits)".to_owned(), own];
        names.extend(GAME_PEAKS.map(nits_text));
        let names: Vec<&str> = names.iter().map(String::as_str).collect();
        let picked = list(ui, f, FIX_GAME_PEAK, label(LABELS[0], fit), &names, game_peak_line(rule.hdr_game_peak));
        ui.tip(
            "The peak brightness set in the game's own HDR menu.\nWhen it already fits your display, Flatline leaves the \
             highlights as they are.",
        );
        if let Some(line) = picked {
            self.set_rule(exe, |r| r.hdr_game_peak = game_peak_at(line));
        }

        let max = display_peak(&display);
        let peak = if rule.hdr_peak > 0 { rule.hdr_peak.min(max) } else { max };
        let row = (MIN_PEAK_NITS, max, STEP_NITS);
        if let Some(to) = slider(ui, f, FIX_PEAK, label(LABELS[1], fit), row, peak, &format!("{peak} nits")) {
            // The right end means the display's own.
            self.set_rule(exe, |r| r.hdr_peak = if to > max - STEP_NITS / 2 { 0 } else { to });
        }
        f.indented(INDENT, |f| f.colored(ui, &peak_info(&rule, &display), ink(ui, fit)));

        let gain = rule.hdr_brightness.clamp(50, 200);
        if let Some(to) = slider(ui, f, FIX_GAIN, label(LABELS[2], on), (50, 200, 5), gain, &format!("{gain}%")) {
            self.set_rule(exe, |r| r.hdr_brightness = to);
        }
        ui.tip("The whole picture brighter or darker.\nUse the game's own HDR brightness first when it has one.");
        if check(ui, f, FIX_COMPARE, "Split screen: left half without the fixes", live.hdr_compare, "") {
            self.shared.ask(Ask::HdrCompare(!live.hdr_compare));
        }
        f.colored(ui, &fix_status(live, &rule), ui.colors().text);
    }

    fn sdr_to_hdr(&mut self, ui: &mut Ui, f: &mut Form, live: &Live, c: &Config) {
        let view = &live.limiter;
        let exe = &view.exe;
        let (has, rule) = saved(view, c);
        let on = has && rule.sdr_hdr;
        let display = live.display.unwrap_or_default();
        f.heading(ui, "SDR games in HDR");
        f.note(
            ui,
            "Shows an SDR game in HDR with correct colors, and brighter highlights if you want them, like Windows Auto \
             HDR. Saved for each game, off by default. Works in DirectX 11 and 12 games. Not in games with anti-cheat.",
        );
        if ui.enabled(has, |ui| f.check(ui, SDR, "Make this game HDR", rule.sdr_hdr))
            && (rule.sdr_hdr || self.may_load(view, SDR_NAME))
        {
            self.set_rule(exe, |r| (r.sdr_hdr, r.load_told) = (!rule.sdr_hdr, r.load_told || !rule.sdr_hdr));
        }

        let column = column(ui);
        let label = |text, on| Label { text, indent: INDENT, column, on };
        let now = HIGHLIGHTS.iter().position(|h| h.1 == rule.sdr_hdr_highlights).unwrap_or(0);
        let picked = list(ui, f, SDR_HIGHLIGHTS, label(LABELS[3], on), &HIGHLIGHTS.map(|h| h.0), now);
        ui.tip(
            "Off (SDR brightness): fixes the washed-out look Windows gives SDR games in HDR, with no extra brightness.\n\
             Brighter highlights: the brightest parts go up to Brightest highlights.\n\
             Brighter highlights and colors: bright reds and blues glow too.",
        );
        if let Some((_, to)) = picked.and_then(|i| HIGHLIGHTS.get(i)) {
            self.set_rule(exe, |r| r.sdr_hdr_highlights = *to);
        }

        // Without highlights only the colors change, so the peak and the limit have nothing to do.
        let bright = on && rule.sdr_hdr_highlights != Highlights::Off;
        let max = display_peak(&display);
        let peak = peak_for(rule.sdr_hdr_peak, max);
        let row = (MIN_PEAK_NITS, max, STEP_NITS);
        if let Some(to) = slider(ui, f, SDR_PEAK, label(LABELS[1], bright), row, peak, &format!("{peak} nits")) {
            self.set_rule(exe, |r| r.sdr_hdr_peak = peak_for(to, max));
        }
        let white = sdr_white(&display);
        let info = if rule.sdr_hdr_highlights == Highlights::Off {
            format!(
                "Highlights are off: the game keeps its SDR brightness ({white} nits at Windows' SDR content brightness) \
                 without the washed-out look Windows gives SDR games in HDR."
            )
        } else {
            format!(
                "White stays at Windows' SDR content brightness ({white} nits); only the brightest parts go up to this. \
                 HUDs and menus that stay on screen get brighter too: on an OLED, lower is easier on the screen."
            )
        };
        f.indented(INDENT, |f| {
            f.colored(ui, &info, ink(ui, bright));
            if ui.enabled(bright, |ui| f.check(ui, SDR_LIMIT, "Limit bright scenes", rule.sdr_hdr_limit)) {
                self.set_rule(exe, |r| r.sdr_hdr_limit ^= true);
            }
            ui.tip(
                "Keeps mostly bright screens, such as snow or menus, from getting too bright as a whole.\nEasier on an \
                 OLED, which would dim them anyway.",
            );
            if ui.enabled(on, |ui| f.check(ui, SDR_SRGB, "Lighter shadows (sRGB curve)", rule.sdr_hdr_srgb)) {
                self.set_rule(exe, |r| r.sdr_hdr_srgb ^= true);
            }
            ui.tip(
                "For games made for the sRGB curve: dark areas a little lighter.\nOff: gamma 2.2, which most games are \
                 made for.",
            );
        });
        f.colored(ui, &sdr_status(live, &rule), ui.colors().text);
    }

    /// Asks before `feature` is turned on for this game, because it loads into it. The caller saves the answer for
    /// `view.exe`, whatever game is in front by then.
    fn may_load(&mut self, view: &View, feature: &str) -> bool {
        let owner = self.host.main_window();
        let exe = &view.exe;
        let rule = rule_for(&self.shared.config(), exe);
        let anti_cheat = if !view.live.anti_cheat.is_empty() {
            Some(view.live.anti_cheat.clone())
        } else if view.running() {
            pacer::find_anti_cheat(view.pid).map(str::to_owned)
        } else {
            anticheat::detect::<&str>(exe, &[], &[]).map(str::to_owned)
        };
        let ask = load_ask(anti_cheat.is_some(), rule.anti_cheat_override, rule.load_told);
        let (heading, text) = load_question(ask, feature, exe, anti_cheat.as_deref(), view.running());
        if ask == LoadAsk::Refuse {
            dialog::info(owner, "Flatline", &heading, &text);
            return false;
        }
        if !self.accept_limiter() {
            return false;
        }
        ask == LoadAsk::Nothing
            || Dialog::new("Flatline", &heading, &text)
                .button(OK, "Turn it on", Kind::Normal)
                .button(CANCEL, "Leave it off", Kind::Primary)
                .default(CANCEL)
                .show(owner)
                .id
                == OK
    }

    // ---- ReShade presets ----

    fn presets(&mut self, ui: &mut Ui, f: &mut Form, live: &Live) {
        let has = live.limiter.has_game();
        f.heading(ui, "ReShade presets");
        f.note(
            ui,
            "Already tuned AdvancedAutoHDR (Pumbo) or the RenoFX HDR Toolkit in ReShade? Import its preset to copy those \
             settings into this game's HDR settings above. Flatline only reads the file; ReShade isn't needed.",
        );
        let import = button(
            IMPORT,
            "Import a ReShade preset…",
            "Reads a ReShade preset (.ini), for example ReShadePreset.ini in the game's folder.\nOnly AdvancedAutoHDR and \
             RenoFX HDR Toolkit settings are used.",
        );
        if f.buttons(ui, &[Button { on: has, ..import }]).is_some() {
            self.import_preset(&live.limiter);
        }
        f.note(ui, if has { &self.hdr.preset.1 } else { "Start a game to import a preset for it." });
    }

    fn import_preset(&mut self, view: &View) {
        let owner = self.host.main_window();
        let Some(file) = sys::pick_file(owner, "Import a ReShade preset", "ReShade presets", "*.ini") else { return };
        let message = self.preset_from(view, &file);
        self.hdr.preset = (view.exe.clone(), message);
    }

    /// Copies the preset's settings into the game's rule and says what it did.
    fn preset_from(&mut self, view: &View, file: &Path) -> String {
        let name = file.file_name().unwrap_or_default().to_string_lossy();
        let bytes = fsx::read_limited(file, MAX_PRESET).unwrap_or_default();
        if bytes.is_empty() {
            return format!("Couldn't read {name}.");
        }
        let preset = reshade_preset::import(&bytes);
        let Some(change) = preset.change else {
            return format!("Nothing imported from {name}. {}", preset.note);
        };
        let rule = rule_for(&self.shared.config(), &view.exe);
        let turns_on = match change {
            Change::Hdr { fix, .. } => (fix && !rule.hdr_fix).then_some(FIX_NAME),
            Change::Sdr { .. } => (!rule.sdr_hdr).then_some(SDR_NAME),
        };
        if turns_on.is_some_and(|feature| !self.may_load(view, feature)) {
            return format!("Nothing imported from {name}. It would turn on a feature that loads into the game.");
        }
        self.set_rule(&view.exe, |r| {
            change.apply(r);
            r.load_told |= r.loads_features();
        });
        imported_text(&preset, &name, &view.exe)
    }

    // ---- mods ----

    fn mods(&mut self, ui: &mut Ui, f: &mut Form, live: &Live) {
        let view = &live.limiter;
        let busy = self.hdr.finder.busy();
        f.heading(ui, "HDR mods");
        f.note(
            ui,
            "RenoDX and Luma mods give many games real HDR, often better than RTX HDR or Windows Auto HDR. Flatline looks \
             the game up in their lists on GitHub when you click.",
        );
        let find = button(FIND, if busy { "Looking…" } else { "Find HDR mods" }, "");
        if f.buttons(ui, &[Button { on: view.has_game() && !busy, ..find }]).is_some() {
            let game = live.game.as_ref().filter(|g| view.running() && g.pid == view.pid);
            let wanted = Wanted {
                exe: view.exe.clone(),
                title: game.map(|g| g.title.clone()).unwrap_or_default(),
                path: if view.running() { win::process_path(view.pid).unwrap_or_default() } else { String::new() },
            };
            self.hdr.found = Found::default();
            let sender = self.host.sender();
            self.hdr.finder.find(ui.host().info(), wanted, move || _ = sender.send(NEWS, 0));
        }
        if busy {
            return f.note(ui, "Reading the RenoDX and Luma mod lists from GitHub…");
        }
        f.note(ui, &self.hdr.found.message);
        let mut open = None;
        for (i, m) in self.hdr.found.mods.iter().enumerate() {
            let full = hdr_mods::label(m);
            let label = fitted(ui, &full, f.w);
            if f.buttons(ui, &[button(MODS + i as Id, &label, if label == full { "" } else { &full })]).is_some()
                && is_allowed_link(&m.link)
                && !is_download_link(&m.link)
            {
                open = Some(m.link.clone());
            }
        }
        if let Some(link) = open {
            self.open_page(&link);
        }
        let warning = ui.colors().warning;
        f.colored(ui, &hdr_mods::warnings(&self.hdr.found.mods), warning);
    }
}

/// Whether there is a game, and its rule.
fn saved(view: &View, c: &Config) -> (bool, Rule) {
    if view.has_game() { (true, view.rule(c)) } else { (false, Rule::default()) }
}

/// The label column of both groups with sliders.
fn column(ui: &Ui) -> f32 {
    INDENT + LABELS.iter().map(|s| ui.c.text_width(s, Font::Body)).fold(0.0, f32::max).ceil() + 12.0
}

fn ink(ui: &Ui, on: bool) -> appkit::theme::Color {
    if on { ui.colors().text2 } else { ui.colors().text3 }
}

/// The text with "…" at its end when a button of this width can't show it all.
fn fitted(ui: &Ui, text: &str, w: f32) -> String {
    let mut short: String = text.into();
    while ui.button_w(&short) > w && short.pop().is_some() {
        if ui.button_w(&format!("{short}…")) <= w {
            return format!("{}…", short.trim_end());
        }
    }
    short
}

/// A list as wide as its longest line.
fn list(ui: &mut Ui, f: &mut Form, id: Id, label: Label, names: &[&str], now: usize) -> Option<usize> {
    let w = list_width(ui, names.iter().copied());
    let r = label.place(ui, f, w);
    ui.enabled(label.on, |ui| ui.dropdown(id, Rect { w: r.w.min(w), ..r }, names, now))
}

/// A slider with room for "1000 nits" at its right.
fn slider(
    ui: &mut Ui,
    f: &mut Form,
    id: Id,
    label: Label,
    range: (i32, i32, i32),
    now: i32,
    text: &str,
) -> Option<i32> {
    /// What `Ui::slider` keeps free for its own label.
    const KEPT: f32 = 52.0;
    let value_w = ui.c.text_width("10000 nits", Font::Bold).ceil() + 1.0;
    let r = label.place(ui, f, value_w + 120.0);
    let on = label.on;
    let value = rect(r.right() - value_w, r.y, value_w, r.h);
    let bar = Rect { w: r.w - value_w + KEPT, ..r };
    let (low, high, step) = (range.0 as f32, range.1 as f32, range.2 as f32);
    // A display that shows no more than the lowest choice leaves nothing to slide.
    let to = ui.enabled(on && high > low, |ui| ui.slider(id, bar, (low, high.max(low + 1.0)), step, now as f32, ""));
    let p = ui.colors();
    ui.text(text, value, Font::Bold, if on { p.text } else { p.text3 }, LEFT);
    to.map(|v| v.round() as i32)
}

/// "1,500 nits"
fn nits_text(nits: i32) -> String {
    if nits >= 1000 { format!("{},{:03} nits", nits / 1000, nits % 1000) } else { format!("{nits} nits") }
}

fn game_peak_line(nits: i32) -> usize {
    match nits {
        AS_DISPLAY => 1,
        _ => GAME_PEAKS.iter().position(|p| *p == nits).map_or(0, |i| i + 2),
    }
}

fn game_peak_at(line: usize) -> i32 {
    match line {
        0 => 0,
        1 => AS_DISPLAY,
        _ => GAME_PEAKS.get(line - 2).copied().unwrap_or(0),
    }
}

/// What "Brightest highlights" does with this game's highlights.
fn peak_info(rule: &Rule, display: &Display) -> String {
    let max = display_peak(display);
    let peak = if rule.hdr_peak > 0 { rule.hdr_peak.min(max) } else { max };
    let game_peak = if rule.hdr_game_peak == AS_DISPLAY { max } else { rule.hdr_game_peak.max(0) };
    let source = source_nits(game_peak, f64::from(rule.hdr_brightness.clamp(50, 200)) / 100.0);
    if !needs_fit(source, peak.into()) {
        return format!("The game's highlights already fit under {peak} nits: they are left as they are.");
    }
    let mut text = if peak >= max {
        "Highlights brighter than your display can show are fitted under its peak, so they keep their detail.".into()
    } else {
        format!("Highlights are fitted under {peak} nits, below your display's {max}. Lower is easier on an OLED.")
    };
    if rule.hdr_game_peak == 0 {
        text += " If the game's HDR menu has a peak brightness setting, pick the same value in Game's peak brightness \
                 above.";
    }
    text
}

/// Heading and text of the question before a feature loads into a game.
fn load_question(ask: LoadAsk, feature: &str, exe: &str, anti_cheat: Option<&str>, running: bool) -> (String, String) {
    let found = anti_cheat.unwrap_or("anti-cheat");
    match ask {
        LoadAsk::Nothing => Default::default(),
        LoadAsk::Refuse => (
            format!("{feature} can't be used in this game"),
            format!(
                "{exe} uses {found}. {feature} has to load into the game, and online that can get you kicked or banned. \
                 Flatline leaves it off."
            ),
        ),
        LoadAsk::Risk => (
            format!("{feature} isn't safe with anti-cheat"),
            format!(
                "{exe} uses {found}. You allowed Flatline's limiter there, but not this.\n\n{feature} loads into the game \
                 and changes its picture. Online, that can get you kicked or banned. Only use it offline."
            ),
        ),
        LoadAsk::FirstTime => {
            let checked = if running {
                format!("Flatline found no anti-cheat in {exe}, but it can miss one.")
            } else {
                format!("{exe} isn't running, so Flatline couldn't check it for anti-cheat.")
            };
            (
                format!("{feature} loads into the game"),
                format!(
                    "{checked}\n\nSome online games kick or ban players for tools that load into them. Only use it for \
                     offline play.\n\nFlatline asks this once for each game."
                ),
            )
        }
    }
}

/// Why nothing of Flatline's runs in the game, or that it is about to. None: it runs.
fn not_in_game(view: &View) -> Option<String> {
    let reason = match view.live.state {
        State::Blocked => return Some("Not available: this game has anti-cheat, so Flatline can't draw in it.".into()),
        State::Failed if view.live.reason.is_empty() => "Flatline couldn't load into the game.".into(),
        State::Failed => view.live.reason.clone(),
        _ if view.normal_runs => "the normal Flatline is running. Close it to use this one in games.".into(),
        _ if !view.dll_here => match view.fallback() {
            Some((_, why)) => why,
            None => "Flatline couldn't load into the game.".into(),
        },
        State::Running if view.live.pid == view.pid => return None,
        _ => return Some("Starting…".into()),
    };
    Some(format!("Not available: {reason}"))
}

fn fix_status(live: &Live, rule: &Rule) -> String {
    let view = &live.limiter;
    let exe = &view.exe;
    let game = live.hdr_game.clone().unwrap_or_default();
    let mut text = match view.live.hdr_fix_state {
        _ if !view.has_game() => return "Start a game to set its HDR fixes.".into(),
        _ if !rule.hdr_fix => return format!("Off for {exe}."),
        _ if !view.running() => format!("On for {exe}. They start with the game."),
        state => not_in_game(view).unwrap_or_else(|| match state {
            fix::RUNNING => "On: fixing the game's HDR.".into(),
            fix::WAITING_FOR_HDR | fix::MADE_HDR => hdr::fix_idle_text(&game),
            fix::UNSUPPORTED => "Not available in this game. The fixes work in DirectX 11, 12 and Vulkan games.".into(),
            fix::LATE_LOAD => {
                "Restart the game with Flatline running: Vulkan games need Flatline from the start.".into()
            }
            fix::FAILED => "Flatline couldn't draw in this game.".into(),
            _ => "Starting…".into(),
        }),
    };
    if game.tools.contains(&Tool::RenoDx) || game.tools.contains(&Tool::Luma) {
        text += " A RenoDX or Luma mod is in this game: it already fixes the HDR, so these fixes may be too much.";
    }
    text
}

fn sdr_status(live: &Live, rule: &Rule) -> String {
    const PHOSPHOR: &str = "Off: Phosphor's HDR switch already makes this game HDR. Turn one of them off.";
    let view = &live.limiter;
    let exe = &view.exe;
    match () {
        _ if !view.has_game() => return "Start a game to make it HDR.".into(),
        _ if !rule.sdr_hdr => return format!("Off for {exe}."),
        _ if !view.running() => return format!("On for {exe}. It starts with the game."),
        _ => (),
    }
    if let Some(why) = not_in_game(view) {
        return why;
    }
    let s = &view.live;
    let mut text: String = match (s.sdr_hdr_state, s.sdr_hdr_reason) {
        (sdr::RUNNING, _) => "On: the game is in HDR.",
        (sdr::WAITING, _) => {
            "Waiting for the game to set up its picture. If this stays, change the game's resolution or window mode once, \
             or restart the game with Flatline running."
        }
        (sdr::NATIVE_HDR, _) if s.hdr_made_by == MadeBy::Phosphor => return PHOSPHOR.into(),
        (sdr::NATIVE_HDR, _) => {
            return "The game has its own HDR on, so there is nothing to convert. Fixes for HDR games (above) can help it."
                .into();
        }
        (sdr::UNSUPPORTED, sdr::API) => {
            return "Not available in this game: SDR to HDR works in DirectX 11 and 12 games.".into();
        }
        (sdr::UNSUPPORTED, _) => return "Not available: this game's picture format can't be converted.".into(),
        (sdr::BLOCKED, reason) => {
            return match reason {
                sdr::FRAME_GENERATION => {
                    "Off: this game includes DLSS Frame Generation, which SDR to HDR doesn't work with."
                }
                sdr::SPECIAL_K => "Off: Special K is in this game, and it has its own HDR.",
                sdr::HDR_MOD => "Off: an HDR mod (RenoDX, Luma or the AutoHDR add-on) is in this game already.",
                sdr::VKD3D => "Not available: this game runs DirectX 12 through Vulkan (vkd3d-proton).",
                sdr::DXVK => "Not available: this game runs DirectX 11 through Vulkan (DXVK).",
                sdr::PHOSPHOR => PHOSPHOR,
                sdr::WRAPPER => {
                    "Off: ReShade or another tool in this game wraps its picture, and SDR to HDR can't set up safely \
                     beside it. Use a ReShade HDR add-on instead."
                }
                _ => "Off because of another tool in this game.",
            }
            .into();
        }
        // Windows HDR turned on after the game set up its picture.
        (sdr::DISPLAY_SDR, _) if s.hdr_display_on || live.display.is_some_and(|d| d.hdr_on) => {
            return "Windows HDR came on after the game set up its picture. Change the game's resolution or window mode \
                    once (or press Alt+Enter twice), or restart the game."
                .into();
        }
        (sdr::DISPLAY_SDR, _) => {
            return "Turn on HDR in Windows (Settings > System > Display > Use HDR), then restart the game.".into();
        }
        (sdr::FAILED, _) => {
            return "Flatline couldn't convert this game's picture, so it stays in SDR.".into();
        }
        _ => return "Starting…".into(),
    }
    .into();
    // Two conversions at once would stack.
    match &live.hdr_game {
        Some(game) if game.rtx_hdr => text += " RTX HDR is also on for this game: turn one of them off.",
        Some(game) if game.auto_hdr => text += " Windows Auto HDR is also on: turn one of them off.",
        _ => (),
    }
    text
}

fn imported_text(preset: &Import, file: &str, exe: &str) -> String {
    let effect = preset.effect.map_or("", |effect| effect.name());
    let mut text = format!("Imported {effect} from {file} for {exe}:");
    for line in &preset.applied {
        text += &format!("\n\u{2022} {line}");
    }
    if !preset.skipped.is_empty() {
        text += &format!("\nNot imported (Flatline has no match): {}.", preset.skipped.join(", "));
    }
    if !preset.note.is_empty() {
        text += &format!("\n{}", preset.note);
    }
    text
}

#[cfg(test)]
mod tests {
    use super::*;
    use flatline_core::hdr::Signal;

    const SCREEN: Display =
        Display { hdr_on: true, peak_nits: 1015, full_frame_nits: 250, sdr_white_nits: 200, calibrated: Some(true) };

    fn running() -> Live {
        let mut live = Live { display: Some(SCREEN), ..Live::default() };
        live.hdr_game = Some(hdr::Game { name: "Game".into(), signal: Some(Signal::Sdr), ..Default::default() });
        let view = &mut live.limiter;
        (view.exe, view.pid, view.dll_here) = ("game.exe".into(), 7, true);
        (view.live.state, view.live.pid) = (State::Running, 7);
        live
    }

    #[test]
    fn the_games_peak_and_its_line_belong_together() {
        for line in 0..GAME_PEAKS.len() + 2 {
            assert_eq!(game_peak_line(game_peak_at(line)), line);
        }
        assert_eq!((game_peak_line(1234), game_peak_at(99)), (0, 0));
        assert_eq!(
            (nits_text(800), nits_text(1015), nits_text(4000)),
            ("800 nits".into(), "1,015 nits".into(), "4,000 nits".into())
        );
    }

    #[test]
    fn highlights_say_whether_they_are_fitted() {
        let mut rule = Rule { hdr_fix: true, ..Rule::default() };
        assert!(
            peak_info(&rule, &SCREEN).contains("fitted under its peak")
                && peak_info(&rule, &SCREEN).contains(" pick the same value")
        );
        rule.hdr_game_peak = AS_DISPLAY;
        assert_eq!(
            peak_info(&rule, &SCREEN),
            "The game's highlights already fit under 1015 nits: they are left as they are."
        );
        rule.hdr_peak = 600;
        assert_eq!(
            peak_info(&rule, &SCREEN),
            "Highlights are fitted under 600 nits, below your display's 1015. Lower is easier on an OLED."
        );
    }

    #[test]
    fn loading_into_a_game_is_asked_about() {
        let q = |ask, anti_cheat, running| load_question(ask, SDR_NAME, "game.exe", anti_cheat, running);
        assert_eq!(q(LoadAsk::Refuse, Some("BattlEye"), true).0, "SDR to HDR can't be used in this game");
        assert!(q(LoadAsk::Risk, None, true).1.starts_with("game.exe uses anti-cheat. You allowed"));
        assert!(q(LoadAsk::FirstTime, None, true).1.starts_with("Flatline found no anti-cheat in game.exe"));
        assert!(q(LoadAsk::FirstTime, None, false).1.starts_with("game.exe isn't running"));
    }

    #[test]
    fn fix_status_follows_the_game() {
        let mut live = running();
        let mut rule = Rule::default();
        assert_eq!(fix_status(&Live::default(), &rule), "Start a game to set its HDR fixes.");
        assert_eq!(fix_status(&live, &rule), "Off for game.exe.");
        rule.hdr_fix = true;
        assert_eq!(fix_status(&live, &rule), "Starting…");
        live.limiter.live.hdr_fix_state = fix::RUNNING;
        assert_eq!(fix_status(&live, &rule), "On: fixing the game's HDR.");
        live.hdr_game.as_mut().unwrap().tools.insert(Tool::Luma);
        assert!(fix_status(&live, &rule).ends_with("may be too much."));
        live.limiter.live.state = State::Blocked;
        assert!(fix_status(&live, &rule).starts_with("Not available: this game has anti-cheat"));
        live.limiter.pid = 0;
        assert!(fix_status(&live, &rule).starts_with("On for game.exe. They start with the game."));
    }

    #[test]
    fn sdr_status_says_what_is_in_the_way() {
        let mut live = running();
        let rule = Rule { sdr_hdr: true, ..Rule::default() };
        live.limiter.live.sdr_hdr_state = sdr::RUNNING;
        assert_eq!(sdr_status(&live, &rule), "On: the game is in HDR.");
        live.hdr_game.as_mut().unwrap().auto_hdr = true;
        assert!(sdr_status(&live, &rule).ends_with("Windows Auto HDR is also on: turn one of them off."));
        live.limiter.live.sdr_hdr_state = sdr::DISPLAY_SDR;
        assert!(sdr_status(&live, &rule).starts_with("Windows HDR came on after"));
        live.display = None;
        assert!(sdr_status(&live, &rule).starts_with("Turn on HDR in Windows"));
        live.limiter.live.sdr_hdr_state = sdr::BLOCKED;
        live.limiter.live.sdr_hdr_reason = sdr::WRAPPER;
        assert!(sdr_status(&live, &rule).starts_with("Off: ReShade or another tool"));
        live.limiter.normal_runs = true;
        assert!(sdr_status(&live, &rule).starts_with("Not available: the normal Flatline"));
    }

    #[test]
    fn an_import_lists_what_it_took() {
        let preset = Import {
            effect: Some(reshade_preset::Effect::RenoFx),
            applied: vec!["Brightest highlights: 600 nits".into()],
            skipped: vec!["Saturation", "Contrast"],
            note: "A remark.".into(),
            ..Import::default()
        };
        assert_eq!(
            imported_text(&preset, "a.ini", "game.exe"),
            "Imported RenoFX HDR Toolkit from a.ini for game.exe:\n• Brightest highlights: 600 nits\n\
             Not imported (Flatline has no match): Saturation, Contrast.\nA remark."
        );
    }
}
