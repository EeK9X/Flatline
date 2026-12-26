//! Tells the engine about every program that starts, from Windows' process events, so Flatline can join a game before
//! it sets up its graphics. Runs only while a saved game needs that.

use appkit::sys;
use std::ffi::c_void;
use std::thread::JoinHandle;
use windows::Win32::Foundation::{ERROR_SUCCESS, HWND};
use windows::Win32::System::Diagnostics::Etw::*;
use windows::core::{GUID, PWSTR};

/// Another name than the normal version's: each ends only its own leftover.
const NAME: &str = "Flatline Rust Game Start Watch";
const NAME_LEN: usize = 40;
/// Microsoft-Windows-Kernel-Process.
const KERNEL_PROCESS: GUID = GUID::from_u128(0x22fb2cd6_0e7b_422b_a0c7_2fad1fd0e716);
const PROCESS_KEYWORD: u64 = 0x10;
const PROCESS_START: u16 = 1;
/// Not in Microsoft's package.
const EVENT_TRACE_USE_MS_FLUSH_TIMER: u32 = 0x10;
const INVALID: PROCESSTRACE_HANDLE = PROCESSTRACE_HANDLE { Value: u64::MAX };

#[repr(C)]
struct Properties {
    p: EVENT_TRACE_PROPERTIES,
    name: [u16; NAME_LEN],
}

impl Properties {
    fn new() -> Self {
        let mut out = Self { p: EVENT_TRACE_PROPERTIES::default(), name: [0; NAME_LEN] };
        out.p.Wnode.BufferSize = size_of::<Self>() as u32;
        out.p.LoggerNameOffset = std::mem::offset_of!(Self, name) as u32;
        out
    }
}

fn wide(name: &str) -> [u16; NAME_LEN] {
    let mut out = [0; NAME_LEN];
    out.iter_mut().zip(name.encode_utf16()).for_each(|(to, from)| *to = from);
    out
}

/// Where the events go, for as long as the trace runs.
struct Target {
    window: isize,
    message: u32,
}

pub struct Watch {
    session: CONTROLTRACE_HANDLE,
    trace: PROCESSTRACE_HANDLE,
    thread: Option<JoinHandle<()>>,
    _target: Box<Target>,
}

unsafe extern "system" fn on_event(event: *mut EVENT_RECORD) {
    // SAFETY: Windows hands over a whole event, and `UserContext` is the target `start` gave it, which outlives the
    // trace. The program's number is the first field in every version of this event.
    unsafe {
        let e = &*event;
        if e.EventHeader.EventDescriptor.Id != PROCESS_START || e.UserDataLength < 4 || e.UserData.is_null() {
            return;
        }
        let pid = e.UserData.cast::<u32>().read_unaligned();
        let target = &*e.UserContext.cast::<Target>();
        sys::post(HWND(target.window as *mut c_void), target.message, pid as usize, 0);
    }
}

/// Ends a trace by its name, of fewer than 40 letters: one outlives the program that started it.
pub fn stop(name: &str) {
    let mut p = Properties::new();
    let mut name = wide(name);
    // SAFETY: both end in a zero and are as long as they say.
    unsafe {
        _ = ControlTraceW(CONTROLTRACE_HANDLE::default(), PWSTR(name.as_mut_ptr()), &mut p.p, EVENT_TRACE_CONTROL_STOP)
    };
}

impl Watch {
    /// Posts `message` with the new program's number to `window`. None when Windows refuses (no administrator rights).
    pub fn start(window: HWND, message: u32) -> Option<Self> {
        // One that a crash left behind.
        stop(NAME);
        let mut session = CONTROLTRACE_HANDLE::default();
        let mut name = wide(NAME);
        let mut p = Properties::new();
        p.p.Wnode.Flags = WNODE_FLAG_TRACED_GUID;
        p.p.Wnode.ClientContext = 1;
        // Few events, so small buffers, handed over within 100 ms.
        p.p.LogFileMode = EVENT_TRACE_REAL_TIME_MODE | EVENT_TRACE_USE_MS_FLUSH_TIMER;
        p.p.FlushTimer = 100;
        p.p.BufferSize = 4;
        p.p.MinimumBuffers = 2;
        p.p.MaximumBuffers = 4;
        // SAFETY: the structure is followed by room for the name, as its sizes say.
        if unsafe { StartTraceW(&mut session, PWSTR(name.as_mut_ptr()), &mut p.p) } != ERROR_SUCCESS {
            return None;
        }
        let target = Box::new(Target { window: window.0 as isize, message });
        let mut watch = Watch { session, trace: INVALID, thread: None, _target: target };
        // Only starts: no stops, threads or DLLs.
        let ids = EVENT_FILTER_EVENT_ID { FilterIn: 1, Reserved: 0, Count: 1, Events: [PROCESS_START] };
        let mut filter = EVENT_FILTER_DESCRIPTOR {
            Ptr: &raw const ids as u64,
            Size: size_of::<EVENT_FILTER_EVENT_ID>() as u32,
            Type: EVENT_FILTER_TYPE_EVENT_ID,
        };
        let options = ENABLE_TRACE_PARAMETERS {
            Version: ENABLE_TRACE_PARAMETERS_VERSION_2,
            EnableFilterDesc: &mut filter,
            FilterDescCount: 1,
            ..Default::default()
        };
        let level = TRACE_LEVEL_INFORMATION as u8;
        let on = EVENT_CONTROL_CODE_ENABLE_PROVIDER.0;
        // SAFETY: the filter and its list live until the call returns; `target` until the trace has ended (Drop).
        unsafe {
            if EnableTraceEx2(session, &KERNEL_PROCESS, on, level, PROCESS_KEYWORD, 0, 0, Some(&options))
                != ERROR_SUCCESS
            {
                return None;
            }
            let mut log = EVENT_TRACE_LOGFILEW { LoggerName: PWSTR(name.as_mut_ptr()), ..Default::default() };
            log.Anonymous1.ProcessTraceMode = PROCESS_TRACE_MODE_REAL_TIME | PROCESS_TRACE_MODE_EVENT_RECORD;
            log.Anonymous2.EventRecordCallback = Some(on_event);
            log.Context = (&raw const *watch._target).cast_mut().cast();
            watch.trace = OpenTraceW(&mut log);
        }
        if watch.trace == INVALID {
            return None;
        }
        let trace = watch.trace;
        // SAFETY: returns when the session stops.
        watch.thread = Some(std::thread::spawn(move || unsafe { _ = ProcessTrace(&[trace], None, None) }));
        Some(watch)
    }
}

impl Drop for Watch {
    fn drop(&mut self) {
        let mut p = Properties::new();
        // SAFETY: stops our own session, then waits until no more events can come.
        unsafe {
            _ = ControlTraceW(self.session, None, &mut p.p, EVENT_TRACE_CONTROL_STOP);
            if self.trace != INVALID {
                _ = CloseTrace(self.trace);
            }
        }
        if let Some(thread) = self.thread.take() {
            _ = thread.join();
        }
    }
}
