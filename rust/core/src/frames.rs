//! Frame-time analysis: averages, lows, flatness, spikes, doubled frames and the flicker risk.
//!
//! Every frame holds PresentMon's own values, the ones its console tool writes to CSV. So Flatline's frames and those
//! of a PresentMon recording go through the same code when the two are compared.

use crate::frame_gen::{History, Summary};
use crate::gsync;
use std::collections::BTreeMap;
use std::fmt::Write as _;
use std::io;
use std::ops::RangeInclusive;

/// What `Analyzer::add` found out about a frame, one bit each.
pub mod flag {
    /// Enough history to judge flatness, spikes and swings.
    pub const RATED: u16 = 1;
    /// On screen about as long as the recent median.
    pub const FLAT: u16 = 1 << 1;
    /// Much longer than the recent median.
    pub const SPIKE: u16 = 1 << 2;
    /// The start of a lasting change of the refresh rate.
    pub const SWING: u16 = 1 << 3;
    /// Shown more than once, because it took longer than the display's lowest refresh rate allows.
    pub const LFC: u16 = 1 << 4;
    /// The first frame of such a stretch.
    pub const LFC_ENTRY: u16 = 1 << 5;
    /// Below the refresh rate where QD-OLED brightness steps become frequent.
    pub const LOW_RATE: u16 = 1 << 6;
    /// A loading screen, Alt-Tab, a menu that stops drawing: counted apart and left out of everything else.
    pub const PAUSE: u16 = 1 << 7;
    /// The start of uneven pacing: times that keep flipping short, long, short (16 / 33 / 16 ms). After Stuttometer's
    /// cadence judder check (GPL-3.0, github.com/xdr0p/stuttometer).
    pub const UNEVEN_ENTRY: u16 = 1 << 8;
}

#[derive(Clone, Copy, Debug, Default, PartialEq)]
pub struct Frame {
    /// When the CPU started the present.
    pub qpc: u64,
    pub swap_chain: u64,
    /// MsBetweenPresents; 0: unknown.
    pub present_ms: f32,
    /// MsBetweenDisplayChange; 0: not shown, or nothing shown before it.
    pub display_ms: f32,
    /// MsUntilDisplayed; 0: not shown (dropped).
    pub until_displayed_ms: f32,
    /// Set by `Analyzer::add`.
    pub flags: u16,
}

impl Frame {
    pub const fn has(&self, flag: u16) -> bool {
        self.flags & flag != 0
    }

    pub const fn shown(&self) -> bool {
        self.until_displayed_ms > 0.0
    }
}

/// Frames in the rolling median and mean.
const HISTORY: usize = 120;
/// Frames needed before one is rated.
const MIN_HISTORY: usize = 8;
/// A flat frame is this close to the median.
const FLAT_MS: f64 = 0.5;
/// A spike is this many times the median, and at least this much longer.
const SPIKE_RATIO: f64 = 1.5;
const SPIKE_EXTRA_MS: f64 = 2.0;
/// A swing: the average of the last few frames moves this far from the rolling mean. Jitter that averages out is no
/// swing, because a panel's brightness follows the refresh rate over several frames.
const SWING_FRAMES: usize = 4;
const SWING_RATIO: f64 = 0.10;
const LOW_RATE_HZ: f64 = 80.0;
const PAUSE_MS: f32 = 2000.0;
/// Uneven pacing: this many changes in a row, each this share of the mean and against the one before. It ends after
/// this much time without one. The jitter of a VRR display stays far below it.
const UNEVEN_FLIPS: u32 = 3;
const UNEVEN_RATIO: f64 = 0.5;
const UNEVEN_END_MS: f64 = 500.0;

/// The display and driver values behind the frame doubling (LFC).
#[derive(Clone, Copy, Debug)]
struct Doubling {
    min_hz: f64,
    max_hz: f64,
    split: u32,
}

/// A swap chain's recent past, which its next frame is judged against.
#[derive(Clone, Debug)]
struct Past {
    /// Frames so far, which is also the place of the next one in the rings.
    count: usize,
    ring: [f32; HISTORY],
    sorted: [f32; HISTORY],
    sum: f64,
    recent: [f32; SWING_FRAMES],
    in_swing: bool,
    in_lfc: bool,
    /// The driver's running frame-time estimate, its multiplier, and how long it doesn't look for hitches.
    estimate: f64,
    multiplier: i32,
    hitch_rest: u32,
    previous: f32,
    /// The last large change; 0: none.
    last_change: f32,
    flips: u32,
    in_uneven: bool,
    since_flip_ms: f64,
}

impl Past {
    const NONE: Self = Self {
        count: 0,
        ring: [0.0; HISTORY],
        sorted: [0.0; HISTORY],
        sum: 0.0,
        recent: [0.0; SWING_FRAMES],
        in_swing: false,
        in_lfc: false,
        estimate: 0.0,
        multiplier: 1,
        hitch_rest: 0,
        previous: 0.0,
        last_change: 0.0,
        flips: 0,
        in_uneven: false,
        since_flip_ms: 0.0,
    };

    /// The flags of a frame shown `interval` ms after the one before.
    fn judge(&mut self, interval: f32, doubling: &Doubling) -> u16 {
        let ms = f64::from(interval);
        let len = self.count.min(HISTORY);
        let mean = self.sum / len.max(1) as f64;
        let mut flags = 0;
        self.recent[self.count % SWING_FRAMES] = interval;
        if len >= MIN_HISTORY {
            flags |= flag::RATED;
            let median = 0.5 * (f64::from(self.sorted[(len - 1) / 2]) + f64::from(self.sorted[len / 2]));
            if (ms - median).abs() <= FLAT_MS {
                flags |= flag::FLAT;
            }
            if ms > median * SPIKE_RATIO && ms - median >= SPIKE_EXTRA_MS {
                flags |= flag::SPIKE;
            }
            // The mean, unlike the median, stays put when frame times alternate between two values.
            let average = self.recent.iter().map(|v| f64::from(*v)).sum::<f64>() / SWING_FRAMES as f64;
            let change = (average - mean).abs() / mean;
            if !self.in_swing && change > SWING_RATIO {
                flags |= flag::SWING;
                self.in_swing = true;
            } else if change < SWING_RATIO * 0.5 {
                self.in_swing = false;
            }
        }
        let lfc = self.is_doubled(ms, doubling);
        if lfc {
            flags |= if self.in_lfc { flag::LFC } else { flag::LFC | flag::LFC_ENTRY };
        }
        self.in_lfc = lfc;
        if ms > 1000.0 / LOW_RATE_HZ {
            flags |= flag::LOW_RATE;
        }
        if len > 0 && self.uneven_starts(interval, mean) {
            flags |= flag::UNEVEN_ENTRY;
        }
        self.remember(interval, len);
        flags
    }

    fn is_doubled(&mut self, ms: f64, d: &Doubling) -> bool {
        if d.min_hz <= 0.0 {
            return false;
        }
        if d.max_hz <= d.min_hz {
            return ms > 1000.0 / d.min_hz; // The display's top refresh isn't known.
        }
        // The driver's defaults: 30% weight on the newest frame; one over 5x the estimate is skipped once as a hitch,
        // then the filter rests for 10 frames.
        if self.estimate <= 0.0 {
            self.estimate = ms;
        } else if ms > 5.0 * self.estimate && self.hitch_rest == 0 {
            self.hitch_rest = 10;
        } else {
            self.estimate += 0.30 * (ms - self.estimate);
        }
        self.hitch_rest = self.hitch_rest.saturating_sub(1);
        self.multiplier = gsync::choose(self.estimate, self.multiplier, 1000.0 / d.max_hz, 1000.0 / d.min_hz, d.split);
        self.multiplier > 1
    }

    fn uneven_starts(&mut self, interval: f32, mean: f64) -> bool {
        let change = interval - self.previous;
        if self.in_uneven {
            self.since_flip_ms += f64::from(interval);
        }
        let mut starts = false;
        if f64::from(change.abs()) >= mean * UNEVEN_RATIO {
            let flip = self.last_change != 0.0 && (change > 0.0) != (self.last_change > 0.0);
            self.flips = if flip { self.flips.saturating_add(1) } else { 0 };
            self.last_change = change;
            if self.flips >= UNEVEN_FLIPS {
                starts = !self.in_uneven;
                self.in_uneven = true;
                self.since_flip_ms = 0.0;
            }
        } else {
            self.flips = 0;
            self.last_change = 0.0;
        }
        self.in_uneven &= self.since_flip_ms < UNEVEN_END_MS;
        starts
    }

    /// Puts the frame in the rings; once they are full, the oldest makes room.
    fn remember(&mut self, interval: f32, len: usize) {
        let oldest = std::mem::replace(&mut self.ring[self.count % HISTORY], interval);
        self.sum += f64::from(interval);
        // The sorted copy moves only what lies between the old value's place and the new one's.
        let sorted = &mut self.sorted;
        let to = sorted[..len].partition_point(|v| *v <= interval);
        if len < HISTORY {
            sorted.copy_within(to..len, to + 1);
            sorted[to] = interval;
        } else {
            self.sum -= f64::from(oldest);
            let from = sorted.partition_point(|v| *v < oldest);
            if from < to {
                sorted.copy_within(from + 1..to, from);
                sorted[to - 1] = interval;
            } else {
                sorted.copy_within(to..from, to + 1);
                sorted[to] = interval;
            }
        }
        self.count += 1;
        self.previous = interval;
    }
}

/// Frame times, for percentiles that are linear between the two nearest values.
trait Times: Default {
    fn push(&mut self, ms: f32);
    /// For each `p` from 0 to 1.
    fn percentiles<const N: usize>(&self, count: usize, ps: [f64; N]) -> [f64; N];
}

fn between(low: f32, high: Option<f32>, position: f64) -> f64 {
    let low = f64::from(low);
    high.map_or(low, |high| low + (f64::from(high) - low) * position.fract())
}

/// Every value: exact, for a few seconds of frames.
impl Times for Vec<f32> {
    fn push(&mut self, ms: f32) {
        self.push(ms);
    }

    fn percentiles<const N: usize>(&self, count: usize, ps: [f64; N]) -> [f64; N] {
        let mut values = self.clone();
        ps.map(|p| {
            let position = p * count.saturating_sub(1) as f64;
            if position as usize >= values.len() {
                return 0.0;
            }
            let (_, low, above) = values.select_nth_unstable_by(position as usize, f32::total_cmp);
            between(*low, above.iter().copied().min_by(f32::total_cmp), position)
        })
    }
}

/// How often each frame time came, in steps of 100 ns: a percentile costs the same however long the session is. Windows'
/// clock ticks every 100 ns, so nothing is lost; with any other clock a value is at most 50 ns off.
#[derive(Clone, Debug, Default)]
struct Histogram {
    /// Up to 104.8 ms: 0.1 ms a page, made when a frame needs it. 4 MB if a game used them all.
    pages: Vec<Option<Box<Page>>>,
    /// The longer ones as they are, sorted. At most ten a second.
    long: Vec<f32>,
}

#[derive(Clone, Debug)]
struct Page {
    total: usize,
    counts: [u32; PAGE],
}

const PAGE: usize = 1024;
const PAGES: usize = 1024;
const STEPS_PER_MS: f64 = 10_000.0;

impl Histogram {
    /// The value with `rank` smaller ones before it.
    fn nth(&self, mut rank: usize) -> Option<f32> {
        for (number, page) in self.pages.iter().enumerate() {
            let Some(page) = page else { continue };
            if rank >= page.total {
                rank -= page.total;
                continue;
            }
            for (step, count) in page.counts.iter().enumerate() {
                match rank.checked_sub(*count as usize) {
                    Some(left) => rank = left,
                    None => return Some(((number * PAGE + step) as f64 / STEPS_PER_MS) as f32),
                }
            }
        }
        self.long.get(rank).copied()
    }
}

impl Times for Histogram {
    fn push(&mut self, ms: f32) {
        let step = (f64::from(ms) * STEPS_PER_MS + 0.5) as usize;
        let number = step / PAGE;
        if number >= PAGES {
            let at = self.long.partition_point(|v| *v <= ms);
            self.long.insert(at, ms);
            return;
        }
        if number >= self.pages.len() {
            self.pages.resize(number + 1, None);
        }
        let page = self.pages[number].get_or_insert_with(|| Box::new(Page { total: 0, counts: [0; PAGE] }));
        page.total += 1;
        page.counts[step % PAGE] += 1;
    }

    fn percentiles<const N: usize>(&self, count: usize, ps: [f64; N]) -> [f64; N] {
        ps.map(|p| {
            let position = p * count.saturating_sub(1) as f64;
            let at = position as usize;
            self.nth(at).map_or(0.0, |low| between(low, self.nth(at + 1), position))
        })
    }
}

/// Running totals of one swap chain's frames, all that `Stats` needs.
#[derive(Clone, Debug, Default)]
struct Totals<T> {
    frames: usize,
    dropped: usize,
    /// First and last present.
    span: Option<(u64, u64)>,
    presents: T,
    present_count: usize,
    present_sum: f64,
    max_ms: f64,
    displays: T,
    display_count: usize,
    display_sum: f64,
    display_squares: f64,
    lfc_ms: f64,
    low_rate_ms: f64,
    /// How many frames have each flag.
    flags: [usize; 9],
    pause_seconds: f64,
}

/// `a` made longer to take in `b`.
fn widen(a: Option<(u64, u64)>, b: u64) -> Option<(u64, u64)> {
    Some(a.map_or((b, b), |(first, last)| (first.min(b), last.max(b))))
}

impl<T: Times> Totals<T> {
    fn add(&mut self, f: &Frame) {
        self.frames += 1;
        self.dropped += usize::from(!f.shown());
        self.span = widen(self.span, f.qpc);
        for (bit, count) in self.flags.iter_mut().enumerate() {
            *count += usize::from(f.has(1 << bit));
        }
        if f.has(flag::PAUSE) {
            self.pause_seconds += f64::from(f.present_ms.max(f.display_ms)) / 1000.0;
            return;
        }
        if f.present_ms > 0.0 {
            let ms = f64::from(f.present_ms);
            self.presents.push(f.present_ms);
            self.present_count += 1;
            self.present_sum += ms;
            self.max_ms = self.max_ms.max(ms);
        }
        if f.display_ms > 0.0 {
            let ms = f64::from(f.display_ms);
            self.displays.push(f.display_ms);
            self.display_count += 1;
            self.display_sum += ms;
            self.display_squares += ms * ms;
            self.lfc_ms += if f.has(flag::LFC) { ms } else { 0.0 };
            self.low_rate_ms += if f.has(flag::LOW_RATE) { ms } else { 0.0 };
        }
    }

    fn stats(&self, swap_chain: u64, frequency: u64) -> Stats {
        let count = |flag: u16| self.flags[flag.trailing_zeros() as usize];
        let ratio = |part: f64, whole: f64| if whole > 0.0 { part / whole } else { 0.0 };
        let (first, last) = self.span.unwrap_or_default();
        let [p50_ms, p99_ms, p999_ms] = self.presents.percentiles(self.present_count, [0.50, 0.99, 0.999]);
        let [median_display_ms, p99_display_ms] = self.displays.percentiles(self.display_count, [0.50, 0.99]);
        let avg_ms = ratio(self.present_sum, self.present_count as f64);
        let displays = self.display_count as f64;
        let avg_display_ms = ratio(self.display_sum, displays);
        let mut s = Stats {
            swap_chain,
            frames: self.frames,
            dropped: self.dropped,
            seconds: (last - first) as f64 / frequency as f64,
            present_intervals: self.present_count,
            avg_ms,
            avg_fps: ratio(1000.0, avg_ms),
            p50_ms,
            p99_ms,
            max_ms: self.max_ms,
            low1_fps: ratio(1000.0, p99_ms),
            low01_fps: ratio(1000.0, p999_ms),
            display_intervals: self.display_count,
            avg_display_hz: ratio(1000.0, avg_display_ms),
            median_display_ms,
            p99_display_ms,
            display_jitter_ms: (ratio(self.display_squares, displays) - avg_display_ms * avg_display_ms)
                .max(0.0)
                .sqrt(),
            rated: count(flag::RATED),
            flatness_pct: ratio(count(flag::FLAT) as f64, count(flag::RATED) as f64) * 100.0,
            spikes: count(flag::SPIKE),
            swings: count(flag::SWING),
            lfc_crossings: count(flag::LFC_ENTRY),
            uneven_episodes: count(flag::UNEVEN_ENTRY),
            lfc_time_pct: ratio(self.lfc_ms, self.display_sum) * 100.0,
            low_rate_time_pct: ratio(self.low_rate_ms, self.display_sum) * 100.0,
            flicker_score: 0,
            flicker_risk: None,
            pauses: count(flag::PAUSE),
            pause_seconds: self.pause_seconds,
        };
        if self.display_count > 0 {
            // A rule of thumb. Swings of the refresh rate: 45%, full at 30 a minute. Time below the low-rate
            // threshold: 25%, full at half the time. Frame doubling that starts: 30%, full at 3 a minute.
            let minutes = self.display_sum / 60_000.0;
            let share = |value: f64, full: f64| (value / full).min(1.0);
            let swings = share(s.swings as f64 / minutes, 30.0);
            let low_rate = share(s.low_rate_time_pct / 100.0, 0.5);
            let crossings = share(s.lfc_crossings as f64 / minutes, 3.0);
            s.flicker_score = (100.0 * (0.45 * swings + 0.25 * low_rate + 0.30 * crossings)).round() as i32;
            s.flicker_risk = Some(match s.flicker_score {
                ..25 => FlickerRisk::Low,
                25..60 => FlickerRisk::Moderate,
                _ => FlickerRisk::High,
            });
        }
        s
    }
}

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum FlickerRisk {
    Low,
    Moderate,
    High,
}

impl FlickerRisk {
    pub const fn name(self) -> &'static str {
        match self {
            FlickerRisk::Low => "LOW",
            FlickerRisk::Moderate => "MODERATE",
            FlickerRisk::High => "HIGH",
        }
    }
}

/// One swap chain's numbers over some time. Zeros: no such reading.
#[derive(Clone, Copy, Debug, Default, PartialEq)]
pub struct Stats {
    pub swap_chain: u64,
    pub frames: usize,
    pub dropped: usize,
    /// First to last present.
    pub seconds: f64,

    /// What the game sends: the time between presents.
    pub present_intervals: usize,
    pub avg_ms: f64,
    /// From the average frame time, as PresentMon reports it.
    pub avg_fps: f64,
    pub p50_ms: f64,
    pub p99_ms: f64,
    pub max_ms: f64,
    /// From the 99th and 99.9th percentile frame time.
    pub low1_fps: f64,
    pub low01_fps: f64,

    /// What the display shows, and its refresh rate follows: the time between display changes.
    pub display_intervals: usize,
    pub avg_display_hz: f64,
    pub median_display_ms: f64,
    pub p99_display_ms: f64,
    /// Standard deviation.
    pub display_jitter_ms: f64,

    pub rated: usize,
    /// Share of the rated frames.
    pub flatness_pct: f64,
    pub spikes: usize,
    /// How often a lasting change started, not how many frames it took. The same for the next two.
    pub swings: usize,
    pub lfc_crossings: usize,
    pub uneven_episodes: usize,
    /// Shares of the display time.
    pub lfc_time_pct: f64,
    pub low_rate_time_pct: f64,
    /// 0 to 100, higher is worse.
    pub flicker_score: i32,
    pub flicker_risk: Option<FlickerRisk>,

    /// Left out of everything above except the frames and the seconds.
    pub pauses: usize,
    pub pause_seconds: f64,
}

#[derive(Clone, Debug)]
struct Chain {
    address: u64,
    past: Past,
    session: Totals<Histogram>,
}

/// More swap chains than a game uses.
const MAX_CHAINS: usize = 32;
/// 8 hours at 138 fps, 128 MB.
const MAX_FRAMES: usize = 4_000_000;

/// A session's frames, each judged against its swap chain's recent past as it arrives.
#[derive(Clone, Debug)]
pub struct Analyzer {
    frequency: u64,
    doubling: Doubling,
    chains: Vec<Chain>,
    /// First and last present on any swap chain.
    span: Option<(u64, u64)>,
    frames: Vec<Frame>,
    truncated: bool,
    /// Beyond this, the oldest tenth of the kept frames goes; the session's statistics still cover it. Tests lower it.
    pub max_frames: usize,
}

impl Analyzer {
    /// `vrr_min_hz`: the bottom of the display's VRR range.
    pub fn new(ticks_per_second: u64, vrr_min_hz: f64) -> Self {
        Self {
            frequency: ticks_per_second.max(1),
            doubling: Doubling { min_hz: vrr_min_hz, max_hz: 0.0, split: gsync::SPLIT_DEFAULT },
            chains: Vec::new(),
            span: None,
            frames: Vec::new(),
            truncated: false,
            max_frames: MAX_FRAMES,
        }
    }

    pub fn frequency(&self) -> u64 {
        self.frequency
    }

    /// With the display's refresh rate (0: unknown) and the driver's vrrFrameSplitBehavior, frames count as doubled
    /// where the driver really doubles them, not only below the VRR minimum. From the next frame on.
    pub fn set_doubling(&mut self, max_hz: f64, split: u32) {
        self.doubling = Doubling { max_hz, split, ..self.doubling };
    }

    pub fn add(&mut self, frame: Frame) {
        let chain = self.chain(frame.swap_chain);
        let doubling = self.doubling;
        let chain = &mut self.chains[chain];
        let flags = if frame.present_ms >= PAUSE_MS || frame.display_ms >= PAUSE_MS {
            chain.past = Past::NONE; // The first frames of a new scene aren't judged against the old one.
            flag::PAUSE
        } else if frame.display_ms > 0.0 {
            chain.past.judge(frame.display_ms, &doubling)
        } else {
            0
        };
        let frame = Frame { flags, ..frame };
        chain.session.add(&frame);
        self.span = widen(self.span, frame.qpc);
        if self.frames.len() >= self.max_frames.max(1) {
            self.frames.drain(..(self.max_frames / 10).max(1));
            self.truncated = true;
        }
        self.frames.push(frame);
    }

    /// Where a swap chain is in the list. A new one may take the place of the one with the fewest frames.
    fn chain(&mut self, address: u64) -> usize {
        if let Some(at) = self.chains.iter().position(|chain| chain.address == address) {
            return at;
        }
        let new = Chain { address, past: Past::NONE, session: Totals::default() };
        if self.chains.len() == MAX_CHAINS {
            let fewest = (0..MAX_CHAINS).min_by_key(|at| self.chains[*at].session.frames).unwrap_or(0);
            self.chains[fewest] = new;
            return fewest;
        }
        self.chains.push(new);
        self.chains.len() - 1
    }

    /// The frames kept for the export and the graphs.
    pub fn frames(&self) -> &[Frame] {
        &self.frames
    }

    /// The oldest frames were dropped to save memory.
    pub fn truncated(&self) -> bool {
        self.truncated
    }

    /// First to last present on any swap chain.
    pub fn session_seconds(&self) -> f64 {
        self.span.map_or(0.0, |(first, last)| (last - first) as f64 / self.frequency as f64)
    }

    /// The whole session, on the swap chain with the most frames; of several, the lowest address.
    pub fn stats(&self) -> Stats {
        self.chains
            .iter()
            .max_by_key(|chain| (chain.session.frames, std::cmp::Reverse(chain.address)))
            .map_or_else(Stats::default, |chain| chain.session.stats(chain.address, self.frequency))
    }

    /// The last `seconds` before the newest frame, on the swap chain that was busiest in them.
    pub fn recent_stats(&self, seconds: f64) -> Stats {
        self.stats_of(self.recent_frames(seconds))
    }

    /// The frames behind `recent_stats`, for the graphs.
    pub fn recent_frames(&self, seconds: f64) -> impl Iterator<Item = &Frame> + Clone {
        let (frames, from) = self.recent(seconds);
        let mut counts: BTreeMap<u64, usize> = BTreeMap::new();
        for frame in frames.iter().filter(|f| f.qpc >= from) {
            *counts.entry(frame.swap_chain).or_default() += 1;
        }
        let busiest = counts.into_iter().rev().max_by_key(|(_, count)| *count).map(|(chain, _)| chain);
        frames.iter().filter(move |f| f.qpc >= from && Some(f.swap_chain) == busiest)
    }

    /// The end of the list that holds every frame of the last `seconds`, and the time they start at.
    fn recent(&self, seconds: f64) -> (&[Frame], u64) {
        const LATE: usize = 512;
        const OLD_IN_A_ROW: usize = 16;
        let newest = self.frames.iter().rev().take(LATE).map(|f| f.qpc).max().unwrap_or(0);
        let from = newest.saturating_sub((seconds * self.frequency as f64) as u64);
        // Frames arrive almost in order: one is held back until the next one is shown, and swap chains take turns. So
        // the search goes a second further back, and an old frame between newer ones doesn't end it.
        let stop = from.saturating_sub(self.frequency);
        let mut old = 0;
        let start = self.frames.iter().rposition(|f| {
            old = if f.qpc < stop { old + 1 } else { 0 };
            old == OLD_IN_A_ROW
        });
        (&self.frames[start.unwrap_or(0)..], from)
    }

    /// Of frames that are all on one swap chain.
    fn stats_of<'a>(&self, frames: impl Iterator<Item = &'a Frame>) -> Stats {
        let mut totals = Totals::<Vec<f32>>::default();
        let mut swap_chain = 0;
        for frame in frames {
            swap_chain = frame.swap_chain;
            totals.add(frame);
        }
        totals.stats(swap_chain, self.frequency)
    }

    fn stats_between(&self, time: RangeInclusive<u64>, chain: u64) -> Stats {
        self.stats_of(self.frames.iter().filter(|f| f.swap_chain == chain && time.contains(&f.qpc)))
    }
}

/// 12345 -> "12,345".
fn grouped(value: usize) -> String {
    let digits = value.to_string();
    let mut out = String::new();
    for (i, digit) in digits.chars().enumerate() {
        if i > 0 && (digits.len() - i).is_multiple_of(3) {
            out.push(',');
        }
        out.push(digit);
    }
    out
}

impl Stats {
    fn risk_name(&self) -> &'static str {
        self.flicker_risk.map_or("UNKNOWN", FlickerRisk::name)
    }

    /// "2 (9.4 s)", or "0".
    fn pause_text(&self) -> String {
        if self.pauses > 0 { format!("{} ({:.1} s)", self.pauses, self.pause_seconds) } else { "0".into() }
    }

    /// The report's block. Lines of about 36 letters, so two of them fit side by side.
    pub fn report(&self, title: &str, generated: &Summary) -> String {
        let s = self;
        if s.frames == 0 {
            return format!("{title}\nNo frames yet.");
        }
        let mut out = format!("{title}\nFrames: {} in {:.1} s", grouped(s.frames), s.seconds);
        if s.dropped > 0 {
            let _ = write!(out, " ({} dropped)", grouped(s.dropped));
        }
        let _ = write!(out, "\nAverage: {:.1} fps ({:.2} ms)", s.avg_fps, s.avg_ms);
        if generated.samples > 0 {
            out.push_str("\nReal / generated FPS: ");
            if !generated.found {
                out.push_str("nothing that generates frames was found");
            } else if generated.rates.is_none() {
                out.push_str("can't be told apart in this game");
            } else {
                out.push_str(&generated.text());
                if generated.generating_pct > 0.0 {
                    let _ = write!(out, " ({:.0}% of the time)", generated.generating_pct);
                }
            }
        }
        let _ = write!(out, "\n1% / 0.1% low: {:.1} / {:.1} fps", s.low1_fps, s.low01_fps);
        let _ = write!(out, "\nFrame time p99: {:.2} ms (max {:.1})", s.p99_ms, s.max_ms);
        if s.display_intervals == 0 {
            out.push_str("\nDisplay timing: not reported yet");
            return out;
        }
        let _ = write!(out, "\nDisplay: {:.1} Hz, jitter ±{:.2} ms", s.avg_display_hz, s.display_jitter_ms);
        if s.rated > 0 {
            let _ = write!(out, "\nFlatness: {:.1}% within ±0.5 ms", s.flatness_pct);
        } else {
            out.push_str("\nFlatness: not rated yet");
        }
        let _ = write!(out, "\nSpikes {} · Swings {} · LFC {}", s.spikes, s.swings, s.lfc_crossings);
        let _ = write!(out, "\nUneven pacing {} · Pauses {}", s.uneven_episodes, s.pause_text());
        let _ = write!(out, "\nIn LFC {:.1}% · Below 80 Hz {:.1}%", s.lfc_time_pct, s.low_rate_time_pct);
        let _ = write!(out, "\nFlicker risk: {} ({}/100)", s.risk_name(), s.flicker_score);
        out
    }

    /// The Analyzer's table: always the same rows, with a dash where a value is unknown.
    pub fn rows(&self, generated: &Summary) -> [(&'static str, String); 13] {
        let s = self;
        let any = s.frames > 0;
        let display = any && s.display_intervals > 0;
        let rated = display && s.rated > 0;
        let when = |known: bool, text: String| if known { text } else { "—".into() };
        [
            ("Frames", when(any, format!("{} in {:.1} s", grouped(s.frames), s.seconds))),
            ("Dropped", when(any, grouped(s.dropped))),
            ("Average", when(any, format!("{:.1} fps", s.avg_fps))),
            ("Real / generated FPS", when(any, generated.text())),
            ("1% / 0.1% low", when(any, format!("{:.1} / {:.1}", s.low1_fps, s.low01_fps))),
            ("Frame time p99 / max", when(any, format!("{:.2} / {:.1} ms", s.p99_ms, s.max_ms))),
            ("Display rate", when(display, format!("{:.1} Hz", s.avg_display_hz))),
            ("Display jitter", when(display, format!("±{:.2} ms", s.display_jitter_ms))),
            ("Flatness (±0.5 ms)", when(rated, format!("{:.1}%", s.flatness_pct))),
            ("Spikes / swings / LFC", when(display, format!("{} / {} / {}", s.spikes, s.swings, s.lfc_crossings))),
            ("Uneven pacing / pauses", when(display, format!("{} / {}", s.uneven_episodes, s.pause_text()))),
            ("In LFC / below 80 Hz", when(display, format!("{:.1}% / {:.1}%", s.lfc_time_pct, s.low_rate_time_pct))),
            ("Flicker risk", when(display, format!("{} ({}/100)", s.risk_name(), s.flicker_score))),
        ]
    }
}

fn csv_field(value: &str) -> String {
    if value.contains([',', '"', '\r', '\n']) { format!("\"{}\"", value.replace('"', "\"\"")) } else { value.into() }
}

/// The frames as CSV, with PresentMon's column names where the value is the same. RealFps and GeneratedFps are the
/// readings of the second the frame is in, not a label for the frame.
pub fn write_csv(
    out: &mut impl io::Write,
    analyzer: &Analyzer,
    application: &str,
    process_id: u32,
    readings: &History,
) -> io::Result<()> {
    out.write_all(
        b"Application,ProcessID,SwapChainAddress,TimeInQPC,TimeInSeconds,MsBetweenPresents,MsBetweenDisplayChange,\
          MsUntilDisplayed,Dropped,Rated,Flat,Spike,RateSwing,LFC,LFCCrossing,BelowLowRate,Pause,UnevenStart,RealFps,\
          GeneratedFps\n",
    )?;
    let (frames, frequency) = (analyzer.frames(), analyzer.frequency());
    let first = frames.iter().map(|f| f.qpc).min().unwrap_or(0);
    let application = csv_field(application);
    for f in frames {
        let seconds = (f.qpc - first) as f64 / frequency as f64;
        write!(out, "{application},{process_id},{:#X},{},{seconds:.6},{:.4}", f.swap_chain, f.qpc, f.present_ms)?;
        for ms in [f.display_ms, f.until_displayed_ms] {
            if ms > 0.0 { write!(out, ",{ms:.4}")? } else { out.write_all(b",NA")? }
        }
        out.write_all(if f.shown() { b",0" } else { b",1" })?;
        for bit in 0..9 {
            out.write_all(if f.has(1 << bit) { b",1" } else { b",0" })?;
        }
        match readings.at(f.qpc, frequency).and_then(|reading| reading.rates) {
            Some(rates) => writeln!(out, ",{:.1},{:.1}", rates.real_fps, rates.generated_fps())?,
            None => out.write_all(b",NA,NA\n")?,
        }
    }
    Ok(())
}

/// sessions.csv: one row per session.
pub const SESSION_LOG_HEADER: &str = "Started,Application,ProcessID,Seconds,Frames,NotDisplayed,AvgFps,Low1PctFps,\
    Low01PctFps,P99FrameTimeMs,MaxFrameTimeMs,AvgDisplayHz,DisplayJitterMs,FlatnessPct,Spikes,RateSwings,LfcCrossings,\
    LfcTimePct,Below80HzTimePct,FlickerScore,FlickerRisk,Truncated,UnevenPacing,Pauses,PauseSeconds,RealFps,\
    GeneratedFps,FrameGenTimePct\n";

/// Its row for a session. `started`: "2026-11-05 21:14:03", local time.
pub fn session_log_row(
    started: &str,
    application: &str,
    process_id: u32,
    truncated: bool,
    s: &Stats,
    generated: &Summary,
) -> String {
    let mut out = format!("{},{},{process_id}", csv_field(started), csv_field(application));
    let _ = write!(out, ",{:.1},{},{}", s.seconds, s.frames, s.dropped);
    let _ = write!(out, ",{:.2},{:.2},{:.2},{:.3},{:.3}", s.avg_fps, s.low1_fps, s.low01_fps, s.p99_ms, s.max_ms);
    let _ = write!(out, ",{:.2},{:.3},{:.2}", s.avg_display_hz, s.display_jitter_ms, s.flatness_pct);
    let _ = write!(out, ",{},{},{}", s.spikes, s.swings, s.lfc_crossings);
    let _ = write!(out, ",{:.2},{:.2},{},{}", s.lfc_time_pct, s.low_rate_time_pct, s.flicker_score, s.risk_name());
    let _ = write!(out, ",{},{},{},{:.1}", u8::from(truncated), s.uneven_episodes, s.pauses, s.pause_seconds);
    match generated.rates {
        Some(rates) => {
            let _ =
                writeln!(out, ",{:.1},{:.1},{:.1}", rates.real_fps, rates.generated_fps(), generated.generating_pct);
        }
        None => out.push_str(",NA,NA,NA\n"),
    }
    out
}

/// Reads a PresentMon 2.x console CSV recorded with --qpc_time. The error is for the user.
pub fn read_present_mon(csv: &str) -> Result<Vec<Frame>, &'static str> {
    // A quoted field may hold commas; the ones read here never hold quotes.
    fn fields(line: &str) -> impl Iterator<Item = &str> {
        let mut quoted = false;
        let split = line.split(move |c| {
            quoted ^= c == '"';
            c == ',' && !quoted
        });
        split.map(|field| field.trim_matches('"'))
    }
    // "NA", empty or broken: not measured.
    fn ms(text: &str) -> f32 {
        text.parse().ok().filter(|ms: &f32| ms.is_finite() && *ms > 0.0).unwrap_or(0.0)
    }
    let mut lines = csv.strip_prefix('\u{FEFF}').unwrap_or(csv).lines();
    let header: Vec<&str> = fields(lines.next().ok_or("The PresentMon file is empty.")?).collect();
    let column = |name: &str| header.iter().position(|field| field.eq_ignore_ascii_case(name));
    let qpc = column("TimeInQPC")
        .or_else(|| column("CPUStartQPC"))
        .ok_or("The PresentMon file has no QPC time column. Record it with --qpc_time.")?;
    let others = ["SwapChainAddress", "MsBetweenPresents", "MsBetweenDisplayChange", "MsUntilDisplayed"].map(column);
    let [Some(chain), Some(present), Some(display), Some(until)] = others else {
        return Err("The PresentMon file is missing SwapChainAddress, MsBetweenPresents, MsBetweenDisplayChange or \
                    MsUntilDisplayed. Record it with PresentMon 2.x default metrics (no --v1_metrics or --v2_metrics).");
    };
    let mut frames = Vec::new();
    let mut row: Vec<&str> = Vec::new();
    for line in lines {
        row.clear();
        row.extend(fields(line));
        let [Some(qpc), Some(chain), Some(present), Some(display), Some(until)] =
            [qpc, chain, present, display, until].map(|at| row.get(at))
        else {
            continue;
        };
        let Some(qpc) = qpc.parse().ok().filter(|qpc: &u64| *qpc > 0) else { continue };
        let chain = chain.strip_prefix("0x").map_or_else(|| chain.parse(), |hex| u64::from_str_radix(hex, 16));
        frames.push(Frame {
            qpc,
            swap_chain: chain.unwrap_or(0),
            present_ms: ms(present),
            display_ms: ms(display),
            until_displayed_ms: ms(until),
            flags: 0,
        });
    }
    if frames.is_empty() {
        return Err("The PresentMon file has no frames. Was the game running and in front during the capture?");
    }
    Ok(frames)
}

/// Compares Flatline's own frames with a PresentMon recording of the same run, over exactly the time and swap chain it
/// covers: whether they agree, and the report.
pub fn compare_with_present_mon(ours: &Analyzer, present_mon: &[Frame]) -> (bool, String) {
    let mut reference = Analyzer::new(ours.frequency, 0.0);
    reference.doubling = ours.doubling;
    reference.max_frames = usize::MAX;
    present_mon.iter().for_each(|frame| reference.add(*frame));
    let chain = reference.stats().swap_chain;
    let time = present_mon.iter().filter(|f| f.swap_chain == chain).fold(None, |span, f| widen(span, f.qpc));
    let Some((first, last)) = time else {
        return (false, "PresentMon recorded no frames for this game, so there is nothing to compare.".into());
    };
    let theirs = reference.stats_between(first..=last, chain);
    let ours = ours.stats_between(first..=last, chain);
    if ours.frames == 0 {
        let text =
            "Flatline has no frames for the time and swap chain PresentMon recorded, so there is nothing to compare.";
        return (false, text.into());
    }

    let mut rows = String::new();
    // Writes one line of the report; true when the difference is within the tolerance.
    let mut row = |name: &str, ours: f64, theirs: f64, text: &dyn Fn(f64) -> String, tolerance: f64| {
        let diff = match (ours, theirs) {
            (0.0, 0.0) => 0.0,
            (_, 0.0) => 100.0,
            _ => (ours - theirs) / theirs * 100.0,
        };
        let sign = if diff >= 0.0 { '+' } else { '−' };
        let _ = write!(rows, "\n{name}: {} vs {} ({sign}{:.2}%)", text(ours), text(theirs), diff.abs());
        diff.abs() <= tolerance
    };
    let matches = [
        row("Frames", ours.frames as f64, theirs.frames as f64, &|v| grouped(v as usize), 1.0),
        row("Average fps", ours.avg_fps, theirs.avg_fps, &|v| format!("{v:.2}"), 0.5),
        row("Display rate", ours.avg_display_hz, theirs.avg_display_hz, &|v| format!("{v:.2} Hz"), 0.5),
        row("p99 frame time", ours.p99_ms, theirs.p99_ms, &|v| format!("{v:.3} ms"), 2.0),
        row("p99 display", ours.p99_display_ms, theirs.p99_display_ms, &|v| format!("{v:.3} ms"), 2.0),
    ] == [true; 5];
    let verdict =
        if matches { "MATCH: Flatline and PresentMon agree" } else { "DIFFERENT: Flatline and PresentMon disagree" };
    let report = format!(
        "{verdict}\nSame {:.1} s run, swap chain {:#X}.\nValues are Flatline vs PresentMon.\n{rows}\nFlatness: {:.1}% vs \
         {:.1}%\n\nTolerance: frames 1%, averages 0.5%, p99 2%.",
        theirs.seconds, theirs.swap_chain, ours.flatness_pct, theirs.flatness_pct
    );
    (matches, report)
}
