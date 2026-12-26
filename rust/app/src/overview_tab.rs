//! The Overview: the game, its frame rate now, and its cap.

use crate::app::Flatline;
use crate::drs::Driver;
use crate::engine::{Ask, Live};
use crate::game::{Detector, running_apps};
use crate::limiter::{self, CAPS, Tone};
use crate::others;
use crate::shared::Config;
use appkit::canvas::{Canvas as _, Font, LEFT, RIGHT};
use appkit::dialog::{self, CANCEL, Dialog, OK};
use appkit::geom::{Rect, rect};
use appkit::theme::Color;
use appkit::ui::{Id, Kind, TextBox, TextEvent, Ui};
use appkit::window::Item;
use flatline_core::overlays::Kind as Found;
use flatline_core::rules::{CapMode, Method, Pacing};
use flatline_core::{gsync, osd};
use std::thread::sleep;
use std::time::Duration;
use windows::Win32::UI::Input::KeyboardAndMouse::VK_ESCAPE;

const GAME: Id = 1000;
const NOT_A_GAME: Id = 1001;
const PAUSE: Id = 1002;
const MODE: Id = 1010;
const CAP: Id = 1015;
const CAP_TEXT: Id = 1016;
const CAP_BOX: Id = 1017;
const METHOD: Id = 1020;
const PACING: Id = 1025;
const DRIVER_PACING: Id = 1030;
const STATUS: Id = 1031;
const OVERLAY: Id = 1032;
const CHECK: Id = 1033;
const REPORT: Id = 1034;
const SCROLL: Id = 1199;

const ROW: f32 = 32.0;
const GAP: f32 = 8.0;
const GRAPH_MIN: f32 = 72.0;
const MODES: [CapMode; 3] = [CapMode::Off, CapMode::Recommended, CapMode::Manual];
const METHODS: [Method; 3] = [Method::Flatline, Method::Driver, Method::Game];
const PACINGS: [Pacing; 2] = [Pacing::Smooth, Pacing::LowLatency];

/// The cap while it is being changed.
#[derive(Default)]
pub struct CapEdit {
    /// The slider's value while it moves.
    drag: i32,
    /// The number being typed.
    typed: Option<String>,
}

impl Flatline {
    pub fn overview_tab(&mut self, ui: &mut Ui, area: Rect) {
        let (config, live) = (self.shared.config(), self.shared.live());
        let nvidia = matches!(live.limiter.driver, Driver::Here(_));
        let offered = live.limiter.driver_pacing_offered(&config);
        // The graph leaves room for the driver pacing row, so nothing moves when it comes.
        let pacing_row = if nvidia || offered { 24.0 } else { 0.0 };
        let fixed = ROW + GAP + 56.0 + GAP + 16.0 + 4.0 * (ROW + GAP) + 24.0 + GAP + pacing_row + 12.0 + ROW;
        // Room for the outlines of the buttons at the edges.
        const EDGE: f32 = 2.0;
        ui.scroll(SCROLL, area.inset(-EDGE), |ui, page| {
            let mut page = page.inset(EDGE);
            if page.h < fixed + GRAPH_MIN {
                page.w -= 12.0;
            }
            let graph = (page.h - fixed).max(GRAPH_MIN);
            let mut row = |h: f32, gap: f32| {
                let r = page.take_top(h);
                page.take_top(gap);
                r
            };
            self.header(ui, row(ROW, GAP), &live);
            tiles(ui, row(56.0, GAP), &live);
            sparkline(ui, row(graph, 16.0), &live, &config);
            self.limiter_rows(ui, &mut row, &live, &config);
            self.status_line(ui, row(24.0, GAP), &live, &config);
            if pacing_row > 0.0 {
                let r = row(24.0, 0.0);
                if offered {
                    self.driver_pacing(ui, r, &config);
                }
            }
            row(0.0, 12.0);
            self.bottom(ui, row(ROW, 0.0), &config);
            fixed + graph + 2.0 * EDGE
        });
    }

    fn header(&mut self, ui: &mut Ui, mut r: Rect, live: &Live) {
        let p = ui.colors();
        let label = if live.paused { "Resume" } else { "Pause" };
        let button = r.take_right(ui.button_w("Resume"));
        if ui.button(PAUSE, button, label, Kind::Normal) {
            self.shared.ask(Ask::Pause(!live.paused));
        }
        ui.tip("Pause measuring and the overlay. Caps stay on.");
        r.take_right(12.0);
        let (text, color) = match () {
            _ if live.paused => ("Paused", p.warning),
            _ if live.measured.pid != 0 => ("Live", p.success),
            _ => ("Idle", p.text3),
        };
        let badge = r.take_right(ui.c.text_width("Paused", Font::Body).ceil() + 18.0);
        ui.c.fill_circle(badge.x + 5.0, badge.y + badge.h / 2.0, 4.0, color);
        ui.text(text, rect(badge.x + 16.0, badge.y, badge.w - 16.0, badge.h), Font::Body, p.text2, LEFT);
        r.take_right(12.0);

        let view = &live.limiter;
        let has = live.game.is_some() || view.has_game();
        let not = r.take_right(ui.c.text_width("Not a game", Font::Body).ceil() + 4.0);
        ui.enabled(has && !view.picked, |ui| {
            if link(ui, NOT_A_GAME, not, "Not a game") {
                self.shared.ask(Ask::NotAGame);
            }
            ui.tip(
                "Stop treating this app as a game: no overlay, no measuring, no cap.\nAlso with your Not a game \
                 shortcut.\nUndo in Settings > Detection.",
            );
        });
        r.take_right(12.0);

        let name = match &live.game {
            _ if view.picked => format!("{} · picked", view.exe),
            Some(g) if !g.title.is_empty() => g.title.clone(),
            Some(g) => g.exe.clone(),
            None if view.running() => view.exe.clone(),
            None if view.has_game() => format!("{} · closed", view.exe),
            None => "No game yet".into(),
        };
        let w = (ui.c.text_width(&name, Font::Heading).ceil() + 28.0).min(r.w);
        let r = Rect { w, ..r };
        if ui.hovered(GAME) {
            ui.c.fill_round(Rect { x: r.x - 6.0, w: r.w + 6.0, ..r }, 8.0, p.surface2);
        }
        ui.text_cut(&name, Rect { w: r.w - 24.0, ..r }, Font::Heading, p.text, LEFT);
        let (x, y) = (r.right() - 12.0, r.y + r.h / 2.0 + 1.0);
        ui.c.line((x - 4.0, y - 2.0), (x, y + 2.0), p.text2, 1.5);
        ui.c.line((x, y + 2.0), (x + 4.0, y - 2.0), p.text2, 1.5);
        if ui.click(GAME, r) {
            self.pick_app(live, (r.x, r.bottom()));
        }
        ui.ring(GAME, r, 8.0);
        ui.tip("Choose the app the limiter controls.");
    }

    /// Which running app the limiter is for.
    fn pick_app(&self, live: &Live, at: (f32, f32)) {
        let apps = running_apps(&mut Detector::default(), &self.shared.config().set);
        let picked = if live.limiter.picked { live.limiter.pid } else { 0 };
        let mut title = Item::new(1, "Apply the limiter to:");
        title.disabled = true;
        let mut items = vec![title, Item::new(2, "Automatic (the game you're playing)").checked(picked == 0)];
        if !apps.is_empty() {
            items.push(Item::line());
        }
        for (i, (pid, exe, title)) in apps.iter().take(40).enumerate() {
            let short: String = title.chars().take(39).collect();
            let more = if title.chars().count() > 39 { "…" } else { "" };
            items.push(Item::new(100 + i as u32, &format!("{exe}\t{short}{more}")).checked(*pid == picked));
        }
        match self.host.menu_at(&items, Some(at)) {
            Some(2) if picked != 0 => self.shared.ask(Ask::Pick(None)),
            Some(id @ 100..) => {
                if let Some((pid, exe, _)) = apps.into_iter().nth(id as usize - 100) {
                    self.shared.ask(Ask::Pick(Some((pid, exe))));
                }
            }
            _ => (),
        }
    }

    fn limiter_rows(&mut self, ui: &mut Ui, row: &mut dyn FnMut(f32, f32) -> Rect, live: &Live, c: &Config) {
        let view = &live.limiter;
        let p = ui.colors();
        let has = view.has_game();
        let mode = view.mode(c);
        let exe = &view.exe;
        let cap = if has && view.using_game(c) { "Target" } else { "Cap" };
        let widest = ["Limiter", "Method", "Target", "Pacing"].map(|s| ui.c.text_width(s, Font::Body));
        let label_w = widest.into_iter().fold(0.0, f32::max).ceil() + 16.0;
        let mut label = |ui: &mut Ui, text: &str| {
            let mut r = row(ROW, GAP);
            ui.text(text, r.take_left(label_w), Font::Body, p.text, LEFT);
            r
        };

        let r = label(ui, "Limiter");
        let now = if has { MODES.iter().position(|m| *m == mode).unwrap_or(0) } else { 0 };
        ui.enabled(has, |ui| {
            if let Some(i) = ui.segmented(MODE, r, &["Off", "Recommended", "Manual"], now) {
                self.cap_edit = CapEdit::default();
                self.change(|c| limiter::set_mode(c, view, MODES[i]));
            }
        });
        ui.tip("Off: no cap.\nRecommended: just under your top refresh rate (138 fps at 144 Hz). NVIDIA's formula, the same one Reflex uses.\nManual: your own cap.");

        let r = label(ui, cap);
        self.cap_row(ui, r, live, c);

        let r = label(ui, "Method");
        let method = METHODS.iter().position(|m| *m == view.method(c)).unwrap_or(0);
        ui.enabled(has && mode != CapMode::Off, |ui| {
            if let Some(i) = ui.segmented(METHOD, r, &["Flatline", "Driver", "Game's own"], method)
                && (METHODS[i] != Method::Flatline || self.accept_limiter())
            {
                self.change(|c| {
                    limiter::change_rule(c, exe, |rule| rule.method = METHODS[i]);
                    // New games start with the method picked last, but not the game's own: most need a cap from Flatline.
                    if METHODS[i] != Method::Game {
                        c.set.default_method = METHODS[i];
                    }
                });
            }
        });
        let driver = if view.other_card.is_some() {
            "Driver: needs an NVIDIA graphics card."
        } else {
            "Driver: the NVIDIA driver's cap. Safe with anti-cheat. Applies on the next game start."
        };
        ui.tip(&format!(
            "Flatline: its own limiter, loaded into the game. Changes apply at once. Not for games with anti-cheat: \
             Settings > Limiter decides what they use.\n{driver}\nGame's own: set the target in the game's settings, \
             and Flatline checks that the game holds it."
        ));

        let r = label(ui, "Pacing");
        let pacing = PACINGS.iter().position(|x| *x == view.pacing(c)).unwrap_or(0);
        ui.enabled(has && mode != CapMode::Off && view.using_live(c), |ui| {
            if let Some(i) = ui.segmented(PACING, r, &["Smooth", "Low latency"], pacing) {
                self.change(|c| {
                    // New games start with the pacing picked last.
                    c.set.pacing = PACINGS[i];
                    limiter::change_rule(c, exe, |rule| rule.pacing = Some(PACINGS[i]));
                });
            }
        });
        ui.tip(
            "Smooth: the most even motion, with a little input lag. Best for slower or story games.\nLow latency: the \
             fastest response, much like NVIDIA Reflex, on any card. Costs a few % fps while the GPU is maxed out.",
        );
    }

    fn driver_pacing(&mut self, ui: &mut Ui, r: Rect, c: &Config) {
        let text = "Let the NVIDIA driver pace (all games)";
        let w = (ui.c.text_width(text, Font::Body) + 36.0).min(r.w);
        if ui.check(DRIVER_PACING, Rect { w, ..r }, text, Some(c.set.driver_pacing)) {
            self.change(|c| c.set.driver_pacing ^= true);
        }
        ui.tip(
            "The NVIDIA driver caps the frame rate and starts each frame just in time, as RTSS's NVIDIA Reflex mode does.\n\
             For 64-bit DirectX 11 and 12 games with Low latency pacing. One with NVIDIA Reflex of its own is left alone: \
             turn it on in the game instead.\nNothing is saved in the driver: unchecking it or closing the game ends it.",
        );
    }

    fn cap_row(&mut self, ui: &mut Ui, r: Rect, live: &Live, c: &Config) {
        let view = &live.limiter;
        let (rule, has) = (view.rule(c), view.has_game());
        let exe = view.exe.clone();
        let mode = view.mode(c);
        let shown = match mode {
            CapMode::Manual if self.cap_edit.drag > 0 => self.cap_edit.drag,
            CapMode::Off => 0,
            _ => view.desired(c),
        };
        // While off, the circle rests on the last cap of the user's own.
        let at = [shown, rule.fps, view.recommended(), 120].into_iter().find(|v| *v > 0).unwrap_or(120);
        let high = (view.max_hz.round() as i32).max(240).max(shown);
        let label = match shown {
            _ if self.cap_edit.typed.is_some() => String::new(),
            1.. => format!("{shown} fps"),
            _ if has && mode == CapMode::Off => "Off".into(),
            _ => "—".into(),
        };
        ui.enabled(has, |ui| {
            let range = (30.0, high as f32);
            if let Some(v) = ui.slider(CAP, r, range, 1.0, at.clamp(30, high) as f32, &label) {
                let fps = v.round() as i32;
                if mode != CapMode::Manual {
                    self.change(|c| {
                        limiter::change_rule(c, &exe, |rule| (rule.mode, rule.fps) = (CapMode::Manual, fps));
                    });
                }
                self.cap_edit.drag = fps;
                self.shared.ask(Ask::Drag(fps));
            }
        });
        ui.tip("Drag to set your own cap. Switches Limiter to Manual. Click the number to type one.");
        // Let go, or changed with a key: now it is saved.
        if self.cap_edit.drag > 0 && ui.active() != CAP {
            let fps = std::mem::take(&mut self.cap_edit.drag);
            self.set_cap(&exe, fps);
            self.shared.ask(Ask::Drag(0));
        }
        let number = rect(r.right() - 72.0, r.y, 72.0, r.h);
        if let Some(mut typed) = self.cap_edit.typed.take() {
            let o = TextBox { number: true, max: 3, ..TextBox::default() };
            let event = ui.text_box(CAP_BOX, number, &mut typed, o);
            self.cap_edit.typed = Some(typed.clone());
            if event == Some(TextEvent::Enter) || ui.painting() && ui.focus() != CAP_BOX {
                self.cap_edit.typed = None;
                if let Ok(fps @ 1..) = typed.parse::<i32>() {
                    self.set_cap(&exe, fps.clamp(*CAPS.start(), *CAPS.end()));
                }
                ui.set_focus(CAP);
                self.host.repaint();
            }
        } else if ui.enabled(has, |ui| ui.click(CAP_TEXT, number)) {
            self.cap_edit.typed = Some(if shown > 0 { shown } else { at }.to_string());
            ui.set_focus(CAP_BOX);
        }
        ui.ring(CAP_TEXT, number, 6.0);
    }

    fn set_cap(&mut self, exe: &str, fps: i32) {
        self.change(|c| limiter::change_rule(c, exe, |rule| (rule.mode, rule.fps) = (CapMode::Manual, fps)));
    }

    /// Esc puts the number back.
    pub fn cap_key(&mut self, vk: u16) -> bool {
        vk == VK_ESCAPE.0 && self.cap_edit.typed.take().is_some()
    }

    fn status_line(&mut self, ui: &mut Ui, r: Rect, live: &Live, c: &Config) {
        let view = &live.limiter;
        let p = ui.colors();
        let (mut line, mut tip) = view.status(c);
        if let Some(said) = self.said.now() {
            line = said.into();
            tip.clear();
            return ui.text_cut(&line, r, Font::Body, p.text, LEFT);
        }
        let (on, cap) = (view.mode(c) != CapMode::Off, view.desired(c));
        let conflict = on && view.conflicts.count > 0;
        if on
            && !conflict
            && let Some(card) = &live.gsync
            && let Some(advice) = gsync::cap_advice(
                cap.into(),
                live.game.as_ref().map_or(0, |g| g.hz).into(),
                c.set.vrr_min_hz.into(),
                gsync::TWEAKS[gsync::FRAME_DOUBLING].effective(card.tweaks[gsync::FRAME_DOUBLING]),
            )
        {
            line += " · frame doubling";
            tip = advice;
        }
        let color = tone_color(ui, view.tone(c));
        ui.c.fill_circle(r.x + 5.0, r.y + r.h / 2.0, 4.0, color);
        let text = rect(r.x + 16.0, r.y, r.w - 16.0, r.h);
        let blocked = !view.live.anti_cheat.is_empty() && view.method(c) == Method::Flatline;
        let ink = if conflict || blocked { p.accent_hi } else { p.text2 };
        ui.text_cut(&line, text, Font::Body, ink, LEFT);
        if conflict || blocked {
            if ui.click(STATUS, text) {
                if conflict { self.check_others() } else { self.choose_for_anti_cheat(live, c) }
            }
            ui.ring(STATUS, text, 6.0);
        } else {
            ui.click(STATUS, Rect { w: 0.0, ..text });
        }
        // The tip belongs to the whole line.
        if !tip.is_empty() {
            ui.tip(&tip);
        }
    }

    fn bottom(&mut self, ui: &mut Ui, mut r: Rect, c: &Config) {
        let report = r.take_right(ui.button_w("Export report"));
        if ui.button(REPORT, report, "Export report", Kind::Normal) {
            self.export_report(Some((report.x, report.bottom())));
        }
        ui.tip("Copy or save a text report.");
        r.take_right(GAP);
        let check = r.take_right(ui.button_w("Check other apps"));
        if ui.button(CHECK, check, "Check other apps", Kind::Normal) {
            self.check_others();
        }
        ui.tip("Look for other frame limiters and overlays around the game, and how to fix any that get in the way.");
        let key = c.set.overlay_key.trim();
        let long = format!("Show overlay ({key})");
        let fits = !key.is_empty() && ui.c.text_width(&long, Font::Body) + 36.0 <= r.w;
        let text = if fits { long.as_str() } else { "Show overlay" };
        let w = (ui.c.text_width(text, Font::Body) + 36.0).min(r.w);
        if ui.check(OVERLAY, Rect { w, ..r }, text, Some(c.set.overlay_shown)) {
            self.change(|c| c.set.overlay_shown ^= true);
        }
    }

    // ---- questions ----

    /// Once, before Flatline's own limiter is used for the first time.
    pub fn accept_limiter(&mut self) -> bool {
        if self.shared.config().set.limiter_notice_accepted {
            return true;
        }
        let other = if self.shared.live().limiter.other_card.is_some() { "Don't use it" } else { "Use the driver cap" };
        let yes = Dialog::new(
            "Flatline",
            "Use Flatline's limiter for single-player games only",
            "It runs inside the game, like RTSS, so changes apply at once. New games use it unless you pick another method \
             on the Overview.\n\nIn games with anti-cheat, Flatline uses the driver cap or the game's own limiter instead \
             (Settings > Limiter) and tells you.\n\nIt can miss some anti-cheat, and some online games kick or ban players \
             for such tools, so use it offline.",
        )
        .button(CANCEL, other, Kind::Normal)
        .button(OK, "Use Flatline's limiter", Kind::Primary)
        .show(self.host.main_window())
        .id
            == OK;
        self.change(|c| {
            if yes {
                c.set.limiter_notice_accepted = true;
            } else {
                c.set.default_method = Method::Driver;
            }
        });
        yes
    }

    /// Anti-cheat was found in the game: what holds its cap.
    fn choose_for_anti_cheat(&mut self, live: &Live, c: &Config) {
        const DRIVER: i32 = 10;
        const GAME: i32 = 11;
        const FLATLINE: i32 = 12;
        let view = &live.limiter;
        let on = view.rule(c).anti_cheat_override;
        let game = !on && c.set.anti_cheat_method == Method::Game;
        let answer = Dialog::new("Flatline", &format!("{} found in {}", view.live.anti_cheat, view.exe), "")
            .choice(DRIVER, "Driver cap", limiter::driver_cap_text(view.other_card.is_some()), Kind::Normal)
            .choice(
                GAME,
                "The game's own limiter",
                "Flatline sets no cap. You set it in the game's settings, and Flatline checks that it holds.",
                Kind::Normal,
            )
            .choice(
                FLATLINE,
                if on { "Keep Flatline's limiter" } else { "Flatline's limiter anyway" },
                "Loads into the game. Online, that can get you kicked or banned. The HDR tab's features stay off until you \
                 turn them on yourself.",
                Kind::Normal,
            )
            .button(CANCEL, "Cancel", Kind::Normal)
            .default(if on {
                FLATLINE
            } else if game {
                GAME
            } else {
                DRIVER
            })
            .show(self.host.main_window())
            .id;
        let exe = view.exe.clone();
        self.change(|c| {
            limiter::change_rule(c, &exe, |rule| match answer {
                FLATLINE if !on => rule.allow_limiter_despite_anti_cheat(),
                DRIVER | GAME => {
                    rule.anti_cheat_override = false;
                    rule.method = if answer == GAME { Method::Game } else { Method::Driver };
                }
                _ => (),
            });
        });
    }

    /// "Check other apps": looks again; the answer comes with the next news.
    fn check_others(&mut self) {
        let live = self.shared.live();
        if live.others.pid == 0 || live.game.is_none() {
            dialog::info(
                self.host.main_window(),
                "Flatline",
                "Start a game first",
                "Flatline checks the overlays and frame tools around the game you're playing.",
            );
            return;
        }
        self.check_asked = Some(live.checks);
        self.shared.ask(Ask::CheckOthers);
    }

    /// Shows what was found, with plain fixes.
    pub fn show_check(&mut self) {
        const QUIT: i32 = 10;
        const STEPS: i32 = 11;
        let live = self.shared.live();
        if self.check_asked.is_none_or(|before| live.checks == before) {
            return;
        }
        self.check_asked = None;
        let found = &live.others.findings;
        let game = live.game.as_ref().map_or("this game", |g| g.exe.as_str());
        let of = |kind: Found| found.iter().filter(move |f| f.kind == kind);
        let heading = match (of(Found::Conflict).count(), of(Found::Latency).count()) {
            (0, 0) => "Nothing else is limiting this game's frame rate".into(),
            (0, _) => "Nothing else is limiting the frame rate, but an overlay may add delay".into(),
            (1, _) => format!("{} is also limiting this game's frame rate", live.limiter.conflicts.names),
            (n, _) => format!("{n} other apps are also limiting this game's frame rate"),
        };
        let mut text = Vec::new();
        for (kind, title) in
            [(Found::Conflict, "Needs fixing:"), (Found::Latency, "Might add delay:"), (Found::Info, "Fine to keep:")]
        {
            let lines: Vec<_> = of(kind).map(|f| format!("\n\u{2022} {}", f.summary)).collect();
            if !lines.is_empty() {
                text.push(format!("{title}{}", lines.concat()));
            }
        }
        if !live.others.modules_readable {
            text.push(format!(
                "Couldn't check what's loaded inside {game}: its anti-cheat blocks it. Apps running beside it were still \
                 checked."
            ));
        }
        if text.is_empty() {
            text.push(format!("Nothing else is limiting, hooking or drawing over {game}."));
        }
        let mut names: Vec<&str> = live.others.closable.iter().map(|(name, _)| *name).collect();
        names.dedup();
        let steps: Vec<_> = found
            .iter()
            .filter(|f| !f.steps.is_empty())
            .map(|f| format!("{}: {}", f.overlay.name(), f.steps))
            .collect();
        let mut ask = Dialog::new("Flatline", &heading, &text.join("\n\n"));
        if !steps.is_empty() {
            ask = ask.button(STEPS, "How to fix it myself", Kind::Normal);
        }
        if !names.is_empty() {
            ask = ask.button(QUIT, &format!("Quit {} for me", list(&names)), Kind::Normal);
        }
        match ask.button(OK, "Done", Kind::Primary).cancel(OK).show(self.host.main_window()).id {
            STEPS => dialog::info(self.host.main_window(), "Flatline", "How to fix it", &steps.join("\n\n")),
            QUIT => {
                let mut failed: Vec<&str> =
                    live.others.closable.iter().filter(|(_, pid)| !others::quit(*pid)).map(|(name, _)| *name).collect();
                failed.dedup();
                // They need a moment to go before Flatline looks again.
                sleep(Duration::from_millis(200));
                self.shared.ask(Ask::CheckOthers);
                if !failed.is_empty() {
                    let text = format!("Couldn't close {}. Close it from its tray icon.", list(&failed));
                    dialog::info(self.host.main_window(), "Flatline", "Still running", &text);
                }
            }
            _ => (),
        }
    }
}

/// "RTSS", "RTSS and Special K", "RTSS, Special K and CapFrameX"
fn list(names: &[&str]) -> String {
    match names {
        [] => String::new(),
        [one] => (*one).into(),
        [most @ .., last] => format!("{} and {last}", most.join(", ")),
    }
}

/// Text to click, without an underline, in the box it is given.
fn link(ui: &mut Ui, id: Id, r: Rect, text: &str) -> bool {
    let p = ui.colors();
    let hot = ui.hovered(id) || ui.focused(id);
    ui.text(text, r, Font::Body, if hot { p.accent_hi } else { p.text2 }, LEFT);
    let clicked = ui.click(id, r);
    ui.ring(id, r, 4.0);
    clicked
}

pub fn tone_color(ui: &Ui, tone: Tone) -> Color {
    let p = ui.colors();
    match tone {
        Tone::Neutral => p.text3,
        Tone::Good => p.success,
        Tone::Busy => p.warning,
        Tone::Bad => p.danger,
    }
}

fn tiles(ui: &mut Ui, r: Rect, live: &Live) {
    let p = ui.colors();
    let m = &live.measured;
    let some = |on: bool, text: String| if on { text } else { "—".into() };
    let now = m.pid != 0 && m.recent.frames > 0 && m.fast.present_intervals > 0;
    let values = [
        ("FPS", some(now, format!("{:.0}", m.fast.avg_fps))),
        ("1% low", some(m.pid != 0 && m.recent.low1_fps > 0.0, format!("{:.0}", m.recent.low1_fps))),
        ("Frame time", some(now, format!("{:.1} ms", m.fast.avg_ms))),
    ];
    for (i, (name, value)) in values.iter().enumerate() {
        let tile = r.column(i, 3, GAP);
        ui.c.fill_round(tile, 8.0, p.surface);
        let inner = tile.inset_xy(12.0, 6.0);
        ui.text(name, rect(inner.x, inner.y, inner.w, 16.0), Font::Small, p.text2, LEFT);
        let ink = if value == "—" { p.text3 } else { p.text };
        ui.text_cut(value, rect(inner.x, inner.y + 17.0, inner.w, inner.h - 17.0), Font::Title, ink, LEFT);
    }
}

/// The frame time of the last ten seconds, with the target as a dashed line in the middle.
fn sparkline(ui: &mut Ui, r: Rect, live: &Live, c: &Config) {
    let p = ui.colors();
    ui.c.fill_round(r, 8.0, p.surface);
    let mut inner = r.inset_xy(12.0, 8.0);
    let caption = inner.take_top(16.0);
    inner.take_top(4.0);
    let m = &live.measured;
    let view = &live.limiter;
    let cap = if m.pid != 0 && m.pid == view.pid && view.mode(c) != CapMode::Off { view.desired(c) } else { 0 };
    let top = osd::graph_top_ms(cap, m.recent.p50_ms);
    let target = top / 2.0;
    ui.text("Frame time", caption, Font::Small, p.text2, LEFT);
    let text = format!("Target {target:.1} ms");
    ui.text(&text, caption, Font::Small, p.text2, RIGHT);
    let swatch = caption.right() - ui.c.text_width(&text, Font::Small) - 8.0;
    dashes(ui, swatch - 18.0, swatch, caption.y + caption.h / 2.0, p.text2);

    let y = |ms: f64| inner.bottom() - 1.0 - (ms / top).clamp(0.0, 1.0) as f32 * (inner.h - 2.0);
    let newest = m.graph.iter().map(|f| f.qpc).max().unwrap_or(0);
    let samples: Vec<_> = m
        .graph
        .iter()
        .map(|f| osd::GraphSample {
            age_seconds: (newest - f.qpc) as f64 / m.frequency.max(1) as f64,
            ms: if f.present_ms > 0.0 { f.present_ms } else { f.display_ms }.into(),
        })
        .collect();
    if samples.len() < 2 {
        ui.text("Waiting for frames", inner, Font::Small, p.text2, appkit::canvas::CENTER);
        return;
    }
    dashes(ui, inner.x, inner.right(), y(target), p.text3);
    let scale = ui.c.scale();
    let columns = osd::max_per_column(&samples, crate::session::LIVE_SECONDS, (inner.w * scale) as usize);
    let mut last = None;
    for (i, ms) in columns.into_iter().enumerate() {
        let Some(ms) = ms else { continue };
        let at = (inner.x + i as f32 / scale, y(ms));
        if let Some(last) = last {
            let slow = ms > target * osd::STUTTER_RATIO;
            ui.c.line(last, at, if slow { p.warning } else { p.accent }, 1.5);
        }
        if ms > top {
            ui.c.line((at.0, inner.y), (at.0, inner.y + 5.0), p.danger, 1.5);
        }
        last = Some(at);
    }
}

/// A dashed line that starts and ends with a whole dash.
pub fn dashes(ui: &mut Ui, left: f32, right: f32, y: f32, color: Color) {
    let s = ui.c.scale();
    let px = |v: f32| (v * s).round() as i32;
    for (a, b) in flatline_core::text::dash_bars(px(left), px(right), px(4.0).max(2), px(3.0).max(2)) {
        ui.c.fill_rect(rect(a as f32 / s, y - 0.5, (b - a) as f32 / s, 1.0), color);
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn names_in_a_sentence() {
        assert_eq!(list(&["RTSS"]), "RTSS");
        assert_eq!(list(&["RTSS", "Special K"]), "RTSS and Special K");
        assert_eq!(list(&["RTSS", "Special K", "CapFrameX"]), "RTSS, Special K and CapFrameX");
    }
}
