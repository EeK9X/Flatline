//! Frame times from Windows' event trace, read by FlatlineTrace.dll (Intel PresentMon; `native/trace_api.cpp`).
//!
//! The file is loaded when the first game shows up. The trace runs only while there is a game to watch, on a thread of
//! its own inside the DLL; everything here is called from the engine's thread.

use appkit::sys::{self, Wide, from_wide};
use flatline_core::frame_gen::{Event, EventKind};
use flatline_core::frames::Frame;
use flatline_core::latency::{METRICS, Metric, Sample};
use flatline_core::trace_loss::Loss;
use std::marker::PhantomData;
use std::time::{Duration, Instant};
use windows::Win32::Foundation::HMODULE;
use windows::Win32::System::LibraryLoader::{GetProcAddress, LOAD_LIBRARY_SEARCH_SYSTEM32, LoadLibraryExW};
use windows::core::s;

pub const FILE: &str = "FlatlineTrace.dll";
const REVIVE_EVERY: Duration = Duration::from_secs(10);

#[derive(Clone, Copy, Debug, Default, PartialEq, Eq)]
pub enum State {
    #[default]
    Stopped,
    Starting,
    Running,
    /// Windows wants administrator rights for it.
    Denied,
    Failed,
    /// FlatlineTrace.dll isn't there, or isn't ours.
    Missing,
}

/// How the game's picture gets to the display, seen in the last 3 seconds.
#[derive(Clone, Debug, Default, PartialEq)]
pub struct Path {
    pub state: State,
    pub error: u32,
    pub runtime: String,
    pub model: String,
    /// The size the game presents at.
    pub size: Option<(i32, i32)>,
    /// Whether a multiplane overlay shows it; None: not known.
    pub mpo: Option<bool>,
}

/// Everything since the last call.
#[derive(Default)]
pub struct Batch {
    /// Ticks per second of every `qpc`; 0: no trace.
    pub frequency: u64,
    pub frames: Vec<Frame>,
    pub latency: Vec<Sample>,
    pub gen_events: Vec<Event>,
    pub system: Vec<System>,
    pub loss: Loss,
    /// The game has sent NVIDIA Reflex markers.
    pub reflex: bool,
}

/// Something else that happened on the PC.
#[derive(Clone, Debug, PartialEq, Eq)]
pub enum System {
    Started {
        pid: u32,
        exe: String,
    },
    Stopped {
        pid: u32,
    },
    /// The game loaded a DLL. The name can be empty.
    Loaded {
        pid: u32,
        file: String,
    },
}

/// The layouts in `native/trace_api.cpp`.
mod raw {
    #[repr(C)]
    pub struct Path {
        pub state: u32,
        pub error: u32,
        pub width: i32,
        pub height: i32,
        pub measured: u32,
        pub mpo: u32,
        pub mpo_known: u32,
        pub fresh: u32,
        pub runtime: [u16; 32],
        pub model: [u16; 64],
    }

    #[repr(C)]
    pub struct Frame {
        pub qpc: u64,
        pub chain: u64,
        pub present_ms: f32,
        pub display_ms: f32,
        pub until_displayed_ms: f32,
        unused: f32,
    }

    #[repr(C)]
    pub struct Latency {
        pub qpc: u64,
        pub frame_ms: f32,
        pub ms: [f32; super::METRICS],
    }

    #[repr(C)]
    pub struct Gen {
        pub qpc: u64,
        pub value: u64,
        pub kind: u32,
        unused: u32,
    }

    #[repr(C)]
    pub struct System {
        pub kind: u32,
        pub pid: u32,
        pub name: [u16; 120],
    }

    #[repr(C)]
    pub struct Batch {
        pub frequency: u64,
        pub frames: *const Frame,
        pub latency: *const Latency,
        pub gen_events: *const Gen,
        pub system: *const System,
        pub frame_count: u64,
        pub latency_count: u64,
        pub gen_count: u64,
        pub system_count: u64,
        pub lost_events: u64,
        pub lost_buffers: u64,
        pub loss_read: u32,
        pub reflex: u32,
    }
}

struct Api {
    start: extern "C" fn() -> i32,
    stop: extern "C" fn(),
    target: extern "C" fn(u32),
    companion: extern "C" fn(u32),
    input: extern "C" fn(i32),
    ended: extern "C" fn() -> i32,
    cpu: extern "C" fn() -> u64,
    path: unsafe extern "C" fn(*mut raw::Path),
    take: unsafe extern "C" fn(*mut raw::Batch),
}

impl Api {
    fn load() -> Option<Api> {
        let file = Wide::new(sys::exe_path().with_file_name(FILE));
        // SAFETY: a file of ours next to the program; what it needs itself comes from Windows' folder only. It is never
        // unloaded, so the functions stay valid. Each type matches the function of that name in trace_api.cpp.
        unsafe {
            let dll: HMODULE = LoadLibraryExW(file.p(), None, LOAD_LIBRARY_SEARCH_SYSTEM32).ok()?;
            macro_rules! f {
                ($name:literal) => {
                    std::mem::transmute(GetProcAddress(dll, s!($name))?)
                };
            }
            Some(Api {
                start: f!("flatline_trace_start"),
                stop: f!("flatline_trace_stop"),
                target: f!("flatline_trace_target"),
                companion: f!("flatline_trace_companion"),
                input: f!("flatline_trace_input"),
                ended: f!("flatline_trace_ended"),
                cpu: f!("flatline_trace_cpu"),
                path: f!("flatline_trace_path"),
                take: f!("flatline_trace_take"),
            })
        }
    }
}

/// The list a call handed out. Read before the next call only.
///
/// # Safety
/// `at` must be null or point to `len` values.
unsafe fn list<'a, T>(at: *const T, len: u64) -> &'a [T] {
    // SAFETY: as promised above.
    if at.is_null() { &[] } else { unsafe { std::slice::from_raw_parts(at, len as usize) } }
}

#[derive(Default)]
pub struct Trace {
    api: Option<Api>,
    missing: bool,
    target: u32,
    companion: u32,
    input: bool,
    /// When it last had to be started again.
    revived: Option<Instant>,
    /// Stays on the engine's thread: the DLL hands out lists that the next call changes.
    _one_thread: PhantomData<*const ()>,
}

impl Trace {
    /// The game to watch; 0 stops the trace.
    pub fn set_target(&mut self, pid: u32) {
        if pid == self.target {
            return;
        }
        if self.api.is_none() && !self.missing && pid != 0 {
            self.api = Api::load();
            self.missing = self.api.is_none();
            if let Some(api) = &self.api {
                (api.input)(self.input.into());
                (api.companion)(self.companion);
                (api.start)();
            }
        }
        self.target = pid;
        if let Some(api) = &self.api {
            (api.target)(pid);
        }
    }

    /// A program that shows the game's frames with more in between (Lossless Scaling); 0: none.
    pub fn set_companion(&mut self, pid: u32) {
        if pid != self.companion {
            self.companion = pid;
            if let Some(api) = &self.api {
                (api.companion)(pid);
            }
        }
    }

    /// Also measures from mouse and keyboard to the screen. A change starts the trace again.
    pub fn set_input(&mut self, on: bool) {
        if on != self.input {
            self.input = on;
            if let Some(api) = &self.api {
                (api.input)(on.into());
            }
        }
    }

    pub fn path(&self) -> Path {
        let Some(api) = &self.api else {
            return Path { state: if self.missing { State::Missing } else { State::Stopped }, ..Path::default() };
        };
        let mut raw = std::mem::MaybeUninit::<raw::Path>::zeroed();
        // SAFETY: all zeros is a valid value, and the function fills it.
        let raw = unsafe {
            (api.path)(raw.as_mut_ptr());
            raw.assume_init()
        };
        Path {
            state: match raw.state {
                1 => State::Starting,
                2 => State::Running,
                3 => State::Denied,
                4 => State::Failed,
                _ => State::Stopped,
            },
            error: raw.error,
            runtime: from_wide(&raw.runtime),
            model: from_wide(&raw.model),
            size: (raw.measured != 0).then_some((raw.width, raw.height)),
            mpo: (raw.mpo_known != 0).then_some(raw.mpo != 0),
        }
    }

    pub fn take(&mut self) -> Batch {
        let Some(api) = &self.api else { return Batch::default() };
        // Another program can end any trace. Not over and over, in case it keeps doing that.
        if (api.ended)() != 0 && self.revived.is_none_or(|at| at.elapsed() > REVIVE_EVERY) {
            self.revived = Some(Instant::now());
            (api.target)(0);
            (api.target)(self.target);
        }
        let mut raw = std::mem::MaybeUninit::<raw::Batch>::zeroed();
        // SAFETY: all zeros is a valid value, the function fills it, and its lists are copied before any other call.
        let (raw, frames, latency, gen_events, system) = unsafe {
            (api.take)(raw.as_mut_ptr());
            let raw = raw.assume_init();
            let frames = list(raw.frames, raw.frame_count);
            let latency = list(raw.latency, raw.latency_count);
            let gen_events = list(raw.gen_events, raw.gen_count);
            let system = list(raw.system, raw.system_count);
            (raw, frames, latency, gen_events, system)
        };
        Batch {
            frequency: raw.frequency,
            frames: frames
                .iter()
                .map(|f| Frame {
                    qpc: f.qpc,
                    swap_chain: f.chain,
                    present_ms: f.present_ms,
                    display_ms: f.display_ms,
                    until_displayed_ms: f.until_displayed_ms,
                    flags: 0,
                })
                .collect(),
            latency: latency
                .iter()
                .map(|l| {
                    let mut s = Sample::default();
                    s.qpc = l.qpc;
                    s.frame_ms = l.frame_ms;
                    for (metric, ms) in Metric::ALL.into_iter().zip(l.ms) {
                        s.set(metric, ms.into());
                    }
                    s
                })
                .collect(),
            gen_events: gen_events
                .iter()
                .filter_map(|e| {
                    let kind = match e.kind {
                        0 => EventKind::MarkerSimulation,
                        1 => EventKind::MarkerRender,
                        2 => EventKind::MarkerPresent,
                        3 => EventKind::TypedPresent,
                        4 => EventKind::DriverFrame,
                        5 => EventKind::OtherPresent,
                        _ => return None,
                    };
                    Some(Event { qpc: e.qpc, value: e.value, kind })
                })
                .collect(),
            system: system
                .iter()
                .map(|e| match e.kind {
                    0 => System::Started { pid: e.pid, exe: from_wide(&e.name) },
                    1 => System::Stopped { pid: e.pid },
                    _ => System::Loaded { pid: e.pid, file: from_wide(&e.name) },
                })
                .collect(),
            loss: Loss { events: raw.lost_events, buffers: raw.lost_buffers, read: raw.loss_read != 0 },
            reflex: raw.reflex != 0,
        }
    }

    /// CPU time the trace has used, in units of 100 ns.
    pub fn cpu_time(&self) -> u64 {
        self.api.as_ref().map_or(0, |api| (api.cpu)())
    }
}

impl Drop for Trace {
    fn drop(&mut self) {
        if let Some(api) = &self.api {
            (api.stop)();
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::process::Command;

    /// Needs Windows' own event trace, administrator rights, the DLL and `play_game`: run on CI.
    #[test]
    #[ignore]
    fn measures_a_program_that_presents_120_times_a_second() {
        let game = sys::exe_path().with_file_name("play_game.exe");
        let mut game = Command::new(game).arg("x").spawn().expect("play_game");
        let mut trace = Trace::default();
        trace.set_target(game.id());
        let mut frames = Vec::new();
        let mut frequency = 0;
        let start = Instant::now();
        while start.elapsed() < Duration::from_secs(8) {
            std::thread::sleep(Duration::from_millis(100));
            let batch = trace.take();
            frequency = batch.frequency.max(frequency);
            frames.extend(batch.frames);
        }
        let path = trace.path();
        // Another program ends the trace: it comes back.
        let ended = Command::new("logman").args(["stop", "FlatlineRust.Presentation.v1", "-ets"]).status();
        assert!(ended.is_ok_and(|s| s.success()));
        std::thread::sleep(Duration::from_secs(1));
        trace.take();
        std::thread::sleep(Duration::from_secs(3));
        let again = trace.take().frames.len();
        let system = {
            trace.set_target(0);
            trace.path().state
        };
        game.kill().expect("stop play_game");
        _ = game.wait();
        println!("{} frames, then {again}, {path:?}", frames.len());
        assert!(again > 60);
        assert_eq!(path.state, State::Running);
        assert_eq!(system, State::Stopped);
        // Which way its frames take isn't known there: without a graphics card, Windows doesn't say.
        assert!(frames.windows(2).all(|f| f[0].qpc < f[1].qpc));
        let seconds = (frames[frames.len() - 1].qpc - frames[0].qpc) as f64 / frequency as f64;
        let fps = (frames.len() - 1) as f64 / seconds;
        assert!((fps - 120.0).abs() < 6.0, "{fps}");
    }
}
