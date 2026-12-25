//! Latency readings and their before/after comparison.
//!
//! Every value is PresentMon's own metric, per displayed frame, so the numbers match PresentMon and NVIDIA FrameView.
//! None of them include the mouse's own delay or the display's processing: only hardware (a photodiode, NVIDIA LDAT or
//! the Reflex Analyzer) can see those.

use std::collections::VecDeque;

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
#[repr(u8)]
pub enum Metric {
    /// msPcLatency: NVIDIA's PCL markers, in Reflex games only.
    Pc = 0,
    /// msAllInputPhotonLatency: Windows reads the mouse or keyboard, to the frame on screen.
    Input,
    /// msClickToPhotonLatency: the same for mouse clicks.
    Click,
    /// msDisplayLatency: the frame starts on the CPU, to the frame on screen.
    Render,
    /// msUntilDisplayed: the game's Present call, to the frame on screen.
    Present,
}

pub const METRICS: usize = Metric::ALL.len();

impl Metric {
    pub const ALL: [Metric; 5] = [Metric::Pc, Metric::Input, Metric::Click, Metric::Render, Metric::Present];

    pub const fn name(self) -> &'static str {
        match self {
            Metric::Pc => "PC latency (Reflex)",
            Metric::Input => "Input lag",
            Metric::Click => "Click lag",
            Metric::Render => "Render lag",
            Metric::Present => "Display wait",
        }
    }

    pub const fn osd_label(self) -> &'static str {
        match self {
            Metric::Pc => "PC LATENCY",
            Metric::Input => "INPUT LAG",
            Metric::Click => "CLICK LAG",
            Metric::Render => "RENDER LAG",
            Metric::Present => "DISPLAY WAIT",
        }
    }

    /// What it measures, then when it works.
    pub const fn tip(self) -> &'static str {
        match self {
            Metric::Pc => {
                "NVIDIA's PC latency, as the NVIDIA app overlay shows it: from your input to the frame reaching the display.\n\
                 Only in games with NVIDIA Reflex. Needs Measure input lag."
            }
            Metric::Input => {
                "From Windows reading your mouse or keyboard to the frame that uses it reaching the display.\n\
                 Move the mouse to measure it (controllers aren't seen). Needs Measure input lag."
            }
            Metric::Click => {
                "Input lag for mouse clicks only: what you feel when you fire or select.\n\
                 Click a few times to measure it. Needs Measure input lag."
            }
            Metric::Render => {
                "From the game starting a frame to that frame reaching the display.\n\
                 Works in every game at no extra cost. Filters inside the game, such as Phosphor, add to it."
            }
            Metric::Present => {
                "From the game finishing a frame to it reaching the display.\n\
                 Rises when another window or overlay makes Windows compose the screen."
            }
        }
    }

    /// Fewest readings before an average is shown: clicks are rare, frames are many.
    pub const fn min_samples(self) -> u64 {
        match self {
            Metric::Click => 3,
            Metric::Pc => 5,
            Metric::Input => 20,
            Metric::Render | Metric::Present => 30,
        }
    }

    pub const fn needs_input_tracking(self) -> bool {
        matches!(self, Metric::Pc | Metric::Input | Metric::Click)
    }

    /// How far back the live value looks. Input only comes while the user moves, clicks rarely.
    const fn span_seconds(self) -> f64 {
        match self {
            Metric::Click => LONGEST_SPAN,
            Metric::Input | Metric::Pc => 5.0,
            Metric::Render | Metric::Present => FRAME_SPAN,
        }
    }
}

const FRAME_SPAN: f64 = 2.0;
const LONGEST_SPAN: f64 = 15.0;

/// One displayed frame's latencies in milliseconds; 0: not measured for this frame.
#[derive(Clone, Copy, Debug, Default)]
pub struct Sample {
    /// When the CPU started the frame.
    pub qpc: u64,
    /// Time since the frame before.
    pub frame_ms: f32,
    ms: [f32; METRICS],
}

impl Sample {
    pub fn set(&mut self, metric: Metric, ms: f64) {
        self.ms[metric as usize] = if ms > 0.0 && ms < 10000.0 { ms as f32 } else { 0.0 };
    }
}

/// Running sums. Input and clicks only appear on some frames, so each metric has its own count.
#[derive(Clone, Copy, Debug, Default)]
struct Sums {
    ms: [(f64, u64); METRICS],
    frame_ms: (f64, u64),
    frames: u64,
}

fn add(sum: &mut (f64, u64), value: f32) {
    if value > 0.0 {
        sum.0 += f64::from(value);
        sum.1 += 1;
    }
}

fn average(sum: (f64, u64)) -> f64 {
    if sum.1 > 0 { sum.0 / sum.1 as f64 } else { 0.0 }
}

/// Averages over a set of samples.
#[derive(Clone, Copy, Debug, Default, PartialEq)]
pub struct Summary {
    ms: [(f64, u64); METRICS],
    pub frames: u64,
    pub fps: f64,
    /// An in-game filter's pass (Phosphor); 0: unknown.
    pub filter_gpu_ms: f64,
}

impl Summary {
    fn of(sums: &Sums) -> Self {
        let frame_ms = average(sums.frame_ms);
        Self {
            ms: sums.ms.map(|sum| (average(sum), sum.1)),
            frames: sums.frames,
            fps: if frame_ms > 0.0 { 1000.0 / frame_ms } else { 0.0 },
            filter_gpu_ms: 0.0,
        }
    }

    /// The average, once there are enough readings.
    pub fn value(&self, metric: Metric) -> Option<f64> {
        let (ms, count) = self.ms[metric as usize];
        (count >= metric.min_samples()).then_some(ms)
    }

    pub fn count(&self, metric: Metric) -> u64 {
        self.ms[metric as usize].1
    }
}

/// One side of the comparison. Its memory stays the same however long it runs.
#[derive(Clone, Copy, Debug, Default)]
pub struct Accumulator {
    sums: Sums,
    filter: (f64, u64),
}

impl Accumulator {
    pub fn add(&mut self, sample: &Sample) {
        self.sums.frames += 1;
        add(&mut self.sums.frame_ms, sample.frame_ms);
        for (sum, ms) in self.sums.ms.iter_mut().zip(sample.ms) {
            add(sum, ms);
        }
    }

    pub fn add_filter_gpu(&mut self, ms: f64) {
        if ms > 0.0 && ms < 1000.0 {
            self.filter.0 += ms;
            self.filter.1 += 1;
        }
    }

    pub fn summary(&self) -> Summary {
        Summary { filter_gpu_ms: average(self.filter), ..Summary::of(&self.sums) }
    }
}

/// The last few seconds of samples, for the live column and the overlay.
#[derive(Clone, Debug)]
pub struct Window {
    frequency: u64,
    samples: VecDeque<Sample>,
}

impl Window {
    pub fn new(ticks_per_second: u64) -> Self {
        Self { frequency: ticks_per_second.max(1), samples: VecDeque::new() }
    }

    pub fn clear(&mut self) {
        self.samples.clear();
    }

    pub fn is_empty(&self) -> bool {
        self.samples.is_empty()
    }

    /// The oldest time within `seconds` of `newest`.
    fn since(&self, newest: u64, seconds: f64) -> u64 {
        newest.saturating_sub((seconds * self.frequency as f64) as u64)
    }

    pub fn add(&mut self, sample: Sample) {
        if self.samples.back().is_some_and(|last| sample.qpc.saturating_add(self.frequency) < last.qpc) {
            self.samples.clear(); // The clock went back: a new session.
        }
        self.samples.push_back(sample);
        let oldest = self.since(sample.qpc, LONGEST_SPAN);
        while self.samples.front().is_some_and(|first| first.qpc < oldest) {
            self.samples.pop_front();
        }
    }

    pub fn summary(&self) -> Summary {
        let Some(newest) = self.samples.back().map(|s| s.qpc) else { return Summary::default() };
        let from = Metric::ALL.map(|m| self.since(newest, m.span_seconds()));
        let frames_from = self.since(newest, FRAME_SPAN);
        let mut sums = Sums::default();
        for sample in self.samples.iter().rev() {
            if sample.qpc >= frames_from {
                sums.frames += 1;
                add(&mut sums.frame_ms, sample.frame_ms);
            }
            for ((sum, ms), from) in sums.ms.iter_mut().zip(sample.ms).zip(from) {
                if sample.qpc >= from {
                    add(sum, ms);
                }
            }
        }
        Summary::of(&sums)
    }
}

/// The overlay's latency row: PC latency when the game reports it, then input lag, then render lag. `current` is this
/// session's choice so far; it only moves up that list, so the row doesn't flip when the mouse stops.
pub fn osd_choice(live: &Summary, current: Option<Metric>) -> Option<Metric> {
    for metric in [Metric::Pc, Metric::Input, Metric::Render] {
        if Some(metric) == current || live.value(metric).is_some_and(|ms| ms > 0.0) {
            return Some(metric);
        }
    }
    current
}

/// Whether a change is worth coloring: at least 0.5 ms and 5% of the value before.
pub fn change_matters(before: f64, after: f64) -> bool {
    before > 0.0 && after > 0.0 && (after - before).abs() >= (before * 0.05).max(0.5)
}

pub fn ms_text(ms: Option<f64>) -> String {
    match ms {
        Some(ms) if ms > 0.0 => format!("{ms:.1} ms"),
        _ => "—".into(),
    }
}

/// The change: "+1.4 ms", "−0.3 ms", "±0.0 ms"; "—" when either side is missing.
pub fn delta_text(before: Option<f64>, after: Option<f64>) -> String {
    let (Some(before), Some(after)) = (before.filter(|ms| *ms > 0.0), after.filter(|ms| *ms > 0.0)) else {
        return "—".into();
    };
    let delta = ((after - before) * 10.0).round() / 10.0;
    let sign = match delta {
        d if d > 0.0 => '+',
        d if d < 0.0 => '−',
        _ => '±',
    };
    format!("{sign}{:.1} ms", delta.abs())
}

/// The note under the comparison when the two sides ran at different frame rates, which changes latency on its own.
pub fn fairness_note(before: &Summary, after: &Summary) -> Option<String> {
    if before.fps <= 0.0 || after.fps <= 0.0 || (after.fps - before.fps).abs() / before.fps <= 0.03 {
        return None;
    }
    Some(format!(
        "The frame rate changed ({:.0} to {:.0} fps), so part of the difference comes from that. A frame cap keeps both \
         sides equal.",
        before.fps, after.fps
    ))
}

/// How long a before or after recording lasts.
pub const RECORD_SECONDS: f64 = 10.0;
