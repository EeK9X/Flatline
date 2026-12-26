//! One game's measurement, from its first frame until it closes: frame times, latency, generated frames, and the check
//! against Intel PresentMon.

use crate::gamestart;
use crate::probe::{Phosphor, PhosphorStatus};
use crate::trace::Batch;
use crate::win::{self, Handle};
use appkit::sys::{self, Wide, ticks};
use flatline_core::frame_gen::{self, History, Meter, Rates};
use flatline_core::frames::{self, Analyzer, Frame, SESSION_LOG_HEADER, Stats};
use flatline_core::latency::{self, Accumulator, Metric, RECORD_SECONDS, Window};
use flatline_core::text::lower;
use flatline_core::trace_loss::Loss;
use std::io::Write as _;
use std::path::{Path, PathBuf};
use windows::Win32::Foundation::{WAIT_OBJECT_0, WAIT_TIMEOUT};
use windows::Win32::System::Threading::*;
use windows::core::PWSTR;

/// 100 ns, until the trace says otherwise.
const FREQUENCY: u64 = 10_000_000;
/// Over how long FPS and frame time are averaged, and everything else that is live.
const FAST_SECONDS: f64 = 0.5;
pub const LIVE_SECONDS: f64 = 10.0;
/// Shorter sessions aren't logged.
const LOGGED_SECONDS: f64 = 5.0;

pub const LOG: &str = "sessions.csv";
pub const VERIFY_FOLDER: &str = "Verify";
const VERIFY_TRACE: &str = "FlatlineRustVerify";

/// The before and after comparison. With Phosphor in the game, frames sort themselves by its filter being off or on;
/// otherwise the user records 10 seconds of each.
struct Latency {
    window: Window,
    live: latency::Summary,
    sides: [Accumulator; 2],
    /// The side being recorded; it starts with the first frame while the game is in front.
    recording: Option<usize>,
    record_end: u64,
    newest: u64,
    phosphor: Option<Phosphor>,
    phosphor_status: PhosphorStatus,
    phosphor_side: Option<usize>,
    /// Frames right after the filter was switched could be from either side.
    settle: u32,
    tries: u32,
    choice: Option<Metric>,
}

impl Latency {
    fn new(frequency: u64) -> Self {
        Self {
            window: Window::new(frequency),
            live: Default::default(),
            sides: Default::default(),
            recording: None,
            record_end: 0,
            newest: 0,
            phosphor: None,
            phosphor_status: Default::default(),
            phosphor_side: None,
            settle: 0,
            tries: 0,
            choice: None,
        }
    }

    fn clear_comparison(&mut self) {
        self.sides = Default::default();
        self.recording = None;
        self.record_end = 0;
        self.phosphor_side = None;
        self.settle = 0;
    }

    /// A notice for the overlay and how long it shows, in ms.
    fn tick(&mut self, samples: &[latency::Sample], frequency: u64, in_front: bool) -> Option<(String, u64)> {
        samples.iter().for_each(|s| self.window.add(*s));
        self.live = self.window.summary();
        self.choice = latency::osd_choice(&self.live, self.choice);
        if let Some(phosphor) = &self.phosphor {
            self.phosphor_status = phosphor.read()?;
            let side = usize::from(self.phosphor_status.drawing);
            if self.phosphor_side != Some(side) {
                self.phosphor_side = Some(side);
                self.settle = 2;
            } else if self.settle > 0 {
                self.settle -= 1;
            } else {
                samples.iter().for_each(|s| self.sides[side].add(s));
                if side == 1 && !samples.is_empty() && self.phosphor_status.gpu_ms > 0.0 {
                    self.sides[1].add_filter_gpu(self.phosphor_status.gpu_ms.into());
                }
            }
            return None;
        }
        let side = self.recording?;
        if !in_front {
            return None;
        }
        let name = ["before", "after"][side];
        let mut notice = None;
        for s in samples {
            if self.record_end == 0 {
                self.record_end = s.qpc + (RECORD_SECONDS * frequency as f64) as u64;
                notice = Some((format!("Latency: recording {name} for 10 s"), 10_000));
            }
            if s.qpc > self.record_end {
                self.recording = None;
                self.record_end = 0;
                return Some((format!("Latency: {name} recorded"), 3000));
            }
            self.sides[side].add(s);
            self.newest = s.qpc;
        }
        notice
    }

    fn seconds_left(&self, frequency: u64) -> i32 {
        if self.record_end == 0 {
            return RECORD_SECONDS as i32;
        }
        (self.record_end.saturating_sub(self.newest) as f64 / frequency as f64).ceil().min(RECORD_SECONDS) as i32
    }
}

/// What the window shows of the comparison.
#[derive(Clone, Debug, Default, PartialEq)]
pub struct LatencyView {
    pub live: latency::Summary,
    /// Before and after, or filter off and on.
    pub sides: [latency::Summary; 2],
    /// Phosphor sorts the frames.
    pub phosphor: Option<PhosphorStatus>,
    /// The side being recorded and the seconds left; `waiting`: for the game to be in front.
    pub recording: Option<(usize, i32)>,
    pub waiting: bool,
}

struct Verify {
    process: Handle,
    csv: PathBuf,
    started: u64,
}

impl Drop for Verify {
    fn drop(&mut self) {
        // SAFETY: our own program, by the handle from starting it; one that has ended stays as it is.
        unsafe {
            _ = TerminateProcess(self.process.0, 1);
            _ = WaitForSingleObject(self.process.0, 2000);
        }
        // It ends its trace itself only when it finishes.
        gamestart::stop(VERIFY_TRACE);
    }
}

/// The outcome of a check against PresentMon, for a dialog.
#[derive(Clone, Debug, Default, PartialEq, Eq)]
pub struct Verified {
    /// Counts up, so the window shows each one once.
    pub number: u32,
    pub matched: bool,
    pub report: String,
    pub details: String,
    pub folder: Option<PathBuf>,
}

pub struct Session {
    data: PathBuf,
    pub pid: u32,
    pub exe: String,
    /// When, as text.
    pub started: String,
    pub analyzer: Analyzer,
    frequency: u64,
    /// Over the last half second, and the last ten seconds.
    pub fast: Stats,
    pub recent: Stats,
    pub loss: Loss,
    meter: Meter,
    pub rates: Option<Rates>,
    pub history: History,
    latency: Latency,
    verify: Option<Verify>,
    pub verified: Verified,
    /// Takes the place of the Analyzer's status line.
    pub message: String,
}

impl Session {
    pub fn new(data: &Path) -> Self {
        Self {
            data: data.to_owned(),
            pid: 0,
            exe: String::new(),
            started: String::new(),
            analyzer: Analyzer::new(FREQUENCY, 48.0),
            frequency: FREQUENCY,
            fast: Stats::default(),
            recent: Stats::default(),
            loss: Loss::default(),
            meter: Meter::new(FREQUENCY),
            rates: None,
            history: History::default(),
            latency: Latency::new(FREQUENCY),
            verify: None,
            verified: Verified::default(),
            message: String::new(),
        }
    }

    /// Every frame, to a file the user picked.
    pub fn export(&mut self, path: &Path) {
        let written = std::fs::File::create(path).and_then(|file| {
            let mut out = std::io::BufWriter::new(file);
            frames::write_csv(&mut out, &self.analyzer, &self.exe, self.pid, &self.history)?;
            out.flush()
        });
        self.message = match written {
            Ok(()) => format!("Exported {} frames to {}", self.analyzer.frames().len(), path.display()),
            Err(e) => format!("The file couldn't be written: {e}"),
        };
    }

    /// Logs the session that ends, and starts one for `pid` (0: none).
    pub fn switch(&mut self, pid: u32, exe: &str, vrr_min_hz: i32) {
        self.stop_verifying("Verification stopped: the game changed or closed.");
        let data = std::mem::take(&mut self.data);
        self.log(&data);
        let verified = std::mem::take(&mut self.verified);
        let message = std::mem::take(&mut self.message);
        *self = Self { pid, exe: exe.to_owned(), verified, message, ..Self::new(&data) };
        if pid != 0 {
            self.started = win::local_time_text();
            self.analyzer = Analyzer::new(FREQUENCY, vrr_min_hz.into());
        }
    }

    /// Starts over with the same game, without a line in the log for what was measured so far.
    pub fn reset(&mut self, vrr_min_hz: i32) {
        self.stop_verifying("Verification stopped.");
        let verified = std::mem::take(&mut self.verified);
        let (pid, exe) = (self.pid, std::mem::take(&mut self.exe));
        *self = Self { pid, exe, verified, started: win::local_time_text(), ..Self::new(&self.data) };
        self.analyzer = Analyzer::new(FREQUENCY, vrr_min_hz.into());
    }

    fn log(&self, data: &Path) {
        if self.pid == 0 || self.analyzer.session_seconds() < LOGGED_SECONDS {
            return;
        }
        let row = frames::session_log_row(
            &self.started,
            &self.exe,
            self.pid,
            self.analyzer.truncated(),
            &self.analyzer.stats(),
            &self.history.summary(),
        );
        let path = data.join(LOG);
        let header = match std::fs::read(&path) {
            // A log with other columns goes on under a heading of its own.
            Ok(old) => !old.windows(SESSION_LOG_HEADER.len()).any(|part| part == SESSION_LOG_HEADER.as_bytes()),
            Err(_) => true,
        };
        if let Ok(mut file) = std::fs::OpenOptions::new().create(true).append(true).open(path) {
            let text = if header { format!("{SESSION_LOG_HEADER}{row}") } else { row };
            _ = file.write_all(text.as_bytes());
        }
    }

    fn set_frequency(&mut self, frequency: u64, vrr_min_hz: i32) {
        if frequency == 0 || frequency == self.frequency || !self.analyzer.frames().is_empty() {
            return;
        }
        self.frequency = frequency;
        self.analyzer = Analyzer::new(frequency, vrr_min_hz.into());
        self.meter = Meter::new(frequency);
        self.latency.window = Window::new(frequency);
    }

    /// Takes in what the trace has seen since the last call. A notice for the overlay and its time in ms.
    pub fn add(&mut self, batch: &Batch, tick: Tick) -> Option<(String, u64)> {
        self.set_frequency(batch.frequency, tick.vrr_min_hz);
        self.analyzer.set_doubling(tick.display_hz, tick.frame_split);
        self.loss.add(batch.loss);
        for frame in &batch.frames {
            self.analyzer.add(*frame);
            self.meter.add_present(frame.qpc, frame.swap_chain);
        }
        batch.gen_events.iter().for_each(|e| self.meter.add_event(*e));
        // Its block appears with the game's first filtered frame: look once a second, for a minute at most.
        if self.latency.phosphor.is_none() && tick.phosphor && tick.second && self.latency.tries < 60 {
            self.latency.tries += 1;
            self.latency.phosphor = Phosphor::open(self.pid);
            if self.latency.phosphor.is_some() {
                self.latency.clear_comparison();
            }
        }
        let notice = self.latency.tick(&batch.latency, self.frequency, tick.in_front);
        if tick.values {
            self.fast = self.analyzer.recent_stats(FAST_SECONDS);
            self.rates = if tick.show_rates { self.meter.rates(tick.tools) } else { None };
        }
        if tick.recent {
            self.recent = self.analyzer.recent_stats(LIVE_SECONDS);
        }
        // Until the game's DLLs were looked at, nothing says whether frames can be told apart.
        if tick.second
            && tick.looked_inside
            && let Some(newest) = self.meter.newest_present()
        {
            self.history.add(newest, self.meter.rates(tick.tools), tick.tools);
        }
        notice
    }

    /// The last frames, for a graph.
    pub fn graph(&self, seconds: f64) -> Vec<Frame> {
        self.analyzer.recent_frames(seconds).copied().collect()
    }

    pub fn frequency(&self) -> u64 {
        self.frequency
    }

    pub fn generated(&self) -> (frame_gen::Summary, frame_gen::Summary) {
        (self.history.recent(LIVE_SECONDS, self.frequency), self.history.summary())
    }

    // ---- latency ----

    pub fn latency(&self) -> LatencyView {
        let l = &self.latency;
        LatencyView {
            live: l.live,
            sides: [l.sides[0].summary(), l.sides[1].summary()],
            phosphor: l.phosphor.as_ref().map(|_| l.phosphor_status.clone()),
            recording: l.recording.map(|side| (side, l.seconds_left(self.frequency))),
            waiting: l.recording.is_some() && l.record_end == 0,
        }
    }

    /// The overlay's automatic latency row.
    pub fn latency_choice(&self) -> Option<Metric> {
        self.latency.choice
    }

    pub fn record_latency(&mut self, side: usize) {
        if self.latency.phosphor.is_none() && side < 2 {
            self.latency.sides[side] = Accumulator::default();
            self.latency.recording = Some(side);
            self.latency.record_end = 0;
        }
    }

    pub fn clear_latency(&mut self) {
        self.latency.clear_comparison();
    }

    /// Values from before input tracking changed would mix two kinds of frames.
    pub fn input_tracking_changed(&mut self) {
        self.latency.window.clear();
        self.latency.live = Default::default();
        self.latency.choice = None;
        self.latency.clear_comparison();
    }

    pub fn latency_report(&self, tracking: bool) -> String {
        let v = self.latency();
        let mut out = format!("Input latency tracking: {}\n", if tracking { "on" } else { "off" });
        let [a, b] = if let Some(p) = &v.phosphor {
            let filter = if p.drawing { "drawing" } else { "off" };
            out += &format!("Phosphor {} in the game, filter {filter}\n", p.version);
            ["filter off", "filter on"]
        } else {
            ["before", "after"]
        };
        let [before, after] = &v.sides;
        for m in Metric::ALL {
            let text = |s: &latency::Summary| latency::ms_text(s.value(m));
            let change = latency::delta_text(before.value(m), after.value(m));
            out += &format!(
                "{}: now {} · {a} {} · {b} {} · change {change}\n",
                m.name(),
                text(&v.live),
                text(before),
                text(after)
            );
        }
        out += &format!(
            "Frames: {a} {} at {:.1} fps · {b} {} at {:.1} fps\n",
            before.frames, before.fps, after.frames, after.fps
        );
        if after.filter_gpu_ms > 0.0 {
            out += &format!("Filter GPU time: {:.2} ms\n", after.filter_gpu_ms);
        }
        if let Some(note) = latency::fairness_note(before, after) {
            out += &note;
            out.push('\n');
        }
        out
    }

    // ---- the check against PresentMon ----

    pub fn verifying(&self) -> bool {
        self.verify.is_some()
    }

    /// The error is for a dialog.
    pub fn start_verifying(&mut self) -> Result<(), String> {
        if self.verify.is_some() {
            return Err("A verification run is already in progress.".into());
        }
        if self.pid == 0 || self.analyzer.frames().is_empty() {
            return Err("Play the game for a few seconds first, so Flatline is measuring it.".into());
        }
        let folder = sys::exe_path().parent().map(Path::to_owned).unwrap_or_default();
        let is_present_mon = |p: &PathBuf| {
            let name = p.file_name().map(|n| lower(&n.to_string_lossy())).unwrap_or_default();
            name.starts_with("presentmon") && name.ends_with(".exe")
        };
        let found = std::fs::read_dir(folder).ok();
        let Some(tool) = found.and_then(|f| f.flatten().map(|e| e.path()).find(is_present_mon)) else {
            return Err(
                "PresentMon.exe was not found next to Flatline.\n\nUnzip the whole Flatline download into one \
                        folder (it includes PresentMon.exe) and start Flatline from there."
                    .into(),
            );
        };
        let out = self.data.join(VERIFY_FOLDER);
        _ = std::fs::create_dir_all(&out);
        let csv = out.join(format!("presentmon-{}-{}.csv", file_part(&self.exe), win::file_time_stamp()));
        let command = format!(
            "\"{}\" --process_id {} --output_file \"{}\" --qpc_time --timed 60 --terminate_after_timed \
             --no_console_stats --session_name {VERIFY_TRACE} --stop_existing_session",
            tool.display(),
            self.pid,
            csv.display()
        );
        let process = run_hidden(&command, &out)
            .map_err(|e| format!("PresentMon could not be started (error {}).", e.code().0 & 0xFFFF))?;
        self.verify = Some(Verify { process, csv, started: ticks() });
        self.message = "Verifying against PresentMon: switch back to the game and keep playing for 60 seconds.".into();
        Ok(())
    }

    fn stop_verifying(&mut self, why: &str) {
        if self.verify.take().is_some() {
            self.message = why.into();
        }
    }

    /// Once a tick. True when a check has finished.
    pub fn check_verification(&mut self) -> bool {
        let Some(v) = &self.verify else { return false };
        let seconds = (ticks() - v.started) / 1000;
        // SAFETY: asks about a handle we hold.
        let wait = unsafe { WaitForSingleObject(v.process.0, 0) };
        if wait == WAIT_TIMEOUT {
            if seconds > 120 {
                self.stop_verifying("Verification stopped: PresentMon did not finish within two minutes.");
            } else if seconds < 60 {
                self.message = format!("Verifying against PresentMon: keep playing, {} s left.", 60 - seconds);
            } else {
                self.message = "Verifying against PresentMon: comparing results…".into();
            }
            return false;
        }
        let mut code = 0;
        if wait == WAIT_OBJECT_0 {
            // SAFETY: writes one number.
            unsafe { _ = GetExitCodeProcess(v.process.0, &mut code) };
        }
        let csv = v.csv.clone();
        self.verify = None;
        self.finish_verifying(&csv, code);
        true
    }

    fn finish_verifying(&mut self, csv: &Path, code: u32) {
        let number = self.verified.number + 1;
        let Some(csv) = newest_with_stem(csv) else {
            let report = format!(
                "PresentMon finished (exit code {code}) but wrote no CSV file.\n\n\
                 Make sure the game stayed open for the whole minute, then try again."
            );
            self.verified = Verified { number, report, ..Verified::default() };
            self.message = "Verification finished. Open Flatline to see the result.".into();
            return;
        };
        let read = std::fs::read(&csv).map_err(|_| "the file can't be opened");
        let frames = read.and_then(|bytes| frames::read_present_mon(&String::from_utf8_lossy(&bytes)));
        let (matched, report) = match frames {
            Ok(frames) => frames::compare_with_present_mon(&self.analyzer, &frames),
            Err(e) => (false, format!("Could not read PresentMon's results: {e}")),
        };
        let text = csv.with_extension("txt");
        _ = std::fs::write(&text, format!("{report}\r\n"));
        self.message = if matched {
            "Verification finished: MATCH. Flatline agrees with PresentMon."
        } else {
            "Verification finished. Open Flatline to see the result."
        }
        .into();
        self.verified = Verified {
            number,
            matched,
            report,
            details: format!("PresentMon data: {}\nThis report: {}", csv.display(), text.display()),
            folder: csv.parent().map(Path::to_owned),
        };
    }
}

/// What the engine knows at a tick.
#[derive(Clone, Copy, Debug, Default)]
pub struct Tick {
    pub vrr_min_hz: i32,
    /// The display's rate with G-SYNC; 0: unknown.
    pub display_hz: f64,
    pub frame_split: u32,
    /// `frame_gen::tool` bits.
    pub tools: u32,
    pub looked_inside: bool,
    pub phosphor: bool,
    pub show_rates: bool,
    pub in_front: bool,
    /// What is due: the values over half a second, those over ten seconds, and what happens once a second.
    pub values: bool,
    pub recent: bool,
    pub second: bool,
}

/// A name that can be part of a file name.
pub fn file_part(name: &str) -> String {
    if name.is_empty() {
        return "game".into();
    }
    name.replace(|c: char| c < ' ' || "<>:\"/\\|?*".contains(c), "_")
}

/// PresentMon may add something to the name it was given.
fn newest_with_stem(csv: &Path) -> Option<PathBuf> {
    if csv.is_file() {
        return Some(csv.to_owned());
    }
    let stem = csv.file_stem()?.to_string_lossy().into_owned();
    let files = std::fs::read_dir(csv.parent()?).ok()?.flatten().filter(|e| {
        let name = e.file_name().to_string_lossy().into_owned();
        name.starts_with(&stem) && name.ends_with(".csv")
    });
    files.max_by_key(|e| e.metadata().and_then(|m| m.modified()).ok()).map(|e| e.path())
}

fn run_hidden(command: &str, folder: &Path) -> windows::core::Result<Handle> {
    let mut command: Vec<u16> = command.encode_utf16().chain([0]).collect();
    let folder = Wide::new(folder);
    let startup = STARTUPINFOW { cb: size_of::<STARTUPINFOW>() as u32, ..Default::default() };
    let mut started = PROCESS_INFORMATION::default();
    // SAFETY: the texts end in a zero and live through the call; both handles are closed by Handle.
    unsafe {
        let line = Some(PWSTR(command.as_mut_ptr()));
        CreateProcessW(None, line, None, None, false, CREATE_NO_WINDOW, None, folder.p(), &startup, &mut started)?;
    }
    drop(Handle(started.hThread));
    Ok(Handle(started.hProcess))
}

#[cfg(test)]
mod tests {
    use super::*;

    fn frames(from: u64, count: u64, ms: u64) -> Vec<Frame> {
        (0..count)
            .map(|i| Frame {
                qpc: from + i * ms * 10_000,
                swap_chain: 1,
                present_ms: ms as f32,
                display_ms: ms as f32,
                until_displayed_ms: 20.0,
                flags: 0,
            })
            .collect()
    }

    fn tick() -> Tick {
        Tick { vrr_min_hz: 48, values: true, recent: true, second: true, in_front: true, ..Tick::default() }
    }

    /// Needs administrator rights and a trace to end: run on CI.
    #[test]
    #[ignore]
    fn a_stopped_check_leaves_no_trace_running() {
        let run = |args: &str| std::process::Command::new("logman").args(args.split(' ')).status().unwrap().success();
        assert!(run(&format!("start {VERIFY_TRACE} -p Microsoft-Windows-Kernel-Process -rt -ets")));
        assert!(run(&format!("query {VERIFY_TRACE} -ets")));
        let process = run_hidden("ping -n 60 127.0.0.1", Path::new("C:\\")).unwrap();
        drop(Verify { process, csv: PathBuf::new(), started: 0 });
        assert!(!run(&format!("query {VERIFY_TRACE} -ets")));
    }

    #[test]
    fn a_session_of_five_seconds_gets_a_line() {
        let data = std::env::temp_dir().join(format!("flatline-session-{}", std::process::id()));
        std::fs::create_dir_all(&data).unwrap();
        let mut s = Session::new(&data);
        s.switch(7, "game.exe", 48);
        s.add(&Batch { frequency: FREQUENCY, frames: frames(1, 700, 10), ..Batch::default() }, tick());
        assert!((s.fast.avg_fps - 100.0).abs() < 0.1, "{:?}", s.fast);
        s.switch(8, "other.exe", 48);
        s.add(&Batch { frequency: FREQUENCY, frames: frames(1, 100, 10), ..Batch::default() }, tick());
        s.switch(0, "", 48);
        s.switch(7, "game.exe", 48);
        s.add(&Batch { frequency: FREQUENCY, frames: frames(1, 700, 10), ..Batch::default() }, tick());
        s.switch(0, "", 48);
        let log = std::fs::read_to_string(data.join(LOG)).unwrap();
        let lines: Vec<_> = log.lines().collect();
        assert_eq!(lines.len(), 3, "{log}");
        assert!(lines[0].starts_with("Started,") && lines[1].contains(",game.exe,7,"));
        std::fs::remove_dir_all(data).unwrap();
    }

    #[test]
    fn a_latency_recording_waits_for_the_game_and_ends_by_itself() {
        let mut s = Session::new(Path::new("."));
        s.pid = 7;
        s.record_latency(1);
        let batch = |from: u64, count: u64| {
            let samples = (0..count).map(|i| {
                let mut one = latency::Sample::default();
                (one.qpc, one.frame_ms) = (from + i * 100_000, 10.0);
                one.set(Metric::Render, 25.0);
                one
            });
            Batch { frequency: FREQUENCY, latency: samples.collect(), ..Batch::default() }
        };
        assert!(s.add(&batch(1000, 100), Tick { in_front: false, ..tick() }).is_none());
        assert!(s.latency().waiting);
        let (text, _) = s.add(&batch(10_000_000, 100), tick()).unwrap();
        assert_eq!(text, "Latency: recording after for 10 s");
        assert!(!s.latency().waiting);
        let (text, _) = s.add(&batch(20_000_000, 1000), tick()).unwrap();
        assert_eq!(text, "Latency: after recorded");
        let view = s.latency();
        assert_eq!(view.recording, None);
        assert_eq!(view.sides[0].frames, 0);
        assert!(view.sides[1].frames > 900);
        s.pid = 0;
    }

    #[test]
    fn names_fit_in_a_file_name() {
        assert_eq!(file_part("a:b?.exe"), "a_b_.exe");
        assert_eq!(file_part(""), "game");
    }
}
