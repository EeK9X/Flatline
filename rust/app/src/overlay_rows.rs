//! What the overlay says: its groups and rows as texts and colors, before anything is placed or drawn.

use crate::game::{Game, RenderFrom, Size, WindowMode};
use crate::limiter::Tone;
use crate::live::Live;
use crate::pacer::{State, Status, api};
use crate::power::Level;
use crate::session::LatencyView;
use crate::shared::Config;
use flatline_core::frame_gen::Rates;
use flatline_core::frames::{FlickerRisk, Frame, Stats};
use flatline_core::latency::{Accumulator, Metric, Sample, ms_text};
use flatline_core::osd::{self, Design, Group, Item};
use flatline_core::presentation::{Grade, grade_name, graphics_api};
use flatline_core::rules::CapMode;
use std::sync::{Arc, OnceLock};

/// Colors are 0xRRGGBB.
pub const TEXT: u32 = 0xF5F7FA;
pub const LABEL: u32 = 0xC8CED7;
pub const TITLE: u32 = 0xA7B0BE;
pub const NOTICE: u32 = 0x6EB4FF;
pub const WARNING: u32 = 0xF5C242;
pub const DANGER: u32 = 0xEF6363;
const GOOD: u32 = 0x47C978;
const UNKNOWN: u32 = 0xA6AEBB;

pub const NONE: &str = "—";
/// A message is never cut.
const NOTICE_LINES: usize = 16;

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum Kind {
    Item(Item),
    /// Rows that are no items of their own: shown with the one before them.
    Mode,
    Refresh,
    Quality,
    Preset,
    /// Why there are no readings.
    Error,
    /// A line without a label.
    Line,
    Graph,
}

#[derive(Clone, Debug, PartialEq)]
pub struct Row {
    pub kind: Kind,
    pub label: &'static str,
    pub value: String,
    pub color: u32,
    /// Compact rows: the second value's color, when it is another one.
    pub color2: Option<u32>,
    /// Lines a long value may take before it ends in "…".
    pub lines: usize,
    /// Compact rows: the two rows joined here, drawn apart where the pair doesn't fit.
    pub parts: Vec<Row>,
}

impl Row {
    fn new(kind: Kind, label: &'static str, value: impl Into<String>) -> Self {
        Self { kind, label, value: value.into(), color: TEXT, color2: None, lines: 2, parts: Vec::new() }
    }

    fn line(text: impl Into<String>, color: u32) -> Self {
        Self { color, ..Self::new(Kind::Line, "", text) }
    }

    pub fn is(&self, item: Item) -> bool {
        self.kind == Kind::Item(item)
    }

    /// It has a label and a value.
    pub fn is_reading(&self) -> bool {
        !matches!(self.kind, Kind::Line | Kind::Graph)
    }
}

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum Place {
    Status,
    Time,
    Game,
    Gpu,
    Cpu,
    Frames,
}

impl Place {
    pub const fn group(self) -> Group {
        match self {
            Place::Status | Place::Time => Group::Status,
            Place::Game => Group::Game,
            Place::Gpu => Group::Gpu,
            Place::Cpu => Group::Cpu,
            Place::Frames => Group::Frames,
        }
    }
}

/// Never without rows.
#[derive(Clone, Debug, PartialEq)]
pub struct Block {
    pub place: Place,
    /// Empty: none.
    pub title: String,
    pub rows: Vec<Row>,
}

/// What comes from this PC rather than from the game.
#[derive(Clone, Copy, Debug, Default)]
pub struct Here<'a> {
    /// The time of day, as Windows writes it.
    pub clock: &'a str,
    /// The processor's full name.
    pub cpu: &'a str,
    /// `appkit::sys::ticks`
    pub now: u64,
}

pub fn two_columns(config: &Config) -> bool {
    let set = &config.set;
    let shows = |group: Group| set.items & group.mask() != 0;
    set.design == Design::Classic && set.style().two_columns && shows(Group::Gpu) && shows(Group::Cpu)
}

/// The frames shown are those of the game shown.
fn measured(live: &Live) -> bool {
    let m = &live.measured;
    m.pid != 0 && m.recent.frames > 0 && live.game.as_ref().is_none_or(|g| g.pid == m.pid)
}

fn size_text(size: Size) -> String {
    format!("{}×{}", size.0, size.1)
}

/// "BEST" -> "Best": values are in sentence case, labels in capitals.
fn sentence_case(text: &str) -> String {
    let (first, rest) = text.split_at(text.len().min(1));
    first.to_ascii_uppercase() + &rest.to_ascii_lowercase()
}

fn unit<T: std::fmt::Display>(value: Option<T>, unit: &str) -> Option<String> {
    value.map(|v| format!("{v}{unit}"))
}

/// One group being filled with the items the user shows.
struct Filling {
    items: osd::Mask,
    block: Block,
}

impl Filling {
    fn new(items: osd::Mask, place: Place, title: impl Into<String>) -> Self {
        Self { items, block: Block { place, title: title.into(), rows: Vec::new() } }
    }

    fn colored(&mut self, item: Item, value: Option<String>, color: u32) -> bool {
        let shown = item.shown_in(self.items);
        if shown {
            let value = value.unwrap_or_else(|| NONE.into());
            self.block.rows.push(Row { color, ..Row::new(Kind::Item(item), item.label(), value) });
        }
        shown
    }

    fn add(&mut self, item: Item, value: Option<String>) -> bool {
        self.colored(item, value, TEXT)
    }

    /// A row that goes with the item before it.
    fn with(&mut self, kind: Kind, label: &'static str, value: impl Into<String>) {
        self.block.rows.push(Row::new(kind, label, value));
    }
}

fn status(live: &Live, config: &Config, here: &Here) -> Filling {
    let (set, power) = (&config.set, &live.power);
    let mut f = Filling::new(set.items, Place::Status, "");
    let rows = &mut f.block.rows;
    if !live.notice.is_empty() {
        rows.push(Row { lines: NOTICE_LINES, ..Row::line(live.notice.as_str(), NOTICE) });
    }
    // About the hardware, so whatever items are on.
    let watts = power.watts.max(0);
    if let Some(left) = power.closing {
        rows.push(Row::line(format!("⚠ GPU power {watts}\u{a0}W, closing game in {left}\u{a0}s"), DANGER));
    }
    if set.power.overlay_alert && power.alert {
        rows.push(Row::line(format!("⚠ GPU power high: {watts}\u{a0}W"), DANGER));
    }
    if power.capped {
        rows.push(Row::line(format!("⚠ FPS capped to {} (GPU power)", set.power.cap_fps), WARNING));
    } else if power.cannot_cap {
        rows.push(Row::line("⚠ This game's cap can't be lowered (GPU power)", WARNING));
    }
    if Item::Warnings.shown_in(set.items) {
        let mut warn = |text: &str| rows.push(Row::line(format!("⚠ {text}"), WARNING));
        if let Some(game) = &live.game {
            let pixels = |s: Size| i64::from(s.0) * i64::from(s.1);
            if pixels(game.display) < pixels(game.desktop) {
                warn("Lower display mode");
            }
            if game.mismatch {
                warn("Window size mismatch");
            }
        }
        let (text, until) = live.limiter.anti_cheat_notice;
        if here.now < until {
            warn(text);
        }
        let others = &live.limiter.conflicts.short;
        if !others.is_empty() && here.now < live.others.notice_until {
            warn(&format!("{others} running"));
        }
    }
    f
}

fn game(live: &Live, items: osd::Mask) -> Filling {
    let mut f = Filling::new(items, Place::Game, "GAME");
    let game = live.game.as_deref();
    let text = |value: Option<String>| value.unwrap_or_else(|| NONE.into());
    if f.add(Item::Game, game.map(|g| g.exe.clone())) {
        f.with(Kind::Mode, "MODE", game.map_or(NONE, |g| g.mode.name()));
    }
    if f.add(Item::Display, game.map(|g| size_text(g.display))) {
        f.with(Kind::Refresh, "REFRESH", text(game.map(|g| format!("{} Hz", g.hz))));
    }
    f.add(Item::Client, game.map(|g| size_text(g.client)));
    f.add(Item::Present, game.and_then(|g| g.present).map(size_text));
    let from = match game.map(|g| g.render_from) {
        Some(RenderFrom::Scale) => " (derived)",
        Some(RenderFrom::Native) => " native",
        _ => "",
    };
    f.add(Item::Render, game.and_then(|g| g.render).map(|size| size_text(size) + from));
    f.add(Item::Output, game.and_then(|g| g.output).map(size_text));
    let upscaler = game.filter(|g| !g.upscaler.is_empty()).map(|g| {
        let extra = if g.upscaler_extra.is_empty() { "" } else { " · " };
        format!("{}{extra}{}", g.upscaler, g.upscaler_extra)
    });
    if f.add(Item::Upscaler, upscaler)
        && let Some(g) = game
    {
        for (kind, label, value) in [(Kind::Quality, "QUALITY", &g.quality), (Kind::Preset, "PRESET", &g.preset)] {
            if !value.is_empty() {
                f.with(kind, label, value.as_str());
            }
        }
    }
    f
}

fn hardware_title(config: &Config, kind: &str, model: &str, two_columns: bool) -> String {
    let tiles = config.set.design == Design::Tiles;
    config.set.hw_title.text(kind, model, two_columns || tiles, tiles || !two_columns)
}

fn gpu(live: &Live, config: &Config, two_columns: bool) -> Filling {
    let v = &live.sensors;
    let items = config.set.items;
    let title = hardware_title(config, "GPU", &osd::short_gpu_name(&v.gpu_name), two_columns);
    let mut f = Filling::new(items, Place::Gpu, title);
    if let Some(error) = v.gpu_error {
        if items & Group::Gpu.mask() != 0 {
            f.with(Kind::Error, Item::GpuUsage.label(), error);
        }
        return f;
    }
    f.add(Item::GpuUsage, unit(v.gpu_load_pct, "%"));
    f.add(Item::GpuTemp, unit(v.gpu_temp_c, " °C"));
    f.add(Item::GpuClock, unit(v.gpu_clock_mhz, " MHz"));
    f.add(Item::GpuFan, unit(v.fan_rpm, " RPM").or_else(|| unit(v.fan_pct, "%")));
    f.add(Item::Vram, v.vram_used_mb.map(|mb| format!("{:.1} GB", mb / 1024.0)));
    f.add(Item::MemClock, unit(v.memory_clock_mhz, " MHz"));
    let color = match live.power.level {
        Level::Normal => TEXT,
        Level::Yellow => WARNING,
        Level::Red => DANGER,
    };
    f.colored(Item::GpuPower, v.power_w.map(|w| format!("{w:.0} W")), color);
    f.add(Item::GpuVoltage, v.voltage_mv.map(|mv| format!("{mv:.0} mV")));
    f
}

fn cpu(live: &Live, config: &Config, two_columns: bool, name: &str) -> Filling {
    let v = &live.sensors;
    let title = hardware_title(config, "CPU", &osd::short_cpu_name(name), two_columns);
    let mut f = Filling::new(config.set.items, Place::Cpu, title);
    f.add(Item::CpuUsage, unit(v.cpu_load_pct, "%"));
    f.add(Item::CpuMaxCore, unit(v.cpu_busiest_core_pct, "%"));
    f.add(Item::CpuClock, v.cpu_clock_mhz.map(|mhz| format!("{:.2} GHz", f64::from(mhz) / 1000.0)));
    let gb = |gb: f64| format!("{gb:.1} GB");
    f.add(Item::Ram, v.ram_used_gb.map(gb));
    f.add(Item::GameRam, live.game_ram_gb.map(gb));
    f.add(Item::CpuTemp, unit(v.cpu_temp_c, " °C"));
    f
}

fn latency(f: &mut Filling, live: &Live, picked: u32, measured: bool) {
    let mut add = |metric: Metric| {
        let value = live.latency.live.value(metric).filter(|_| measured);
        if f.add(Item::Latency, Some(ms_text(value)))
            && let Some(row) = f.block.rows.last_mut()
        {
            row.label = metric.osd_label();
        }
    };
    if picked == 0 {
        match live.latency_choice.filter(|_| measured) {
            Some(metric) => add(metric),
            None => _ = f.add(Item::Latency, None),
        }
        return;
    }
    let no_reflex = live.others.pid != 0 && live.others.reflex.supported() == Some(false);
    for metric in Metric::ALL {
        if picked & (1 << metric as u32) != 0 && !(metric == Metric::Pc && no_reflex) {
            add(metric);
        }
    }
}

/// Exact, from Flatline's limiter in the game; None without it.
fn game_api(live: &Live) -> Option<String> {
    let (game, inside) = (live.game.as_ref()?, &live.limiter.live);
    let seen = inside.pid == game.pid && inside.state == State::Running && inside.present_api != 0;
    let name = if seen { graphics_api::<&str>(&[], &game.runtime, inside.present_api, "") } else { game.api.clone() };
    (!name.is_empty()).then_some(name)
}

fn frames(live: &Live, config: &Config) -> Filling {
    let (set, m) = (&config.set, &live.measured);
    let mut f = Filling::new(set.items, Place::Frames, "FRAMES");
    let measured = measured(live);
    let fast = (measured && m.fast.present_intervals > 0).then_some(&m.fast);
    f.add(Item::Fps, fast.map(|s| format!("{:.0}", s.avg_fps)));
    // Gray while no frames are generated; a dash while the game gives no way to tell them apart.
    let rates = m.rates.filter(|_| measured);
    if live.others.no_frame_gen {
        f.items &= !Item::RealFps.bit();
    }
    let color = if rates.is_some_and(|r| r.generating()) { TEXT } else { LABEL };
    f.colored(Item::RealFps, rates.map(|r| format!("{:.0}", r.real_fps)), color);
    if f.colored(Item::RealFps, rates.map(|r| r.generated_text()), color)
        && let Some(row) = f.block.rows.last_mut()
    {
        row.label = "GENERATED";
    }
    let recent = measured.then_some(&m.recent);
    f.add(Item::Low1, recent.filter(|s| s.low1_fps > 0.0).map(|s| format!("{:.0}", s.low1_fps)));
    f.add(Item::FrameTime, fast.map(|s| format!("{:.1} ms", s.avg_ms)));
    latency(&mut f, live, set.latency_rows, measured);
    f.add(Item::Api, game_api(live));
    let path = live.game.as_ref().map(|g| g.grade());
    let color = match path {
        None => TEXT,
        Some(None) => UNKNOWN,
        Some(Some(Grade::Best)) => GOOD,
        Some(Some(Grade::Good)) => WARNING,
        Some(Some(Grade::Poor)) => DANGER,
    };
    f.colored(Item::Path, path.map(|grade| sentence_case(grade_name(grade))), color);
    let cap = live.limiter.overlay_line(config);
    let color = match live.limiter.tone(config) {
        _ if cap.is_empty() => LABEL,
        Tone::Neutral => LABEL,
        Tone::Good => GOOD,
        Tone::Busy => WARNING,
        Tone::Bad => DANGER,
    };
    f.colored(Item::Cap, Some(if cap.is_empty() { "Off".into() } else { cap }), color);
    f.add(Item::Flatness, recent.filter(|s| s.rated > 0).map(|s| format!("{:.0}%", s.flatness_pct)));
    let risk = recent.filter(|s| s.display_intervals > 0).and_then(|s| s.flicker_risk);
    let color = match risk {
        None => TEXT,
        Some(FlickerRisk::Low) => GOOD,
        Some(FlickerRisk::Moderate) => WARNING,
        Some(FlickerRisk::High) => DANGER,
    };
    f.colored(Item::Flicker, risk.map(|r| sentence_case(r.name())), color);
    if Item::Graph.shown_in(set.items) {
        f.with(Kind::Graph, "", "");
    }
    f
}

/// The groups with the rows the user shows, in the user's order.
pub fn build(live: &Live, config: &Config, here: &Here) -> Vec<Block> {
    let set = &config.set;
    let two = two_columns(config);
    let mut time = Filling::new(set.items, Place::Time, "");
    time.add(Item::Clock, Some(here.clock.into()));
    let mut blocks: Vec<Block> = [
        status(live, config, here),
        time,
        game(live, set.items),
        gpu(live, config, two),
        cpu(live, config, two, here.cpu),
        frames(live, config),
    ]
    .into_iter()
    .map(|f| f.block)
    .filter(|b| !b.rows.is_empty())
    .collect();
    // A tile holds one reading.
    if set.design == Design::Classic && if two { set.compact_two } else { set.compact_one } {
        blocks.iter_mut().for_each(compact);
    }
    let rank = |place: Place| set.order.iter().position(|g| *g == place.group());
    blocks.sort_by_key(|b| rank(b.place));
    // A lone group needs no title.
    if blocks.iter().filter(|b| !b.title.is_empty()).count() == 1 {
        blocks.iter_mut().for_each(|b| b.title.clear());
    }
    blocks
}

/// A message alone: the overlay is off, or no game is in front.
pub fn notice_only(text: &str) -> Vec<Block> {
    let row = Row { lines: NOTICE_LINES, ..Row::line(text, NOTICE) };
    vec![Block { place: Place::Status, title: String::new(), rows: vec![row] }]
}

#[derive(Clone, Copy)]
enum Join {
    /// "87% · 61 °C"
    Dot,
    /// "3840×2160 @ 144 Hz"
    At,
    /// The same, or one size when both are the same.
    Size,
    /// "2560×1440 → 3840×2160"
    Arrow,
}

/// Compact rows: pairs that fit on one line share it.
fn compact(block: &mut Block) {
    const fn item(i: Item) -> Kind {
        Kind::Item(i)
    }
    const PAIRS: [(Kind, Kind, &str, Join); 9] = [
        (item(Item::Game), Kind::Mode, "PROCESS", Join::Dot),
        (item(Item::Display), Kind::Refresh, "DISPLAY", Join::At),
        (item(Item::Client), item(Item::Present), "WINDOW · PRESENT", Join::Size),
        (item(Item::Render), item(Item::Output), "RENDER", Join::Arrow),
        (Kind::Quality, Kind::Preset, "QUALITY · PRESET", Join::Dot),
        (item(Item::GpuUsage), item(Item::GpuTemp), "USAGE · TEMP", Join::Dot),
        (item(Item::Vram), item(Item::MemClock), "VRAM · MEM CLOCK", Join::Dot),
        (item(Item::GpuPower), item(Item::GpuVoltage), "POWER · VOLTAGE", Join::Dot),
        (item(Item::CpuUsage), item(Item::CpuMaxCore), "USAGE · MAX CORE", Join::Dot),
    ];
    let rows = &mut block.rows;
    for (first, second, label, join) in PAIRS {
        let find = |kind| rows.iter().position(|r| r.kind == kind);
        let (Some(at), Some(other)) = (find(first), find(second)) else { continue };
        // "Quality · SR K · RR E" would hide where the quality ends.
        if second == Kind::Preset && rows[other].value.contains(" · ") {
            continue;
        }
        let parts = vec![rows[at].clone(), rows[other].clone()];
        let (a, b) = (&parts[0].value, &parts[1].value);
        let (label, value) = match join {
            Join::Dot if b == NONE => (label, a.clone()),
            Join::Size if a == b => (label, a.clone()),
            Join::Dot | Join::Size => (label, format!("{a} · {b}")),
            Join::At => (label, format!("{a} @ {b}")),
            Join::Arrow if a == NONE => (Item::Output.label(), b.clone()),
            Join::Arrow => (label, format!("{a} → {b}")),
        };
        let color2 = Some(parts[1].color).filter(|c| *c != parts[0].color);
        rows[at] = Row { label, value, color2, lines: 2, parts, ..rows[at].clone() };
        rows.remove(other);
    }
}

/// The graph's dashed line: the cap's frame time, or about the median without one.
pub fn graph_target_ms(live: &Live, config: &Config) -> f64 {
    let (view, m) = (&live.limiter, &live.measured);
    let held = match view.live_cap_now(config) {
        _ if view.pid == 0 || view.pid != m.pid => 0,
        cap if cap > 0 => cap,
        _ if view.mode(config) == CapMode::Off || view.using_live(config) => 0,
        _ if view.using_game(config) => view.desired(config),
        _ => view.profile.as_ref().map_or(0, |p| p.cap),
    };
    osd::graph_top_ms(held, m.recent.p50_ms) / 2.0
}

// ---- texts ----

/// Splits a text into lines no wider than `room`: first after " · ", then at a space, then anywhere. More than `most`
/// lines: the last one ends in "…".
pub fn wrap(text: &str, room: i32, most: usize, width: &dyn Fn(&str) -> i32) -> Vec<String> {
    let mut lines: Vec<String> = Vec::new();
    let mut rest = text;
    while width(rest) > room {
        // The most letters that fit, at least one.
        let ends: Vec<usize> = rest.char_indices().map(|(at, _)| at).skip(1).collect();
        let fit = ends.partition_point(|end| width(&rest[..*end]) <= room).max(1) - 1;
        let Some(&fit) = ends.get(fit) else { break };
        let next = rest[fit..].chars().next().map_or(0, char::len_utf8);
        let head = &rest[..fit + next];
        let cut = match (head.rfind(" · ").filter(|at| *at > 0), head.rfind(' ').filter(|at| *at > 0)) {
            (Some(at), _) => (at, " · ".len()),
            // The line ends right before or after the dot: it goes too.
            (_, Some(at)) if rest[at..].starts_with(" · ") => (at, " · ".len()),
            (_, Some(at)) if head[..at].ends_with(" ·") && at > " ·".len() => (at - " ·".len(), " · ".len()),
            (_, Some(at)) => (at, 1),
            _ => (fit, 0),
        };
        lines.push(rest[..cut.0].into());
        rest = &rest[cut.0 + cut.1..];
    }
    if !rest.is_empty() || lines.is_empty() {
        lines.push(rest.into());
    }
    if lines.len() > most {
        lines.truncate(most.max(1));
        if let Some(last) = lines.last_mut() {
            while !last.is_empty() && width(&format!("{last}…")) > room {
                last.pop();
            }
            last.truncate(last.trim_end_matches([' ', '·']).len());
            last.push('…');
        }
    }
    lines
}

/// Part of a value. Units and separators are drawn smaller and muted.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub struct Run<'a> {
    pub text: &'a str,
    pub part: Part,
}

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum Part {
    /// The first value, or the second one of a compact row.
    Value,
    Second,
    Unit,
    /// Right behind its number.
    TightUnit,
    /// The " · " between two values.
    Separator,
}

/// "87% · 61 °C": the numbers, their units and what is between them.
pub fn runs(value: &str) -> Vec<Run<'_>> {
    const SEPARATORS: [&str; 3] = [" · ", " @ ", " → "];
    let mut out = Vec::new();
    let mut rest = value;
    let mut part = Part::Value;
    loop {
        let next = SEPARATORS.iter().filter_map(|s| Some((rest.find(s)?, s.len()))).min();
        let (number, unit, unit_part) = split_unit(&rest[..next.map_or(rest.len(), |(at, _)| at)]);
        out.push(Run { text: number, part });
        if !unit.is_empty() {
            out.push(Run { text: unit, part: unit_part });
        }
        let Some((at, len)) = next else { return out };
        out.push(Run { text: rest[at..at + len].trim(), part: Part::Separator });
        rest = &rest[at + len..];
        part = Part::Second;
    }
}

/// "2805 MHz" -> "2805" and "MHz".
fn split_unit(value: &str) -> (&str, &str, Part) {
    const UNITS: [&str; 9] = ["ms", "MHz", "GHz", "°C", "W", "mV", "GB", "Hz", "RPM"];
    let number = |text: &str| text.ends_with(|c: char| c.is_ascii_digit());
    if let Some(n) = value.strip_suffix('%').filter(|n| number(n)) {
        return (n, "%", Part::TightUnit);
    }
    match value.rsplit_once(' ') {
        Some((n, unit)) if number(n) && UNITS.contains(&unit) => (n, unit, Part::Unit),
        _ => (value, "", Part::Unit),
    }
}

// ---- samples ----

/// For the preview on the Overlay tab: the same, with a made-up game and frames where nothing is measured. The
/// sensors are read then too, so they never need any.
pub fn with_samples(live: &Live) -> Live {
    let mut out = live.clone();
    let m = &mut out.measured;
    let pid = live.game.as_ref().map_or(m.pid.max(1), |g| g.pid);
    if out.game.is_none() {
        out.game = Some(Arc::new(sample_game(pid)));
        if out.limiter.exe.is_empty() {
            out.limiter.live = Status { pid, state: State::Running, present_api: api::D3D12, ..Status::default() };
        }
        out.game_ram_gb = out.game_ram_gb.or(Some(8.4));
    }
    if m.pid != pid || m.recent.frames == 0 {
        let stats = Stats {
            frames: 1380,
            present_intervals: 1379,
            avg_fps: 138.0,
            avg_ms: 7.2,
            p50_ms: 7.25,
            low1_fps: 131.0,
            rated: 1379,
            flatness_pct: 97.0,
            display_intervals: 1379,
            flicker_risk: Some(FlickerRisk::Low),
            ..Stats::default()
        };
        m.pid = pid;
        m.fast = stats;
        m.recent = stats;
        m.rates = Some(Rates { real_fps: 69.0, shown_fps: 138.0 });
        (m.graph, m.frequency) = (sample_frames(), SAMPLE_FREQUENCY);
        out.latency = sample_latency();
        out.latency_choice = Some(Metric::Input);
    }
    out
}

fn sample_game(pid: u32) -> Game {
    Game {
        pid,
        exe: "Game.exe".into(),
        display: (3840, 2160),
        desktop: (3840, 2160),
        client: (3840, 2160),
        hz: 144,
        max_hz: 144,
        mode: WindowMode::Borderless,
        present: Some((3840, 2160)),
        render: Some((2560, 1440)),
        render_from: RenderFrom::Game,
        output: Some((3840, 2160)),
        upscaler: "DLSS 310.4.0".into(),
        upscaler_extra: "FG".into(),
        quality: "Quality".into(),
        preset: "K".into(),
        runtime: "DXGI".into(),
        model: "Hardware: Independent Flip".into(),
        ..Game::default()
    }
}

const SAMPLE_FREQUENCY: u64 = 10_000_000;

/// Twenty seconds, with one long frame. Made once, so the preview has nothing to draw again.
fn sample_frames() -> Arc<Vec<Frame>> {
    static FRAMES: OnceLock<Arc<Vec<Frame>>> = OnceLock::new();
    let make = || {
        let mut qpc = SAMPLE_FREQUENCY;
        let frame = |i: i32| {
            let ms = match i {
                2300 => 13.5,
                2600 => 9.8,
                _ => 7.25 + ((i * 37 % 11) - 5) as f32 * 0.06,
            };
            qpc += (ms * 10_000.0) as u64;
            Frame { qpc, swap_chain: 1, present_ms: ms, display_ms: ms, until_displayed_ms: 1.0, flags: 0 }
        };
        Arc::new((0..2900).map(frame).collect())
    };
    FRAMES.get_or_init(make).clone()
}

fn sample_latency() -> LatencyView {
    let mut sample = Sample::default();
    sample.frame_ms = 7.25;
    for (metric, ms) in Metric::ALL.into_iter().zip([19.8, 22.6, 24.1, 14.8, 2.2]) {
        sample.set(metric, ms);
    }
    let mut all = Accumulator::default();
    (0..30).for_each(|_| all.add(&sample));
    LatencyView { live: all.summary(), ..LatencyView::default() }
}

#[cfg(test)]
pub mod tests {
    use super::*;
    use crate::limiter::View;
    use crate::power::PowerView;
    use crate::sensors::Values;
    use flatline_core::osd::Preset;

    /// A full game with every reading there.
    pub fn sample() -> Live {
        let mut live = with_samples(&Live::default());
        live.in_front = true;
        live.sensors = Values {
            gpu_name: "NVIDIA GeForce RTX 4090".into(),
            gpu_load_pct: Some(87),
            gpu_temp_c: Some(61),
            gpu_clock_mhz: Some(2715),
            memory_clock_mhz: Some(10501),
            fan_pct: Some(42),
            vram_used_mb: Some(11.9 * 1024.0),
            power_w: Some(318.0),
            voltage_mv: Some(1000.0),
            cpu_load_pct: Some(23),
            cpu_busiest_core_pct: Some(71),
            cpu_clock_mhz: Some(5250),
            cpu_temp_c: Some(48),
            ram_used_gb: Some(15.7),
            tick: 1,
            ..Values::default()
        };
        live
    }

    pub const HERE: Here = Here { clock: "20:15", cpu: "AMD Ryzen 7 9800X3D 8-Core Processor", now: 1000 };

    pub fn config(preset: Preset) -> Config {
        let mut c = Config::default();
        c.set.items = preset.mask();
        c
    }

    fn texts(blocks: &[Block]) -> Vec<String> {
        let mut out = Vec::new();
        for b in blocks {
            if !b.title.is_empty() {
                out.push(format!("[{}]", b.title));
            }
            out.extend(b.rows.iter().map(|r| match r.kind {
                Kind::Graph => "graph".into(),
                Kind::Line => r.value.clone(),
                _ => format!("{}: {}", r.label, r.value),
            }));
        }
        out
    }

    #[test]
    fn each_preset_shows_its_rows() {
        let live = sample();
        assert_eq!(texts(&build(&live, &config(Preset::FpsOnly), &HERE)), ["FPS: 138"]);
        let standard = ["FPS: 138", "1% LOW: 131", "FRAME TIME: 7.2 ms", "graph"];
        assert_eq!(texts(&build(&live, &config(Preset::Standard), &HERE)), standard);
        let detailed = [
            "TIME: 20:15",
            "[GPU]",
            "USAGE: 87%",
            "TEMP: 61 °C",
            "CLOCK: 2715 MHz",
            "VRAM: 11.9 GB",
            "[CPU]",
            "USAGE: 23%",
            "MAX CORE: 71%",
            "CLOCK: 5.25 GHz",
            "RAM: 15.7 GB",
            "[FRAMES]",
            "FPS: 138",
            "1% LOW: 131",
            "FRAME TIME: 7.2 ms",
            "INPUT LAG: 22.6 ms",
            "graph",
        ];
        assert_eq!(texts(&build(&live, &config(Preset::Detailed), &HERE)), detailed);
    }

    #[test]
    fn two_columns_name_the_parts_and_join_rows() {
        let mut c = config(Preset::Custom);
        c.set.items = osd::ALL_ITEMS;
        c.set.style_mut().two_columns = true;
        let shown = texts(&build(&sample(), &c, &HERE));
        for row in [
            "[RTX 4090]",
            "[R7 9800X3D]",
            "PROCESS: Game.exe · Borderless",
            "DISPLAY: 3840×2160 @ 144 Hz",
            "WINDOW · PRESENT: 3840×2160",
            "RENDER: 2560×1440 → 3840×2160",
            "UPSCALER: DLSS 310.4.0 · FG",
            "QUALITY · PRESET: Quality · K",
            "USAGE · TEMP: 87% · 61 °C",
            "VRAM · MEM CLOCK: 11.9 GB · 10501 MHz",
            "POWER · VOLTAGE: 318 W · 1000 mV",
            "USAGE · MAX CORE: 23% · 71%",
            "GAME RAM: 8.4 GB",
            "REAL FPS: 69",
            "GENERATED: +69 (2x)",
            "API: DX12",
            "PATH: Best",
            "CAP: Off",
            "FLAT: 97%",
            "FLICKER: Low",
        ] {
            assert!(shown.iter().any(|t| t == row), "{row} in {shown:?}");
        }
    }

    #[test]
    fn presets_of_several_parts_keep_their_row() {
        let mut live = sample();
        let game = Arc::make_mut(live.game.as_mut().unwrap());
        game.preset = "SR\u{a0}K · RR\u{a0}E".into();
        game.render = None;
        let mut c = config(Preset::Custom);
        c.set.items = Group::Game.mask();
        c.set.compact_one = true;
        let shown = texts(&build(&live, &c, &HERE));
        assert!(shown.contains(&"QUALITY: Quality".into()) && shown.contains(&"PRESET: SR\u{a0}K · RR\u{a0}E".into()));
        // No render size: only the output.
        assert!(shown.contains(&"OUTPUT: 3840×2160".into()));
    }

    #[test]
    fn nothing_measured_is_a_dash() {
        let mut c = config(Preset::Custom);
        c.set.items = osd::ALL_ITEMS;
        for two in [false, true] {
            c.set.style_mut().two_columns = two;
            for row in build(&Live::default(), &c, &HERE).iter().flat_map(|b| &b.rows) {
                let known = row.is(Item::Clock) || row.is(Item::Cap) || row.kind == Kind::Graph;
                assert!(known || row.value.starts_with(NONE), "{row:?}");
            }
        }
        let live =
            Live { sensors: Values { gpu_error: Some("no card"), tick: 1, ..Values::default() }, ..Live::default() };
        assert!(texts(&build(&live, &c, &HERE)).contains(&"USAGE: no card".into()));
    }

    #[test]
    fn frames_of_another_game_do_not_show() {
        let mut live = sample();
        live.measured.pid += 1;
        assert_eq!(texts(&build(&live, &config(Preset::FpsOnly), &HERE)), ["FPS: —"]);
    }

    #[test]
    fn notices_and_warnings_come_with_their_colors() {
        let mut live = sample();
        live.notice = "Cap: 120 fps".into();
        live.power = PowerView {
            level: Level::Red,
            watts: 512,
            alert: true,
            capped: true,
            closing: Some(7),
            ..PowerView::default()
        };
        Arc::make_mut(live.game.as_mut().unwrap()).mismatch = true;
        live.limiter = View::default();
        live.limiter.conflicts.short = "RTSS".into();
        live.limiter.anti_cheat_notice = ("Anti-cheat found · using driver cap", HERE.now + 1);
        live.others.notice_until = HERE.now + 1;
        let mut c = config(Preset::Standard);
        c.set.items |= Item::GpuPower.bit();
        let blocks = build(&live, &c, &HERE);
        let status: Vec<_> = blocks[0].rows.iter().map(|r| (r.value.as_str(), r.color)).collect();
        let expected = [
            ("Cap: 120 fps", NOTICE),
            ("⚠ GPU power 512\u{a0}W, closing game in 7\u{a0}s", DANGER),
            ("⚠ GPU power high: 512\u{a0}W", DANGER),
            ("⚠ FPS capped to 60 (GPU power)", WARNING),
            ("⚠ Window size mismatch", WARNING),
            ("⚠ Anti-cheat found · using driver cap", WARNING),
            ("⚠ RTSS running", WARNING),
        ];
        assert_eq!(status, expected);
        let power = blocks.iter().flat_map(|b| &b.rows).find(|r| r.is(Item::GpuPower)).unwrap();
        assert_eq!((power.value.as_str(), power.color), ("318 W", DANGER));
    }

    #[test]
    fn picked_latency_rows_show_in_their_order() {
        let mut c = config(Preset::Custom);
        c.set.items = Item::Latency.bit();
        c.set.latency_rows = 1 << Metric::Present as u32 | 1 << Metric::Pc as u32;
        let mut live = sample();
        assert_eq!(texts(&build(&live, &c, &HERE)), ["PC LATENCY: 19.8 ms", "DISPLAY WAIT: 2.2 ms"]);
        live.others.pid = 1;
        live.others.reflex.in_files = Some(false);
        assert_eq!(texts(&build(&live, &c, &HERE)), ["DISPLAY WAIT: 2.2 ms"]);
    }

    #[test]
    fn groups_follow_the_users_order() {
        let mut c = config(Preset::Detailed);
        c.set.order = [Group::Frames, Group::Cpu, Group::Gpu, Group::Game, Group::Status];
        let places: Vec<_> = build(&sample(), &c, &HERE).iter().map(|b| b.place).collect();
        assert_eq!(places, [Place::Frames, Place::Cpu, Place::Gpu, Place::Time]);
    }

    #[test]
    fn long_texts_break_at_the_dot_then_at_a_space() {
        let width = |t: &str| t.chars().count() as i32;
        let wrap = |text, room, most| wrap(text, room, most, &width);
        assert_eq!(wrap("120 manual", 10, 2), ["120 manual"]);
        assert_eq!(wrap("DLSS 310 · RR + FG", 12, 2), ["DLSS 310", "RR + FG"]);
        assert_eq!(wrap("name · Fullscreen", 6, 3), ["name", "Fullsc", "reen"]);
        assert_eq!(wrap("one two three four", 8, 2), ["one two", "three…"]);
        assert_eq!(wrap("⚠é×—ß", 0, 2), ["⚠", "…"]);
        assert_eq!(wrap("", 5, 2), [""]);
    }

    #[test]
    fn values_split_into_numbers_units_and_separators() {
        use Part::*;
        let of = |value| runs(value).into_iter().map(|r| (r.text, r.part)).collect::<Vec<_>>();
        assert_eq!(
            of("87% · 61 °C"),
            [("87", Value), ("%", TightUnit), ("·", Separator), ("61", Second), ("°C", Unit)]
        );
        assert_eq!(of("no driver cap"), [("no driver cap", Value)]);
        assert_eq!(of("%"), [("%", Value)]);
    }
}
