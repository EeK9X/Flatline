//! How many frames the game drew itself, and how many frame generation added.
//!
//! Every kind of frame generation leaves a different trace, and Flatline reads only what is there without going into
//! the game:
//! - DLSS: each generated frame is a present of its own. The game numbers the frames it draws in its NVIDIA latency
//!   markers, so counting the numbers gives the real ones. This works for any frame generation in a game with markers.
//! - XeSS and FSR 4: the library names the type of each present (Intel PresentMon's event provider).
//! - AMD Fluid Motion Frames: the driver adds frames after the present and reports each one.
//! - Lossless Scaling: a program of its own, whose window presents both kinds. The game's presents are the real ones.
//!
//! FSR 3 and NVIDIA Smooth Motion leave nothing in a game without markers. Then the numbers stay unknown: halving the
//! frame rate would only be a guess.

use crate::text::{file_name, lower};
use crate::upscaler::{DriverDlss, driver_dlss};
use std::collections::{BTreeMap, HashSet, VecDeque};

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum EventKind {
    /// The game's own markers, one per frame it draws; the value is the frame's number.
    MarkerSimulation,
    MarkerRender,
    MarkerPresent,
    /// A present of the game whose type its library named; the value is the type.
    TypedPresent,
    /// A frame the graphics driver showed on its own; the value is the type.
    DriverFrame,
    /// A present of the other program (Lossless Scaling); the value is its swap chain.
    OtherPresent,
}

#[derive(Clone, Copy, Debug)]
pub struct Event {
    pub qpc: u64,
    pub value: u64,
    pub kind: EventKind,
}

/// Intel PresentMon's numbers for a frame's type. Every number above 2 is a kind of generated frame (50 XeSS, 100 Fluid
/// Motion Frames, 101 FSR, 150 DLSS), so ones added later count as well.
const TYPE_ORIGINAL: u64 = 1;
const TYPE_REPEATED: u64 = 2;
/// The only type the driver adds after the present. It may report others too, but those are presents already.
const TYPE_FLUID_MOTION: u64 = 100;

/// What could generate frames in this game, one bit each.
pub mod tool {
    pub const DLSS: u32 = 1;
    pub const FSR: u32 = 1 << 1;
    pub const XESS: u32 = 1 << 2;
    pub const SMOOTH_MOTION: u32 = 1 << 3;
    /// An AMD card: Fluid Motion Frames can be turned on at any time.
    pub const AMD_DRIVER: u32 = 1 << 4;
    /// Lossless Scaling is running.
    pub const LOSSLESS: u32 = 1 << 5;
    /// Anti-cheat keeps the game's DLLs unknown.
    pub const UNREADABLE: u32 = 1 << 6;
}

/// The tool a DLL belongs to, by its lower case file name; 0 for any other DLL.
pub fn tool_of(file: &str) -> u32 {
    match file {
        "nvngx_dlssg.dll" | "sl.dlss_g.dll" => tool::DLSS,
        "libxess_fg.dll" => tool::XESS,
        "nvpresent64.dll" => tool::SMOOTH_MOTION,
        // FSR 3.1's one DLL does upscaling and frame generation; later ones have a DLL for each.
        "amd_fidelityfx_dx12.dll" | "amd_fidelityfx_vk.dll" => tool::FSR,
        _ if (file.starts_with("amd_fidelityfx") || file.starts_with("ffx_"))
            && (file.contains("framegeneration") || file.contains("frameinterpolation")) =>
        {
            tool::FSR
        }
        _ => 0,
    }
}

/// The tools among the game's loaded modules (full paths or names, any case).
pub fn tools_from_modules<S: AsRef<str>>(modules: &[S]) -> u32 {
    modules.iter().map(AsRef::as_ref).fold(0, |tools, path| {
        // The driver may bring its own newer copy of DLSS.
        let driver = if driver_dlss(path) == Some(DriverDlss::FrameGeneration) { tool::DLSS } else { 0 };
        tools | driver | tool_of(&lower(file_name(path)))
    })
}

/// Only made when the game's real frames could be told apart.
#[derive(Clone, Copy, Debug, PartialEq)]
pub struct Rates {
    /// Frames the game drew.
    pub real_fps: f64,
    /// Frames sent to the display, real and generated.
    pub shown_fps: f64,
}

impl Rates {
    pub fn generating(&self) -> bool {
        self.shown_fps > self.real_fps
    }

    pub fn generated_fps(&self) -> f64 {
        (self.shown_fps - self.real_fps).max(0.0)
    }

    /// What is left of the rounded total, so real and generated add up; 0 while none are generated.
    fn generated_whole(&self) -> f64 {
        if self.generating() { (self.shown_fps.round() - self.real_fps.round()).max(0.0) } else { 0.0 }
    }

    /// "4x", or "1.5x" between whole steps.
    fn multiplier_text(&self) -> String {
        let multiplier = self.shown_fps / self.real_fps;
        let whole = multiplier.round();
        if (multiplier - whole).abs() <= 0.12 {
            format!("{whole}x")
        } else {
            format!("{:.1}x", (multiplier * 10.0).round() / 10.0)
        }
    }

    /// The overlay's row: "+128 (4x)" while frames are generated, "0" while none are.
    pub fn generated_text(&self) -> String {
        match self.generated_whole() {
            0.0 => "0".into(),
            generated => format!("+{generated} ({})", self.multiplier_text()),
        }
    }
}

/// Presents or events of one kind, in no order: how many, the first and the last.
#[derive(Clone, Copy, Default)]
struct Span {
    count: usize,
    first: u64,
    last: u64,
}

/// Fewer than this in the window say too little.
const MIN_FRAMES: usize = 4;

impl Span {
    fn add(&mut self, qpc: u64) {
        self.first = if self.count == 0 { qpc } else { self.first.min(qpc) };
        self.last = self.last.max(qpc);
        self.count += 1;
    }

    /// From the first to the last, so the window's edges don't count; None for too few.
    fn fps(&self, frequency: f64) -> Option<f64> {
        let ticks = self.last - self.first;
        (self.count >= MIN_FRAMES && ticks > 0).then(|| (self.count - 1) as f64 * frequency / ticks as f64)
    }
}

/// The busiest swap chain: the game's picture, not its launcher's or its video player's.
fn busiest(presents: impl Iterator<Item = (u64, u64)>) -> Span {
    let mut chains: BTreeMap<u64, Span> = BTreeMap::new();
    for (qpc, chain) in presents {
        chains.entry(chain).or_default().add(qpc);
    }
    chains.into_values().rev().max_by_key(|span| span.count).unwrap_or_default()
}

const KEEP_SECONDS: f64 = 3.0;
const WINDOW_SECONDS: f64 = 1.0;
/// A stream that ended this long before the window's end has stopped.
const STALE_SECONDS: f64 = 0.4;
/// Generated frames add a whole present per few real ones; less than this over the real rate is noise.
const MIN_RATIO: f64 = 1.10;
/// With the game's DLLs unknown, only a clear surplus counts as frame generation.
const MIN_RATIO_UNREADABLE: f64 = 1.5;
/// Above any multiplier in use (6x), the markers don't stand for the frames: a loading screen, a video.
const MAX_RATIO: f64 = 8.5;
/// Far more than any game sends in the time kept.
const MAX_EVENTS: usize = 1 << 16;

/// Keeps the last seconds of presents and events and works out the rates.
#[derive(Clone, Debug)]
pub struct Meter {
    frequency: u64,
    newest: u64,
    newest_present: Option<u64>,
    /// Time and swap chain.
    presents: VecDeque<(u64, u64)>,
    events: VecDeque<Event>,
}

impl Meter {
    pub fn new(ticks_per_second: u64) -> Self {
        Self {
            frequency: ticks_per_second.max(1),
            newest: 0,
            newest_present: None,
            presents: VecDeque::new(),
            events: VecDeque::new(),
        }
    }

    pub fn newest_present(&self) -> Option<u64> {
        self.newest_present
    }

    pub fn add_present(&mut self, qpc: u64, swap_chain: u64) {
        self.newest_present = self.newest_present.max(Some(qpc));
        self.presents.push_back((qpc, swap_chain));
        self.trim(qpc);
    }

    pub fn add_event(&mut self, event: Event) {
        self.events.push_back(event);
        self.trim(event.qpc);
    }

    fn trim(&mut self, qpc: u64) {
        self.newest = self.newest.max(qpc);
        let oldest = self.newest.saturating_sub(self.ticks(KEEP_SECONDS));
        while self.presents.front().is_some_and(|p| p.0 < oldest) || self.presents.len() > MAX_EVENTS {
            self.presents.pop_front();
        }
        while self.events.front().is_some_and(|e| e.qpc < oldest) || self.events.len() > MAX_EVENTS {
            self.events.pop_front();
        }
    }

    fn ticks(&self, seconds: f64) -> u64 {
        (seconds * self.frequency as f64) as u64
    }

    /// None: nothing in the game tells its real frames apart, or too little was measured yet.
    pub fn rates(&self, tools: u32) -> Option<Rates> {
        use EventKind::*;
        let frequency = self.frequency as f64;
        // Markers arrive at once and presents only when shown: both are counted up to the newest present.
        let end = self.presents.iter().map(|p| p.0).max()?;
        let begin = end.saturating_sub(self.ticks(WINDOW_SECONDS));
        let still_after = end.saturating_sub(self.ticks(STALE_SECONDS));
        let inside = |qpc: u64| qpc > begin && qpc <= end;
        let running = |span: &Span| span.last >= still_after;
        let current = |span: &Span| span.count >= MIN_FRAMES && running(span);
        let events = || self.events.iter().filter(|e| inside(e.qpc));

        let presented = busiest(self.presents.iter().copied().filter(|p| inside(p.0))).fps(frequency)?;

        // The game's frame numbers. A number counts once, however often a marker repeats it.
        let marked = [MarkerPresent, MarkerRender, MarkerSimulation].into_iter().find_map(|kind| {
            let (mut numbers, mut span) = (HashSet::new(), Span::default());
            for event in events().filter(|e| e.kind == kind) {
                if numbers.insert(event.value) {
                    span.add(event.qpc);
                }
            }
            if running(&span) { span.fps(frequency) } else { None }
        });

        let (mut typed_real, mut typed_generated, mut driver) = (Span::default(), Span::default(), Span::default());
        for event in events() {
            match (event.kind, event.value) {
                (TypedPresent, TYPE_ORIGINAL) => typed_real.add(event.qpc),
                (TypedPresent, value) if value > TYPE_REPEATED => typed_generated.add(event.qpc),
                (DriverFrame, TYPE_FLUID_MOTION) => driver.add(event.qpc),
                _ => {}
            }
        }

        // Inside the game: how many of its presents it drew.
        let has = |bits: u32| tools & bits != 0;
        let needed = if has(tool::DLSS | tool::FSR | tool::XESS | tool::SMOOTH_MOTION) {
            MIN_RATIO
        } else if has(tool::UNREADABLE) {
            MIN_RATIO_UNREADABLE
        } else {
            f64::INFINITY
        };
        let real_fps = if current(&typed_generated) {
            // The rest are the game's, whether the library names those too or only the generated ones.
            let real = if current(&typed_real) {
                typed_real.fps(frequency)?
            } else {
                presented - typed_generated.fps(frequency).unwrap_or(0.0)
            };
            presented.min(real)
        } else if current(&typed_real) {
            presented
        } else {
            match marked {
                Some(marked) if presented >= marked * needed => {
                    if presented > marked * MAX_RATIO {
                        return None;
                    }
                    marked
                }
                // Markers that match the presents: every present is real.
                Some(_) => presented,
                // These work without leaving a trace.
                None if has(tool::DLSS | tool::FSR | tool::SMOOTH_MOTION | tool::UNREADABLE) => return None,
                None => presented,
            }
        };
        if real_fps <= 0.0 {
            return None;
        }

        // On top of the game: the driver's frames, or the other program's window in its place.
        let mut shown_fps = presented;
        if current(&driver) {
            shown_fps += driver.fps(frequency).unwrap_or(0.0);
        }
        if has(tool::LOSSLESS) {
            let other = busiest(events().filter(|e| e.kind == OtherPresent).map(|e| (e.qpc, e.value)));
            // Scaling alone presents each game frame once: no more frames than the game's.
            let more = other.fps(frequency).filter(|shown| *shown >= presented * MIN_RATIO && running(&other));
            shown_fps = more.unwrap_or(shown_fps);
        }
        Some(Rates { real_fps, shown_fps })
    }
}

/// One reading a second, for the Analyzer, the report, the session log and the frame CSV.
#[derive(Clone, Copy, Debug)]
pub struct Sample {
    /// The newest present in the reading.
    pub qpc: u64,
    /// None too where nothing that generates frames was found.
    pub rates: Option<Rates>,
    /// Something in the game could generate frames.
    pub found: bool,
}

#[derive(Clone, Copy, Debug, Default, PartialEq)]
pub struct Summary {
    pub samples: usize,
    /// Something that generates frames was there in one of them.
    pub found: bool,
    /// Share of the readings with frames being generated.
    pub generating_pct: f64,
    /// Averages, when at least half of the readings could tell real frames apart: over the readings with generated
    /// frames, so a menu without them doesn't blur the multiplier, or over the others when none were generated.
    pub rates: Option<Rates>,
}

impl Summary {
    /// "43 / 129 · 4x", "Not used", "None found", or a dash when unknown or not measured yet. "None found" isn't "Not
    /// used": FSR 3 built into a game's exe has no DLL to find.
    pub fn text(&self) -> String {
        match self.rates {
            _ if self.samples > 0 && !self.found => "None found".into(),
            None => "—".into(),
            Some(_) if self.generating_pct <= 0.0 => "Not used".into(),
            Some(rates) => {
                let (real, generated) = (rates.real_fps.round(), rates.generated_whole());
                let step = if generated > 0.0 { format!(" · {}", rates.multiplier_text()) } else { String::new() };
                format!("{real} / {generated}{step}")
            }
        }
    }
}

/// Counts and sums of some readings, all that `Summary` needs.
#[derive(Clone, Copy, Debug, Default)]
struct Tally {
    samples: usize,
    found: bool,
    /// Readings with rates.
    known: usize,
    /// How many, and the sums of their rates: without and with generated frames.
    sums: [(usize, f64, f64); 2],
}

impl Tally {
    /// `alone`: neither reading beside this one has generated frames.
    fn add(&mut self, sample: &Sample, alone: bool) {
        self.samples += 1;
        self.found |= sample.found;
        let Some(rates) = sample.rates else { return };
        self.known += 1;
        let on = rates.generating();
        // One reading on its own is a loading screen or a hitch: frame generation runs for longer.
        if !(on && alone) {
            let (count, real, shown) = &mut self.sums[usize::from(on)];
            *count += 1;
            *real += rates.real_fps;
            *shown += rates.shown_fps;
        }
    }

    fn summary(&self) -> Summary {
        let mut out = Summary { samples: self.samples, found: self.found, ..Summary::default() };
        // Under 1% of the time the average would speak for almost nothing of the session.
        let generating = self.sums[1].0;
        let used = generating > 0 && generating * 100 >= self.samples;
        let (count, real, shown) = self.sums[usize::from(used)];
        if self.known * 2 >= self.samples && count > 0 {
            if used {
                out.generating_pct = 100.0 * generating as f64 / self.samples as f64;
            }
            out.rates = Some(Rates { real_fps: real / count as f64, shown_fps: shown / count as f64 });
        }
        out
    }
}

/// 18 hours, more than the frames kept.
const MAX_SAMPLES: usize = 1 << 16;

/// The session's readings, in time order.
#[derive(Clone, Debug, Default)]
pub struct History {
    samples: VecDeque<Sample>,
    /// Every reading but the newest, which waits for the one after it.
    settled: Tally,
}

impl History {
    /// Skipped while no new frame came (a pause, a loading screen). `tools`: what the rates were worked out with.
    pub fn add(&mut self, qpc: u64, rates: Option<Rates>, tools: u32) {
        if self.samples.back().map_or(0, |last| last.qpc) >= qpc {
            return;
        }
        let found = tools != 0 || rates.is_some_and(|r| r.generating());
        self.samples.push_back(Sample { qpc, rates: rates.filter(|_| found), found });
        if let Some(before) = self.samples.len().checked_sub(2) {
            self.settled.add(&self.samples[before], self.alone(before));
        }
        if self.samples.len() > MAX_SAMPLES {
            self.samples.pop_front();
        }
    }

    pub fn len(&self) -> usize {
        self.samples.len()
    }

    pub fn is_empty(&self) -> bool {
        self.samples.is_empty()
    }

    fn alone(&self, at: usize) -> bool {
        let generating = |i: usize| self.samples.get(i).and_then(|s| s.rates).is_some_and(|r| r.generating());
        !generating(at.wrapping_sub(1)) && !generating(at + 1)
    }

    /// The whole session.
    pub fn summary(&self) -> Summary {
        let mut tally = self.settled;
        if let Some(newest) = self.samples.back() {
            tally.add(newest, self.alone(self.samples.len() - 1));
        }
        tally.summary()
    }

    /// The readings of the last `seconds`.
    pub fn recent(&self, seconds: f64, ticks_per_second: u64) -> Summary {
        let newest = self.samples.back().map_or(0, |last| last.qpc);
        let from = newest.checked_sub((seconds * ticks_per_second as f64) as u64);
        let mut tally = Tally::default();
        for (i, sample) in self.samples.iter().enumerate().rev().take_while(|(_, s)| from.is_none_or(|t| s.qpc > t)) {
            tally.add(sample, self.alone(i));
        }
        tally.summary()
    }

    /// The reading that covers a frame at `qpc`: they look back one second.
    pub fn at(&self, qpc: u64, ticks_per_second: u64) -> Option<&Sample> {
        // Half a second of slack: the readings come from a timer, not on the exact second.
        let reach = ticks_per_second.saturating_add(ticks_per_second / 2);
        self.samples.get(self.samples.partition_point(|s| s.qpc < qpc)).filter(|s| s.qpc - qpc <= reach)
    }
}
