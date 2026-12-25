//! The Analyzer: the last ten seconds as a graph, the numbers, latency before and after, and how the picture gets to the
//! display.

use crate::app::Flatline;
use crate::engine::{Ask, Live};
use crate::form::{Button, Form, button};
use crate::overview_tab::dashes;
use crate::report::save_as;
use crate::session::{LIVE_SECONDS, file_part};
use crate::shared::Config;
use crate::trace::State;
use crate::win;
use appkit::canvas::{Canvas as _, Font, LEFT, RIGHT};
use appkit::dialog::{self, Dialog, OK};
use appkit::geom::{Rect, rect};
use appkit::sys;
use appkit::theme::Color;
use appkit::ui::{Id, Kind, Ui};
use flatline_core::frames::{FlickerRisk, Stats, flag};
use flatline_core::latency::{self, Metric};
use flatline_core::{gsync, presentation};

const SCROLL: Id = 1399;
const LATENCY: Id = 1200;
const PATH: Id = 1201;
const VERIFY: Id = 1210;
const EXPORT: Id = 1211;
const LOG: Id = 1212;
const NEW: Id = 1213;
const INPUT: Id = 1220;
const BEFORE: Id = 1221;
const AFTER: Id = 1222;
const CLEAR: Id = 1223;
const CHANGE_HEAD: Id = 1224;
const ROWS: Id = 1230;

const ROW: f32 = 24.0;
const CELL: f32 = 12.0;
const NONE: &str = "—";

/// Which parts are open, and what the dialogs have shown.
pub struct Analyzer {
    latency: bool,
    path: bool,
    height: f32,
    verified: u32,
}

impl Default for Analyzer {
    fn default() -> Self {
        Self { latency: true, path: false, height: 0.0, verified: 0 }
    }
}

impl Flatline {
    pub fn analyzer_tab(&mut self, ui: &mut Ui, area: Rect) {
        let (config, live) = (self.shared.config(), self.shared.live());
        let was = self.analyzer.height;
        ui.scroll(SCROLL, area, |ui, page| {
            let page = Rect { w: page.w - if was > page.h { 12.0 } else { 0.0 }, ..page };
            let mut f = Form::new(ui, page, &[]);
            f.note(ui, &status(&live));
            graph(ui, f.row(140.0), &live, &config);
            stats_table(ui, f.row(ROW * 14.0), &live);
            self.session_buttons(ui, &mut f, &live);
            f.space(8.0);
            let mut open = self.analyzer.latency;
            if f.section(ui, LATENCY, "Latency", &mut open, false) {
                self.compare_latency(ui, &mut f, &live, &config);
                f.space(8.0);
            }
            self.analyzer.latency = open;
            let mut open = self.analyzer.path;
            if f.section(ui, PATH, "Presentation", &mut open, false) {
                presentation(ui, &mut f, &live);
            }
            self.analyzer.path = open;
            self.analyzer.height = f.height();
            f.height()
        });
    }

    fn session_buttons(&mut self, ui: &mut Ui, f: &mut Form, live: &Live) {
        let verifying = live.measured.verifying;
        let pressed = f.buttons(
            ui,
            &[
                Button { on: !verifying, ..button(VERIFY, "Verify", "Compare with PresentMon for 60 s.") },
                button(EXPORT, "Export CSV", "Save every frame to a CSV file."),
                button(LOG, "Session log", "Open the session log folder."),
                button(NEW, "New session", "Log this session and start a new one."),
            ],
        );
        match pressed {
            Some(VERIFY) => self.shared.ask(Ask::Verify),
            Some(EXPORT) => self.export_frames(live),
            Some(LOG) => self.open_log(),
            Some(NEW) => self.shared.ask(Ask::Reset),
            _ => (),
        }
    }

    fn export_frames(&mut self, live: &Live) {
        let owner = self.host.main_window();
        if live.measured.whole.frames == 0 {
            let text = "Play the game for a few seconds first.";
            return dialog::info(owner, "Flatline", "There are no frames to export yet", text);
        }
        let name = format!("Flatline-{}-{}.csv", file_part(&live.measured.exe), win::file_time_stamp());
        if let Some(path) = save_as(owner, "Export frame times", &name, "CSV files", "*.csv", None) {
            self.shared.ask(Ask::ExportFrames(path));
        }
    }

    /// The folder with the log, and the log marked in it.
    fn open_log(&self) {
        let log = self.home.data.join("sessions.csv");
        let explorer = std::path::Path::new(win::windows_folder()).join("explorer.exe");
        let select = format!("/select,\"{}\"", log.display());
        if !log.exists() || sys::start(&explorer, &select, &[], false, None).is_err() {
            sys::open(&self.home.data.to_string_lossy());
        }
    }

    fn compare_latency(&mut self, ui: &mut Ui, f: &mut Form, live: &Live, c: &Config) {
        let view = &live.latency;
        let tracking = c.set.latency_input;
        if f.check(ui, INPUT, "Measure input lag (uses a little CPU)", tracking) {
            self.change(|c| c.set.latency_input ^= true);
        }
        let rows = Metric::ALL.len() + 1 + usize::from(view.phosphor.is_some());
        latency_table(ui, f.row(ROW * rows as f32), live, tracking);
        f.note(ui, &hint(live));
        let clear = |busy| button(CLEAR, if busy { "Cancel" } else { "Clear results" }, "");
        let side = |i: usize, idle: &str| match view.recording {
            Some((side, _)) if side == i && view.waiting => "Waiting for game…".into(),
            Some((side, left)) if side == i => format!("Recording… {left} s"),
            _ => idle.to_owned(),
        };
        let busy = view.recording.is_some();
        let (before, after) = (side(0, "Record before"), side(1, "Record after"));
        let pressed = if view.phosphor.is_some() {
            f.buttons(ui, &[clear(false)])
        } else {
            let record = |id, label| Button { on: !busy, ..button(id, label, "") };
            f.buttons(ui, &[record(BEFORE, &before), record(AFTER, &after), clear(busy)])
        };
        match pressed {
            Some(BEFORE) => self.shared.ask(Ask::RecordLatency(0)),
            Some(AFTER) => self.shared.ask(Ask::RecordLatency(1)),
            Some(CLEAR) => self.shared.ask(Ask::ClearLatency),
            _ => (),
        }
    }

    /// Shows the outcome of a check against PresentMon once, when no game is in the way.
    pub fn show_verified(&mut self) {
        const FOLDER: i32 = 10;
        let live = self.shared.live();
        let v = &live.measured.verified;
        if v.number == self.analyzer.verified || live.in_front {
            return;
        }
        self.analyzer.verified = v.number;
        let (heading, body) = v.report.split_once('\n').unwrap_or((&v.report, ""));
        // The heading says it; the file keeps the word in front.
        let heading = ["MATCH: ", "DIFFERENT: "].iter().find_map(|p| heading.strip_prefix(p)).unwrap_or(heading);
        let text =
            [body.trim(), v.details.trim()].into_iter().filter(|s| !s.is_empty()).collect::<Vec<_>>().join("\n\n");
        let mut ask = Dialog::new("Flatline vs PresentMon", heading, &text);
        if v.folder.is_some() {
            ask = ask.button(FOLDER, "Open folder", Kind::Normal);
        }
        if ask.button(OK, "OK", Kind::Primary).cancel(OK).show(self.host.main_window()).id == FOLDER
            && let Some(folder) = &v.folder
        {
            sys::open(&folder.to_string_lossy());
        }
    }
}

fn status(live: &Live) -> String {
    let m = &live.measured;
    match () {
        _ if !m.message.is_empty() => m.message.clone(),
        _ if live.paused => "Monitoring is paused. Press Resume on the Overview tab.".into(),
        _ if m.pid == 0 => "Waiting for a game. Bring the game to the front.".into(),
        _ => {
            let mut text = format!("Measuring {} with PresentMon 2.6.1 timing.", m.exe);
            if m.truncated {
                text += " Oldest frames dropped to save memory.";
            }
            if let Some(warning) = m.loss.warning() {
                text = format!("{text}\n{warning}");
            }
            text
        }
    }
}

/// Display and present times of the last ten seconds, with the lines the frame rate shouldn't fall below.
fn graph(ui: &mut Ui, r: Rect, live: &Live, c: &Config) {
    let p = ui.colors();
    ui.c.fill_round(r, 8.0, p.surface);
    let mut inner = r.inset_xy(CELL, 8.0);
    let legend = inner.take_top(16.0);
    inner.take_top(10.0);
    let m = &live.measured;
    let newest = m.graph.iter().map(|f| f.qpc).max().unwrap_or(0);
    let age = |qpc: u64| (newest - qpc) as f64 / m.frequency.max(1) as f64;
    let frames: Vec<_> = m.graph.iter().filter(|f| age(f.qpc) <= LIVE_SECONDS).collect();
    if frames.is_empty() {
        ui.text("Waiting for frames", legend, Font::Small, p.text2, LEFT);
    } else {
        let mut x = legend.x;
        let y = legend.y + legend.h / 2.0;
        for (name, color, width) in [("Display", p.success, 2.0), ("Present", p.text3, 1.0), ("Spike", p.danger, 0.0)] {
            if width > 0.0 {
                ui.c.line((x, y), (x + 14.0, y), color, width);
                x += 20.0;
            } else {
                ui.c.fill_circle(x + 4.0, y, 3.0, color);
                x += 14.0;
            }
            let w = ui.c.text_width(name, Font::Small).ceil();
            ui.text(name, rect(x, legend.y, w + 1.0, legend.h), Font::Small, p.text2, LEFT);
            x += w + 16.0;
        }
    }

    let median =
        [m.recent.median_display_ms, m.recent.p50_ms].into_iter().find(|ms| *ms > 0.0).unwrap_or(1000.0 / 60.0);
    let highest = frames.iter().map(|f| f64::from(f.display_ms.max(f.present_ms)) * 1.1).fold(0.0, f64::max);
    let top = (highest.min(median * 5.0).max(median * 2.0).max(10.0) / 5.0).ceil() * 5.0;
    let step = if top <= 20.0 {
        5.0
    } else if top <= 50.0 {
        10.0
    } else {
        20.0
    };
    let label_w = ui.c.text_width("100 ms", Font::Small).ceil() + 6.0;
    let left = inner.x + label_w;
    let y = |ms: f64| inner.bottom() - 4.0 - (ms / top).clamp(0.0, 1.0) as f32 * (inner.h - 4.0);
    let mut at = 0.0;
    while at <= top + 0.01 {
        ui.c.fill_rect(rect(left, y(at) - 0.5, inner.right() - left, 1.0), p.border);
        let label = rect(inner.x, y(at) - 8.0, label_w - 6.0, 16.0);
        ui.text(&format!("{at:.0} ms"), label, Font::Small, p.text2, RIGHT);
        at += step;
    }

    // Older frames first; only the last ten seconds.
    let x = |qpc: u64| inner.right() - (age(qpc) / LIVE_SECONDS).clamp(0.0, 1.0) as f32 * (inner.right() - left);
    let scale = ui.c.scale();
    for (value, color, width) in [(0, p.text3, 1.0), (1, p.success, 2.0)] {
        let mut last: Option<(f32, f32)> = None;
        for f in &frames {
            let ms = if value == 0 { f.present_ms } else { f.display_ms };
            if ms <= 0.0 {
                continue;
            }
            let at = (x(f.qpc), y(ms.into()));
            match last {
                // Frames closer than a pixel and as high as the one before add nothing to see.
                Some(l) if (at.0 - l.0) * scale < 0.5 && (at.1 - l.1).abs() * scale < 0.5 => (),
                Some(l) => {
                    ui.c.line(l, at, color, width);
                    last = Some(at);
                }
                None => last = Some(at),
            }
        }
    }
    for f in &frames {
        if f.has(flag::SPIKE | flag::LFC_ENTRY) {
            ui.c.fill_circle(x(f.qpc), y(f.display_ms.into()), 3.0, p.danger);
        }
    }

    let mut mark = |ms: f64, color, text: &str| {
        if ms > 0.0 && ms <= top {
            dashes(ui, left, inner.right(), y(ms), color);
            let label = rect(left + 4.0, y(ms) - 17.0, inner.right() - left - 8.0, 16.0);
            let w = ui.c.text_width(text, Font::Small) + 6.0;
            ui.c.fill_rect(rect(label.right() - w, label.y, w, label.h), p.surface);
            ui.text(text, label, Font::Small, color, RIGHT);
        }
    };
    // Where the driver really starts to show frames twice, or else the display's lowest rate.
    let hz = live.game.as_ref().map_or(0, |g| g.hz);
    let split = live.gsync.as_ref().and_then(|g| g.tweaks[gsync::FRAME_DOUBLING]);
    let split = gsync::TWEAKS[gsync::FRAME_DOUBLING].effective(split);
    let on = gsync::doubling(hz.into(), c.set.vrr_min_hz.into(), split).on_fps;
    if on > 0.0 {
        mark(1000.0 / on, p.danger, &format!("LFC below {} FPS", gsync::fps_text(on)));
    } else {
        let min = c.set.vrr_min_hz.max(1);
        mark(1000.0 / f64::from(min), p.danger, &format!("LFC below {min} Hz"));
    }
    mark(1000.0 / 80.0, p.warning, "80 Hz");
}

/// A table's card with a stripe behind every other row. Returns the rows, the head first.
fn table(ui: &mut Ui, r: Rect) -> Vec<Rect> {
    let p = ui.colors();
    ui.c.fill_round(r, 8.0, p.surface);
    let rows: Vec<_> = (0..(r.h / ROW).round() as usize).map(|i| rect(r.x, r.y + i as f32 * ROW, r.w, ROW)).collect();
    for row in rows.iter().skip(2).step_by(2) {
        // The last row keeps the card's round corners.
        if row.bottom() < r.bottom() - 1.0 {
            ui.c.fill_rect(*row, p.surface2);
        } else {
            ui.c.fill_round(*row, 8.0, p.surface2);
            ui.c.fill_rect(Rect { h: 8.0, ..*row }, p.surface2);
        }
    }
    ui.c.fill_rect(rect(r.x, r.y + ROW - 1.0, r.w, 1.0), p.border);
    rows
}

fn risk_color(ui: &Ui, s: &Stats) -> Color {
    let p = ui.colors();
    match s.flicker_risk.filter(|_| s.display_intervals > 0) {
        Some(FlickerRisk::Low) => p.success,
        Some(FlickerRisk::Moderate) => p.warning,
        Some(FlickerRisk::High) => p.danger,
        None => p.text,
    }
}

fn stats_table(ui: &mut Ui, r: Rect, live: &Live) {
    let p = ui.colors();
    let m = &live.measured;
    let (recent, whole) = (m.recent.rows(&m.generated.0), m.whole.rows(&m.generated.1));
    let widest = recent.iter().map(|(name, _)| ui.c.text_width(name, Font::Body)).fold(0.0, f32::max);
    let label_w = (widest.ceil() + 2.0 * CELL).min(r.w * 0.44);
    let value_w = (r.w - label_w) / 2.0;
    let cells = |row: Rect| {
        [
            rect(row.x + CELL, row.y, label_w - CELL, row.h),
            rect(row.x + label_w, row.y, value_w - CELL, row.h),
            rect(row.x + label_w + value_w, row.y, value_w - CELL, row.h),
        ]
    };
    let rows = table(ui, r);
    let head = cells(rows[0]);
    ui.text("Metric", head[0], Font::Bold, p.text2, LEFT);
    ui.text("Last 10 s", head[1], Font::Bold, p.text2, RIGHT);
    ui.text_cut("Whole session", head[2], Font::Bold, p.text2, RIGHT);
    for (i, ((name, now), (_, all))) in recent.iter().zip(&whole).enumerate() {
        let cell = cells(rows[i + 1]);
        let risk = i + 1 == recent.len();
        ui.text_cut(name, cell[0], Font::Body, p.text2, LEFT);
        for (text, cell, stats) in [(now, cell[1], &m.recent), (all, cell[2], &m.whole)] {
            let color = if risk { risk_color(ui, stats) } else { p.text };
            ui.text_cut(text, cell, Font::Body, color, RIGHT);
        }
    }
}

fn latency_table(ui: &mut Ui, r: Rect, live: &Live, tracking: bool) {
    let p = ui.colors();
    let v = &live.latency;
    let [before, after] = &v.sides;
    let auto = v.phosphor.as_ref();
    const COST: &str = "Filter GPU cost";
    let names = Metric::ALL.iter().map(|m| m.name()).chain([COST]);
    let widest = names.map(|name| ui.c.text_width(name, Font::Body)).fold(0.0, f32::max);
    let label_w = (widest.ceil() + 2.0 * CELL).min(r.w * 0.4);
    let w = (r.w - label_w) / 4.0;
    let label = |row: Rect| rect(row.x + CELL, row.y, label_w - CELL, row.h);
    let cell = |row: Rect, i: usize| rect(row.x + label_w + w * i as f32, row.y, w - CELL, row.h);
    let rows = table(ui, r);

    let head = rows[0];
    ui.text_cut(
        if auto.is_some() { "Phosphor filter, ms" } else { "Comparison, ms" },
        label(head),
        Font::Bold,
        p.text2,
        LEFT,
    );
    let heads = if auto.is_some() { ["Now", "Off", "On", "Change"] } else { ["Now", "Before", "After", "Change"] };
    // The side that fills right now.
    let filling = auto.map(|p| usize::from(p.drawing)).or(v.recording.map(|r| r.0));
    for (i, name) in heads.into_iter().enumerate() {
        let active = filling.is_some_and(|side| side + 1 == i);
        let text = if active { format!("\u{25CF} {name}") } else { name.into() };
        ui.text_cut(&text, cell(head, i), Font::Bold, if active { p.accent_hi } else { p.text2 }, RIGHT);
    }
    ui.click(CHANGE_HEAD, cell(head, 3));
    ui.tip("With the filter or overlay on, minus without it.\nA plus means more delay. Under 1 ms is hard to feel.");

    let number = |ms: Option<f64>| ms.filter(|ms| *ms > 0.0).map_or(NONE.into(), |ms| format!("{ms:.1}"));
    for (i, metric) in Metric::ALL.into_iter().enumerate() {
        let row = rows[i + 1];
        ui.text_cut(metric.name(), label(row), Font::Body, p.text2, LEFT);
        let values = [v.live.value(metric), before.value(metric), after.value(metric)];
        let nothing = values.iter().all(|v| v.is_none_or(|ms| ms <= 0.0));
        let instead = match metric {
            Metric::Pc if nothing && live.measured.pid == 0 => "No game running",
            Metric::Pc if nothing && live.others.reflex.supported() == Some(false) => "Not in this game",
            Metric::Pc if nothing && live.others.reflex.supported().is_none() => "Checking…",
            _ if metric.needs_input_tracking() && !tracking => "Off",
            Metric::Pc if nothing => "Waiting for data",
            _ => "",
        };
        if instead.is_empty() {
            for (k, value) in values.into_iter().enumerate() {
                ui.text_cut(&number(value), cell(row, k), Font::Body, p.text, RIGHT);
            }
            let (a, b) = (values[1].unwrap_or(0.0), values[2].unwrap_or(0.0));
            let color = match latency::change_matters(a, b) {
                false => p.text,
                true if b > a => p.warning,
                true => p.success,
            };
            let change = latency::delta_text(values[1], values[2]);
            // The answer the user came for. The head says ms.
            ui.text_cut(change.trim_end_matches(" ms"), cell(row, 3), Font::Bold, color, RIGHT);
        } else {
            let across = rect(row.x + label_w, row.y, row.w - label_w - CELL, row.h);
            ui.text_cut(instead, across, Font::Body, p.text2, RIGHT);
        }
        ui.click(ROWS + i as Id, row);
        ui.tip(metric.tip());
    }
    if let Some(filter) = auto {
        // A cost, not a delay: set apart by a line.
        let row = rows[Metric::ALL.len() + 1];
        ui.c.fill_rect(Rect { h: 1.0, ..row }, p.border);
        ui.text_cut(COST, label(row), Font::Body, p.text2, LEFT);
        let cost = |ms: f64| if ms > 0.0 { format!("{ms:.2}") } else { NONE.into() };
        let now = if filter.drawing { filter.gpu_ms.into() } else { 0.0 };
        ui.text(&cost(now), cell(row, 0), Font::Body, p.text, RIGHT);
        ui.text(&cost(after.filter_gpu_ms), cell(row, 2), Font::Body, p.text, RIGHT);
        ui.click(ROWS + Metric::ALL.len() as Id, row);
        ui.tip(
            "GPU time of Phosphor's CRT pass on each frame, as Phosphor measures it.\nWhen the GPU is the limit, the \
             filter adds about this much to render lag.",
        );
    }
}

/// What to do next, or what is happening now.
fn hint(live: &Live) -> String {
    const POINT: &str = "Point at a row to see what it measures.";
    let v = &live.latency;
    let [before, after] = &v.sides;
    if live.paused {
        return "Monitoring is paused.".into();
    }
    if live.measured.pid == 0 {
        return format!("Waiting for a game. {POINT}");
    }
    let mut text = match (&v.phosphor, v.recording) {
        (Some(p), _) => format!(
            "Phosphor{}{} found. In the game, play a few seconds with the filter off and on (Ctrl+F10).",
            if p.version.is_empty() { "" } else { " " },
            p.version
        ),
        (None, Some((side, left))) => {
            let name = ["Before", "After"][side];
            if v.waiting {
                format!("{name} starts recording when the game is in front. Switch to the game now.")
            } else {
                format!("Recording {}: {left} s left. Keep playing; move the mouse for input lag.", name.to_lowercase())
            }
        }
        (None, None) => match (before.frames, after.frames) {
            (0, 0) => {
                "To see the delay an overlay or filter adds:\n1. With it off, press Record before.\n2. Turn it on, \
                       then press Record after.\nEach records 10 s of play. Keep the same scene and frame cap."
                    .into()
            }
            (_, 0) => "Before is recorded. Turn the overlay or filter on, then press Record after.".into(),
            (0, _) => "After is recorded. Turn the overlay or filter off, then press Record before.".into(),
            _ => "Both are recorded. Change shows what the overlay or filter added.".into(),
        },
    };
    if let Some(note) = latency::fairness_note(before, after) {
        text += "\n\n";
        text += &note;
    }
    if text.len() < 90 {
        text = format!("{text} {POINT}");
    }
    text
}

fn presentation(ui: &mut Ui, f: &mut Form, live: &Live) {
    let p = ui.colors();
    let none = crate::game::Game::default();
    let game = live.game.as_deref().unwrap_or(&none);
    let info = game.info();
    let color = match game.grade() {
        Some(presentation::Grade::Best) => p.success,
        Some(presentation::Grade::Good) => p.text,
        Some(_) => p.warning,
        None => p.text2,
    };
    let heading = f.row(ROW);
    ui.text_cut(&info.heading(), heading, Font::Bold, color, LEFT);
    f.note(ui, &info.summary());
    let or = |text: &str| if text.is_empty() { "Unavailable".to_owned() } else { text.to_owned() };
    let mpo = match game.mpo {
        Some(true) => "Active",
        Some(false) => "Inactive",
        None => "Unavailable",
    };
    let collector = match game.trace {
        State::Running => "ETW running".into(),
        State::Starting => "ETW starting".into(),
        State::Denied => "Access denied: run as administrator".into(),
        State::Failed => format!("ETW error {}", game.trace_error),
        State::Missing => "FlatlineTrace.dll is missing".into(),
        State::Stopped => "Stopped".into(),
    };
    let rows = [
        ("Model", or(&presentation::model_display(&game.model, game.exclusive()))),
        ("Runtime", or(&game.runtime)),
        ("MPO", mpo.into()),
        ("MPO policy", presentation::mpo_policy_text(game.mpo_off, game.mpo == Some(true))),
        ("Collector", collector),
    ];
    let w = rows.iter().map(|(name, _)| ui.c.text_width(name, Font::Body)).fold(0.0, f32::max).ceil() + 16.0;
    let all = f.row(ROW * rows.len() as f32);
    for (i, (name, value)) in rows.iter().enumerate() {
        let mut row = rect(all.x, all.y + i as f32 * ROW, all.w, ROW);
        ui.text(name, row.take_left(w), Font::Body, p.text2, LEFT);
        ui.text_cut(value, row, Font::Body, p.text, LEFT);
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn says_what_to_do_next() {
        let mut live = crate::demo::live();
        assert!(status(&live).starts_with("Measuring SampleRacer.exe"));
        assert!(hint(&live).starts_with("Both are recorded."));
        live.latency.sides[1] = Default::default();
        assert!(hint(&live).starts_with("Before is recorded."));
        live.latency.recording = Some((1, 7));
        assert!(hint(&live).starts_with("Recording after: 7 s left."));
        live.latency.waiting = true;
        assert!(hint(&live).starts_with("After starts recording when"));
        live.paused = true;
        assert_eq!(status(&live), "Monitoring is paused. Press Resume on the Overview tab.");
        live.paused = false;
        live.measured = Default::default();
        assert_eq!(status(&live), "Waiting for a game. Bring the game to the front.");
    }
}
