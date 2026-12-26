//! The app's side of the in-game limiter: loads FlatlineRustPacer.dll into a game and talks to it through a small
//! block of memory they share (layout: `src/core/pacer_protocol.h`).
//!
//! Used on the engine's thread only. That thread also holds a lock for every game it touched: Windows frees it if the
//! app ends in any way, and `native/guard.cpp` in the game then gives the game its own frame rate and picture back.

use crate::probe::{self, Shared as Memory};
use crate::win::{self, Handle};
use appkit::sys::{self, Wide};
use flatline_core::anticheat;
use flatline_core::driver_pacing::{Request, State as DriverState};
use flatline_core::hdr::{MadeBy, Signal};
use flatline_core::rules::Pacing;
use flatline_core::text::{file_name, lower};
use std::path::{Path, PathBuf};
use std::sync::mpsc::{Receiver, Sender, channel};
use std::sync::{Arc, atomic};
use std::time::Duration;
use windows::Win32::Foundation::{WAIT_ABANDONED, WAIT_OBJECT_0};
use windows::Win32::System::Diagnostics::Debug::WriteProcessMemory;
use windows::Win32::System::Diagnostics::ToolHelp::*;
use windows::Win32::System::LibraryLoader::{GetModuleHandleW, GetProcAddress};
use windows::Win32::System::Memory::*;
use windows::Win32::System::Threading::*;
use windows::core::{s, w};

const DLL: &str = "FlatlineRustPacer.dll";
const DLL_32: &str = "FlatlineRustPacer32.dll";
/// The oldest DLL this program can talk to: MAJOR * 10000 + MINOR * 100.
const OLDEST_DLL: u32 = 20_400;

/// Where each number sits in the shared block. Checked against the C++ header by `compare/pacer_layout.sh`.
mod at {
    pub const MAGIC: usize = 0;
    pub const PROTOCOL: usize = 4;
    pub const TARGET_MILLI_FPS: usize = 8;
    pub const PACING_POINT: usize = 12;
    pub const RAMP: usize = 16;
    pub const APP_SEQUENCE: usize = 20;
    pub const STATE: usize = 24;
    pub const ERROR: usize = 32;
    pub const DLL_VERSION: usize = 36;
    pub const PRESENTS: usize = 40;
    pub const PACED_FRAMES: usize = 48;
    pub const LATE_FRAMES: usize = 56;
    pub const AVG_WAIT_US: usize = 80;
    pub const HEARTBEAT_MS: usize = 88;
    pub const LAST_HOOK: usize = 96;
    pub const UPSCALER: usize = 160;
    pub const UPSCALER_QUALITY: usize = 164;
    pub const RENDER_WIDTH: usize = 168;
    pub const RENDER_HEIGHT: usize = 172;
    pub const OUTPUT_WIDTH: usize = 176;
    pub const OUTPUT_HEIGHT: usize = 180;
    pub const UPSCALER_PRESET: usize = 184;
    pub const UPSCALE_TICK_MS: usize = 192;
    pub const PRESENT_API: usize = 1320;
    pub const GPU_CUT: usize = 1352;
    pub const GPU_CUT_STATE: usize = 1356;
    pub const LEAD_US: usize = 1360;
    pub const GPU_FRAME_US: usize = 1364;
    pub const GPU_QUEUED_MILLI: usize = 1368;
    pub const GPU_CUT_WAIT_US: usize = 1372;
    pub const HDR_SIGNAL: usize = 1384;
    pub const HDR_COLOR_SPACE: usize = 1388;
    pub const HDR_FORMAT: usize = 1392;
    pub const HDR_GUESSED: usize = 1396;
    pub const HDR_DISPLAY_ON: usize = 1400;
    pub const HDR_FIX_GAME_PEAK: usize = 1404;
    pub const HDR_FIX_ON: usize = 1408;
    pub const HDR_FIX_BLACK: usize = 1412;
    pub const HDR_FIX_TARGET: usize = 1416;
    pub const HDR_FIX_BRIGHTNESS: usize = 1420;
    pub const HDR_FIX_WHITE: usize = 1424;
    pub const HDR_FIX_COMPARE: usize = 1428;
    pub const HDR_FIX_STATE: usize = 1432;
    pub const SDR_HDR_ON: usize = 1440;
    pub const SDR_HDR_PEAK: usize = 1444;
    pub const SDR_HDR_WHITE: usize = 1448;
    pub const SDR_HDR_FULL_FRAME: usize = 1452;
    pub const SDR_HDR_SRGB: usize = 1456;
    pub const SDR_HDR_STATE: usize = 1460;
    pub const SDR_HDR_REASON: usize = 1464;
    pub const SDR_HDR_HIGHLIGHTS: usize = 1468;
    pub const DRIVER_PACING: usize = 1472;
    pub const DRIVER_PACING_STATE: usize = 1476;
    pub const HDR_MADE_BY: usize = 1484;
    pub const DXGI_JOIN: usize = 1800;
    pub const DXGI_WRAPPER: usize = 1804;
    pub const SIZE: usize = 2032;
}

/// Graphics API numbers in `Status::present_api`.
pub mod api {
    pub const D3D10: u32 = 10;
    pub const D3D11: u32 = 11;
    pub const D3D12: u32 = 12;
}

#[derive(Clone, Copy, Debug, Default, PartialEq, Eq)]
pub enum State {
    /// In no game.
    #[default]
    Idle,
    /// Looking for anti-cheat and loading.
    Checking,
    Running,
    /// Not loaded on purpose, because of anti-cheat.
    Blocked,
    Failed,
}

/// What the DLL says about its graphics hooks.
#[derive(Clone, Copy, Debug, Default, PartialEq, Eq)]
pub enum Hooks {
    #[default]
    Loading,
    Ready,
    Failed,
}

#[derive(Clone, Copy, Debug, Default, PartialEq, Eq)]
pub enum GpuCut {
    #[default]
    Off,
    /// The game's graphics API can't tell when the GPU is done.
    NoFence,
    Ready,
    Cutting,
}

#[derive(Clone, Debug, PartialEq)]
pub struct Status {
    pub state: State,
    pub pid: u32,
    /// One sentence for Blocked and Failed.
    pub reason: String,
    /// The anti-cheat found; also set while running with the user's override.
    pub anti_cheat: String,
    pub game64: bool,
    pub hooks: Hooks,
    pub presents: u64,
    pub paced_frames: u64,
    pub late_frames: u64,
    pub avg_wait_us: i64,
    /// When the game last presented (`sys::ticks`).
    pub heartbeat: u64,
    pub last_hook: String,
    pub dll_version: u32,
    pub upscaler: u32,
    pub upscaler_quality: i32,
    pub upscaler_preset: i32,
    pub render: (u32, u32),
    pub output: (u32, u32),
    pub upscale_tick: u64,
    pub present_api: u32,
    /// `core::join`: how the DLL found the game's Present.
    pub dxgi_join: i32,
    pub dxgi_wrapper: String,
    pub gpu_cut: GpuCut,
    pub lead_us: i32,
    pub gpu_frame_us: i32,
    /// Frames waiting for the GPU, in thousandths; -1: not known.
    pub gpu_queued_milli: i32,
    pub gpu_cut_wait_us: i32,
    pub driver_pacing: DriverState,
    /// None: no frame seen yet.
    pub hdr_signal: Option<Signal>,
    pub hdr_color_space: i32,
    pub hdr_format: u32,
    pub hdr_guessed: bool,
    pub hdr_display_on: bool,
    pub hdr_made_by: MadeBy,
    pub hdr_fix_state: i32,
    pub sdr_hdr_state: i32,
    pub sdr_hdr_reason: i32,
}

impl Default for Status {
    fn default() -> Self {
        Self {
            state: State::Idle,
            pid: 0,
            reason: String::new(),
            anti_cheat: String::new(),
            game64: true,
            hooks: Hooks::Loading,
            presents: 0,
            paced_frames: 0,
            late_frames: 0,
            avg_wait_us: 0,
            heartbeat: 0,
            last_hook: String::new(),
            dll_version: 0,
            upscaler: 0,
            upscaler_quality: 0,
            upscaler_preset: -1,
            render: (0, 0),
            output: (0, 0),
            upscale_tick: 0,
            present_api: 0,
            dxgi_join: 0,
            dxgi_wrapper: String::new(),
            gpu_cut: GpuCut::Off,
            lead_us: 0,
            gpu_frame_us: 0,
            gpu_queued_milli: -1,
            gpu_cut_wait_us: 0,
            driver_pacing: DriverState::Off,
            hdr_signal: None,
            hdr_color_space: -1,
            hdr_format: 0,
            hdr_guessed: false,
            hdr_display_on: false,
            hdr_made_by: MadeBy::Game,
            hdr_fix_state: 0,
            sdr_hdr_state: 0,
            sdr_hdr_reason: 0,
        }
    }
}

/// Fixes for a game's own HDR.
#[derive(Clone, Copy, Debug, Default, PartialEq)]
pub struct HdrFix {
    pub on: bool,
    pub black_floor: bool,
    /// Highlights fitted under this many nits; -1: the display's peak, 0: not fitted.
    pub target: i32,
    /// In percent.
    pub brightness: i32,
    pub white: i32,
    /// The peak in the game's own HDR menu; 0: none.
    pub game_peak: i32,
    pub compare: bool,
}

#[derive(Clone, Copy, Debug, Default, PartialEq)]
pub struct SdrHdr {
    pub on: bool,
    pub peak: i32,
    pub white: i32,
    /// The whole screen's limit in nits; 0: none.
    pub full_frame: i32,
    pub srgb: bool,
    pub highlights: i32,
}

// ---- the shared block ----

struct Block(Memory);

impl Block {
    fn open(pid: u32) -> Option<Self> {
        let block = Self(Memory::open(&format!("Local\\FlatlineRustPacer.{pid}"), FILE_MAP_ALL_ACCESS, 0)?);
        let ours = block.0.len() >= at::SIZE && block.u32(at::MAGIC) == 0x4C54_464C && block.u32(at::PROTOCOL) == 1;
        ours.then_some(block)
    }

    fn u32(&self, offset: usize) -> u32 {
        debug_assert!(offset + 4 <= at::SIZE && offset.is_multiple_of(4));
        // SAFETY: `open` checked the block's size, and the numbers above are inside it and aligned. The game may
        // write it at any moment, so every read is volatile.
        unsafe { self.0.at().cast::<u32>().add(offset / 4).read_volatile() }
    }

    fn i32(&self, offset: usize) -> i32 {
        self.u32(offset) as i32
    }

    fn u64(&self, offset: usize) -> u64 {
        // SAFETY: as in `u32`; these numbers are 8-byte aligned.
        unsafe { self.0.at().cast::<u64>().add(offset / 8).read_volatile() }
    }

    fn text(&self, offset: usize) -> String {
        // SAFETY: as in `u32`; a text is 32 characters long.
        let units = (0..31).map(|i| unsafe { self.0.at().cast::<u16>().add(offset / 2 + i).read_volatile() });
        String::from_utf16_lossy(&units.take_while(|c| *c != 0).collect::<Vec<_>>())
    }

    /// Whether it changed.
    fn set(&self, offset: usize, value: i32) -> bool {
        if self.i32(offset) == value {
            return false;
        }
        // SAFETY: as in `u32`. The DLL reads these numbers one by one, at any moment.
        unsafe { self.0.at().cast::<i32>().add(offset / 4).write_volatile(value) };
        true
    }

    /// Tells the DLL that something changed.
    fn bump(&self) {
        atomic::fence(atomic::Ordering::SeqCst);
        self.set(at::APP_SEQUENCE, self.i32(at::APP_SEQUENCE).wrapping_add(1));
    }

    fn read(&self, s: &mut Status) {
        s.hooks = match self.i32(at::STATE) {
            1 => Hooks::Ready,
            2 => Hooks::Failed,
            _ => Hooks::Loading,
        };
        s.presents = self.u64(at::PRESENTS);
        s.paced_frames = self.u64(at::PACED_FRAMES);
        s.late_frames = self.u64(at::LATE_FRAMES);
        s.avg_wait_us = self.u64(at::AVG_WAIT_US) as i64;
        s.heartbeat = self.u64(at::HEARTBEAT_MS);
        s.last_hook = self.text(at::LAST_HOOK);
        s.dll_version = self.u32(at::DLL_VERSION);
        s.upscaler = self.u32(at::UPSCALER);
        s.upscaler_quality = self.i32(at::UPSCALER_QUALITY);
        s.upscaler_preset = self.i32(at::UPSCALER_PRESET);
        s.render = (self.u32(at::RENDER_WIDTH), self.u32(at::RENDER_HEIGHT));
        s.output = (self.u32(at::OUTPUT_WIDTH), self.u32(at::OUTPUT_HEIGHT));
        s.upscale_tick = self.u64(at::UPSCALE_TICK_MS);
        s.present_api = self.u32(at::PRESENT_API);
        s.dxgi_join = self.i32(at::DXGI_JOIN);
        s.dxgi_wrapper = self.text(at::DXGI_WRAPPER);
        s.gpu_cut = match self.i32(at::GPU_CUT_STATE) {
            1 => GpuCut::NoFence,
            2 => GpuCut::Ready,
            3 => GpuCut::Cutting,
            _ => GpuCut::Off,
        };
        s.lead_us = self.i32(at::LEAD_US);
        s.gpu_frame_us = self.i32(at::GPU_FRAME_US);
        s.gpu_queued_milli = self.i32(at::GPU_QUEUED_MILLI);
        s.gpu_cut_wait_us = self.i32(at::GPU_CUT_WAIT_US);
        let driver = self.i32(at::DRIVER_PACING_STATE);
        s.driver_pacing = DriverState::ALL.into_iter().find(|d| *d as i32 == driver).unwrap_or(DriverState::Off);
        let signal = self.i32(at::HDR_SIGNAL);
        s.hdr_signal = [Signal::Sdr, Signal::Scrgb, Signal::Hdr10].into_iter().find(|x| *x as i32 == signal);
        s.hdr_color_space = self.i32(at::HDR_COLOR_SPACE);
        s.hdr_format = self.u32(at::HDR_FORMAT);
        s.hdr_guessed = self.i32(at::HDR_GUESSED) != 0;
        s.hdr_display_on = self.i32(at::HDR_DISPLAY_ON) != 0;
        let made_by = self.i32(at::HDR_MADE_BY);
        s.hdr_made_by =
            [MadeBy::Flatline, MadeBy::Phosphor].into_iter().find(|x| *x as i32 == made_by).unwrap_or_default();
        s.hdr_fix_state = self.i32(at::HDR_FIX_STATE);
        s.sdr_hdr_state = self.i32(at::SDR_HDR_STATE);
        s.sdr_hdr_reason = self.i32(at::SDR_HDR_REASON);
        if s.hooks == Hooks::Failed {
            s.state = State::Failed;
            s.reason = format!("The limiter couldn't hook the game's graphics (code {}).", self.i32(at::ERROR));
        }
    }
}

// ---- the lock ----

/// While this exists, the DLL in the game does what the block says. Without it, the game is on its own again.
struct Hold(Handle);

impl Hold {
    fn take(pid: u32) -> Option<Self> {
        let lock = Wide::new(format!("Local\\FlatlineRustPacerLock.{pid}"));
        let held = Wide::new(format!("Local\\FlatlineRustPacerHeld.{pid}"));
        // SAFETY: the DLL made both. The guard thread holds the lock only for the moment it turns things off.
        unsafe {
            let lock = Handle(OpenMutexW(SYNCHRONIZATION_ACCESS_RIGHTS(0x0010_0001), false, lock.p()).ok()?);
            let held = Handle(OpenEventW(EVENT_MODIFY_STATE, false, held.p()).ok()?);
            let got = WaitForSingleObject(lock.0, 500);
            if got != WAIT_OBJECT_0 && got != WAIT_ABANDONED {
                return None;
            }
            let hold = Self(lock);
            SetEvent(held.0).ok()?;
            Some(hold)
        }
    }
}

impl Drop for Hold {
    fn drop(&mut self) {
        // SAFETY: taken on this thread; Pacer never leaves the engine's.
        unsafe { _ = ReleaseMutex(self.0.0) }
    }
}

// ---- the app's side ----

struct Done {
    generation: u64,
    state: State,
    reason: String,
    anti_cheat: String,
    game64: bool,
}

pub struct Pacer {
    /// Called from another thread when `finish` has something to do.
    ready: Arc<dyn Fn() + Send + Sync>,
    status: Status,
    block: Option<Block>,
    /// Every game that still does something for Flatline, the ones in the background included.
    holds: Vec<(u32, Hold)>,
    allow: bool,
    generation: u64,
    done: (Sender<Done>, Receiver<Done>),
}

impl Pacer {
    pub fn new(ready: impl Fn() + Send + Sync + 'static) -> Self {
        Self {
            ready: Arc::new(ready),
            status: Status::default(),
            block: None,
            holds: Vec::new(),
            allow: false,
            generation: 0,
            done: channel(),
        }
    }

    pub fn available() -> bool {
        cfg!(test) || folder().join(DLL).exists()
    }

    /// The game it is in or on its way into; 0: none.
    pub fn pid(&self) -> u32 {
        self.status.pid
    }

    /// Goes into a game, on a thread of its own, which calls `ready` when that is done. `starting`: the game has only just
    /// been started, so Windows may still be loading it.
    pub fn attach(&mut self, pid: u32, allow_anti_cheat: bool, starting: bool) {
        if pid == 0 || self.status.pid == pid && self.allow == allow_anti_cheat {
            return;
        }
        self.detach(false);
        self.allow = allow_anti_cheat;
        self.status = Status { state: State::Checking, pid, ..Status::default() };
        let (generation, send, ready) = (self.generation, self.done.0.clone(), self.ready.clone());
        std::thread::spawn(move || {
            _ = send.send(join(pid, generation, allow_anti_cheat, starting));
            ready();
        });
    }

    /// Takes in what the threads found.
    pub fn finish(&mut self) {
        while let Ok(done) = self.done.1.try_recv() {
            if done.generation != self.generation {
                continue;
            }
            let s = &mut self.status;
            (s.state, s.reason, s.anti_cheat, s.game64) = (done.state, done.reason, done.anti_cheat, done.game64);
            if s.state != State::Running {
                continue;
            }
            let pid = s.pid;
            self.block = Block::open(pid).filter(|b| b.u32(at::DLL_VERSION) >= OLDEST_DLL);
            let held = self.holds.iter().any(|(p, _)| *p == pid);
            if self.block.is_none() {
                self.fail("Restart the game: it still has an older part of Flatline loaded.");
            } else if !held {
                match Hold::take(pid) {
                    Some(hold) => self.holds.push((pid, hold)),
                    None => {
                        self.block = None;
                        self.fail("The limiter loaded but didn't answer.");
                    }
                }
            }
        }
    }

    fn fail(&mut self, reason: &str) {
        self.status.state = State::Failed;
        self.status.reason = reason.to_owned();
    }

    /// Leaves the game. `keep_cap`: it keeps its cap in the background until it closes or the app ends.
    pub fn detach(&mut self, keep_cap: bool) {
        self.generation += 1;
        self.block = None;
        if !keep_cap {
            let pid = self.status.pid;
            self.release(pid);
        }
        self.status = Status::default();
    }

    /// Gives one game its own frame rate and picture back.
    pub fn release(&mut self, pid: u32) {
        self.holds.retain(|(p, _)| *p != pid);
    }

    #[cfg(test)]
    pub fn block_for_test(&mut self, pid: u32) {
        self.status = Status { state: State::Blocked, pid, anti_cheat: "Some".into(), ..Status::default() };
    }

    #[cfg(test)]
    pub fn state_for_test(&self) -> State {
        self.status.state
    }

    #[cfg(test)]
    pub fn holds_for_test(&self) -> usize {
        self.holds.len()
    }

    /// Holds `pid` with what the DLL makes in a game. Both stay open until the test ends.
    #[cfg(test)]
    pub fn hold_for_test(&mut self, pid: u32) {
        use windows::Win32::System::Threading::{CreateEventW, CreateMutexW};
        let lock = Wide::new(format!("Local\\FlatlineRustPacerLock.{pid}"));
        let held = Wide::new(format!("Local\\FlatlineRustPacerHeld.{pid}"));
        // SAFETY: plain calls with names that live through them.
        unsafe {
            CreateMutexW(None, false, lock.p()).unwrap();
            CreateEventW(None, false, false, held.p()).unwrap();
        }
        self.holds.push((pid, Hold::take(pid).unwrap()));
    }

    /// Every game but the one in use.
    pub fn release_others(&mut self) {
        let pid = self.status.pid;
        self.holds.retain(|(p, _)| *p == pid);
    }

    /// Every game, whether or not it is the one in use.
    pub fn release_all(&mut self) {
        self.detach(false);
        self.holds.clear();
    }

    /// Games that ended need nothing any more.
    pub fn forget_ended(&mut self) {
        self.holds.retain(|(pid, _)| win::is_running(*pid));
    }

    pub fn cap(&self, fps: f64, pacing: Pacing, ramp: bool) {
        let Some(b) = &self.block else { return };
        let milli = if fps > 0.0 { (fps * 1000.0).round() as i32 } else { 0 };
        let point = b.set(at::PACING_POINT, i32::from(pacing == Pacing::LowLatency));
        let ramp = b.set(at::RAMP, i32::from(ramp));
        if b.set(at::TARGET_MILLI_FPS, milli) || point || ramp {
            b.bump();
        }
    }

    /// Low latency: also cuts the extra lag when the GPU is maxed out.
    pub fn gpu_cut(&self, on: bool) {
        if let Some(b) = &self.block {
            b.set(at::GPU_CUT, i32::from(on));
        }
    }

    pub fn driver_pacing(&self, request: Request) {
        if let Some(b) = &self.block {
            b.set(at::DRIVER_PACING, request as i32);
        }
    }

    pub fn hdr_fix(&self, fix: HdrFix) {
        let Some(b) = &self.block else { return };
        if !fix.on {
            // The rest stays: a frame could still use it.
            b.set(at::HDR_FIX_ON, 0);
            return;
        }
        b.set(at::HDR_FIX_BLACK, i32::from(fix.black_floor));
        b.set(at::HDR_FIX_TARGET, fix.target);
        b.set(at::HDR_FIX_BRIGHTNESS, fix.brightness);
        b.set(at::HDR_FIX_WHITE, fix.white);
        b.set(at::HDR_FIX_GAME_PEAK, fix.game_peak);
        b.set(at::HDR_FIX_COMPARE, i32::from(fix.compare));
        b.set(at::HDR_FIX_ON, 1);
    }

    pub fn sdr_hdr(&self, to: SdrHdr) {
        let Some(b) = &self.block else { return };
        if !to.on {
            b.set(at::SDR_HDR_ON, 0);
            return;
        }
        b.set(at::SDR_HDR_PEAK, to.peak);
        b.set(at::SDR_HDR_WHITE, to.white);
        b.set(at::SDR_HDR_FULL_FRAME, to.full_frame);
        b.set(at::SDR_HDR_SRGB, i32::from(to.srgb));
        b.set(at::SDR_HDR_HIGHLIGHTS, to.highlights);
        if b.set(at::SDR_HDR_ON, 1) {
            // Its thread in the game puts the hooks for this in once it is woken.
            let name = Wide::new(format!("Local\\FlatlineRustPacerWake.{}", self.status.pid));
            // SAFETY: the DLL made the event; without it there is nothing to wake.
            unsafe {
                if let Ok(wake) = OpenEventW(EVENT_MODIFY_STATE, false, name.p()).map(Handle) {
                    _ = SetEvent(wake.0);
                }
            }
        }
    }

    pub fn status(&mut self) -> Status {
        self.finish();
        let mut s = self.status.clone();
        if let Some(b) = &self.block {
            b.read(&mut s);
        }
        s
    }
}

// ---- getting into a game ----

fn folder() -> PathBuf {
    sys::exe_path().parent().map(Path::to_owned).unwrap_or_default()
}

fn error_text(e: windows::core::Error) -> String {
    let text = e.message();
    let text = text.trim_end_matches(['\r', '\n', ' ', '.']);
    if text.is_empty() { format!("error {}", e.code().0 & 0xffff) } else { text.to_owned() }
}

fn join(pid: u32, generation: u64, allow_anti_cheat: bool, starting: bool) -> Done {
    let mut done =
        Done { generation, state: State::Failed, reason: String::new(), anti_cheat: String::new(), game64: true };
    match load(pid, allow_anti_cheat, starting, &mut done) {
        Ok(()) => done.state = State::Running,
        Err(reason) => done.reason = reason,
    }
    done
}

fn load(pid: u32, allow_anti_cheat: bool, starting: bool, done: &mut Done) -> Result<(), String> {
    let process = win::open_process(pid, PROCESS_QUERY_LIMITED_INFORMATION).ok_or_else(|| {
        format!("Flatline couldn't open the game ({}).", error_text(windows::core::Error::from_thread()))
    })?;
    let bits32 = probe::is_32_bit(&process);
    drop(process);
    done.game64 = !bits32;
    if starting && !wait_for_loader(pid, bits32) {
        return Err("The game didn't finish starting.".into());
    }
    if let Some(name) = find_anti_cheat(pid) {
        done.anti_cheat = name.to_owned();
        if !allow_anti_cheat {
            done.state = State::Blocked;
            return Err(format!("This game uses {name}, so Flatline's limiter stays out of it."));
        }
    }
    if Block::open(pid).is_some() {
        return Ok(()); // Loaded by an earlier run.
    }
    // Two limiters in one game would both hold its frames.
    let modules = probe::module_paths(pid).unwrap_or_default();
    if modules.iter().any(|m| matches!(&*lower(file_name(m)), "flatlinepacer.dll" | "flatlinepacer32.dll")) {
        return Err("Restart the game: the normal Flatline's limiter is still loaded in it.".into());
    }
    let name = if bits32 { DLL_32 } else { DLL };
    let dll = folder().join(name);
    if !dll.exists() {
        return Err(format!("{name} is missing. Keep it next to Flatline-Rust.exe."));
    }
    load_dll(pid, bits32, &dll, name)?;
    for _ in 0..40 {
        if Block::open(pid).is_some() {
            return Ok(());
        }
        std::thread::sleep(Duration::from_millis(50));
    }
    Err("The limiter loaded but didn't answer.".into())
}

/// The anti-cheat of a running game, from its file name, its DLLs and what lies around it.
pub fn find_anti_cheat(pid: u32) -> Option<&'static str> {
    let exe = win::process_path(pid)?;
    let modules = probe::module_paths(pid).unwrap_or_default();
    anticheat::detect(&exe, &modules, &nearby(Path::new(&exe)))
}

/// Names in the game's folder and up to three above it: Unreal games keep Easy Anti-Cheat at the top. It stops at
/// Steam's "common" folder and at a drive, so other games' folders are never read.
fn nearby(exe: &Path) -> Vec<String> {
    let mut names = Vec::new();
    for folder in exe.ancestors().skip(1).take(4) {
        let Some(name) = folder.file_name().map(|n| lower(&n.to_string_lossy())) else { break };
        if name == "common" || name == "steamapps" {
            break;
        }
        let entries = std::fs::read_dir(folder).into_iter().flatten().flatten();
        names.extend(entries.take(400).map(|e| e.file_name().to_string_lossy().into_owned()));
    }
    names
}

/// A game that is only starting: waits until Windows has loaded kernel32 into it, a few hundred milliseconds at most.
fn wait_for_loader(pid: u32, bits32: bool) -> bool {
    let loaded = || {
        if bits32 {
            return module_base_32(pid, "kernel32.dll").is_some();
        }
        let modules = probe::module_paths(pid).unwrap_or_default();
        modules.iter().any(|m| file_name(m).eq_ignore_ascii_case("kernel32.dll"))
    };
    for _ in 0..300 {
        if loaded() {
            return true;
        }
        std::thread::sleep(Duration::from_millis(10));
    }
    false
}

/// Has the game itself load the DLL, the way RTSS and other limiters do.
fn load_dll(pid: u32, bits32: bool, dll: &Path, name: &str) -> Result<(), String> {
    let address = if bits32 { load_library_32(pid) } else { load_library_64() };
    let address = address.ok_or("Flatline couldn't find LoadLibraryW in the game.")?;
    let access = PROCESS_CREATE_THREAD
        | PROCESS_QUERY_INFORMATION
        | PROCESS_VM_OPERATION
        | PROCESS_VM_WRITE
        | PROCESS_VM_READ
        | PROCESS_SYNCHRONIZE;
    // SAFETY: `path` lives through the copy, whose size is its own. The game keeps its copy unless its thread ended.
    // `address` is LoadLibraryW in the game, which takes that text and is a thread function on both kinds of game.
    unsafe {
        let process = Handle(
            OpenProcess(access, false, pid)
                .map_err(|e| format!("Flatline couldn't open the game ({}).", error_text(e)))?,
        );
        let path = Wide::new(dll);
        let bytes = (dll.to_string_lossy().encode_utf16().count() + 1) * 2;
        let remote = VirtualAllocEx(process.0, None, bytes, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
        let copied = if remote.is_null() {
            Err(windows::core::Error::from_thread())
        } else {
            WriteProcessMemory(process.0, remote, path.p().0.cast(), bytes, None)
        };
        copied.map_err(|e| format!("Flatline couldn't prepare the game ({}).", error_text(e)))?;
        type Start = unsafe extern "system" fn(*mut std::ffi::c_void) -> u32;
        let start = std::mem::transmute::<usize, Start>(address);
        let thread = Handle(
            CreateRemoteThread(process.0, None, 0, Some(start), Some(remote), 0, None)
                .map_err(|e| format!("Windows refused to start the limiter in the game ({}).", error_text(e)))?,
        );
        if WaitForSingleObject(thread.0, 10_000) != WAIT_OBJECT_0 {
            return Err("The game took too long to load the limiter.".into());
        }
        _ = VirtualFreeEx(process.0, remote, 0, MEM_RELEASE);
        let mut code = 0;
        // LoadLibraryW's answer: 0 when it failed.
        if GetExitCodeThread(thread.0, &mut code).is_err() || code == 0 {
            return Err(format!("The game couldn't load {name}."));
        }
    }
    Ok(())
}

/// kernel32 is at the same place in every 64-bit program.
fn load_library_64() -> Option<usize> {
    // SAFETY: kernel32 is always loaded.
    unsafe { GetProcAddress(GetModuleHandleW(w!("kernel32.dll")).ok()?, s!("LoadLibraryW")).map(|f| f as usize) }
}

/// In a 32-bit game it is where that game has its own kernel32, plus the function's place in the file.
fn load_library_32(pid: u32) -> Option<usize> {
    let folder = Path::new(win::windows_folder()).join("SysWOW64");
    ["kernel32.dll", "kernelbase.dll"].into_iter().find_map(|name| {
        let base = module_base_32(pid, name)?;
        let file = std::fs::read(folder.join(name)).ok()?;
        Some(base + export_32(&file, "LoadLibraryW")? as usize)
    })
}

/// Where a 32-bit game has loaded one of Windows' own DLLs.
fn module_base_32(pid: u32, name: &str) -> Option<usize> {
    // SAFETY: the list is closed by Handle, and `entry` has its size set as Windows asks.
    unsafe {
        let flags = TH32CS_SNAPMODULE | TH32CS_SNAPMODULE32;
        // The list may change while it is read; Windows asks for another try then.
        let list = Handle((0..5).find_map(|_| CreateToolhelp32Snapshot(flags, pid).ok())?);
        let mut entry = MODULEENTRY32W { dwSize: size_of::<MODULEENTRY32W>() as u32, ..Default::default() };
        let mut more = Module32FirstW(list.0, &mut entry).is_ok();
        while more {
            let base = entry.modBaseAddr as usize;
            if base < 1 << 32 && sys::from_wide(&entry.szModule).eq_ignore_ascii_case(name) {
                return Some(base);
            }
            more = Module32NextW(list.0, &mut entry).is_ok();
        }
    }
    None
}

/// Where a function starts in a 32-bit DLL, relative to its base. None when missing or passed on to another DLL.
fn export_32(file: &[u8], function: &str) -> Option<u32> {
    let bytes = |at: usize, n: usize| file.get(at..at.checked_add(n)?);
    let u16_at = |at: usize| bytes(at, 2).map(|b| u16::from_le_bytes([b[0], b[1]]));
    let u32_at = |at: usize| bytes(at, 4).map(|b| u32::from_le_bytes([b[0], b[1], b[2], b[3]]));
    let pe = u32_at(0x3c)? as usize;
    if bytes(0, 2)? != b"MZ" || bytes(pe, 4)? != b"PE\0\0" || u16_at(pe + 24)? != 0x10b {
        return None;
    }
    let sections = pe + 24 + usize::from(u16_at(pe + 20)?);
    let count = usize::from(u16_at(pe + 6)?);
    let place = |rva: u32| {
        (0..count).map(|i| sections + i * 40).find_map(|s| {
            let (size, start, raw) = (u32_at(s + 16)?, u32_at(s + 12)?, u32_at(s + 20)?);
            (rva >= start && rva - start < size).then(|| (rva - start + raw) as usize)
        })
    };
    let (table_rva, table_size) = (u32_at(pe + 120)?, u32_at(pe + 124)?);
    let table = place(table_rva)?;
    let names = place(u32_at(table + 32)?)?;
    let numbers = place(u32_at(table + 36)?)?;
    let functions = place(u32_at(table + 28)?)?;
    let wanted = |i: &usize| {
        let name = u32_at(names + i * 4).and_then(place);
        name.and_then(|at| bytes(at, function.len() + 1))
            .is_some_and(|b| b[..function.len()] == *function.as_bytes() && b[function.len()] == 0)
    };
    let i = (0..u32_at(table + 24)? as usize).find(wanted)?;
    let rva = u32_at(functions + usize::from(u16_at(numbers + i * 2)?) * 4)?;
    // Inside the table itself is the name of the DLL that has it.
    (rva != 0 && !(table_rva..table_rva.saturating_add(table_size)).contains(&rva)).then_some(rva)
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::time::Instant;

    #[test]
    fn finds_a_function_in_windows_own_32_bit_dll() {
        let file = Path::new(win::windows_folder()).join("SysWOW64\\kernel32.dll");
        let Ok(file) = std::fs::read(file) else { return };
        let load = export_32(&file, "LoadLibraryW").unwrap();
        assert!(load > 0 && (load as usize) < file.len() * 4);
        assert_eq!(export_32(&file, "NoSuchFunctionW"), None);
        assert_eq!(export_32(&file[..500], "LoadLibraryW"), None);
        assert_eq!(export_32(b"", "LoadLibraryW"), None);
    }

    #[test]
    fn looks_no_higher_than_the_store_folder() {
        let root = std::env::temp_dir().join(format!("flatline-nearby-{}", std::process::id()));
        let game = root.join("common\\Game\\Binaries\\Win64");
        std::fs::create_dir_all(&game).unwrap();
        std::fs::create_dir_all(root.join("common\\Other")).unwrap();
        std::fs::create_dir_all(root.join("common\\Game\\EasyAntiCheat")).unwrap();
        let names = nearby(&game.join("game.exe"));
        std::fs::remove_dir_all(root).unwrap();
        assert!(names.iter().any(|n| n == "EasyAntiCheat"));
        assert!(!names.iter().any(|n| n == "Other"));
    }

    /// Needs the DLL and `play_game`, which presents 120 times a second: run on CI.
    #[test]
    #[ignore]
    fn holds_a_program_at_60_and_lets_it_go() {
        let game = sys::exe_path().with_file_name("play_game.exe");
        let mut game = std::process::Command::new(game).arg("x").spawn().expect("play_game");
        std::thread::sleep(Duration::from_secs(1));
        let mut pacer = Pacer::new(|| ());
        pacer.attach(game.id(), false, false);
        let rate = |pacer: &mut Pacer| {
            let (from, start) = (pacer.status().presents, Instant::now());
            std::thread::sleep(Duration::from_secs(2));
            (pacer.status().presents - from) as f64 / start.elapsed().as_secs_f64()
        };
        for _ in 0..100 {
            if !matches!(pacer.status().state, State::Checking) && pacer.status().hooks != Hooks::Loading {
                break;
            }
            std::thread::sleep(Duration::from_millis(100));
        }
        let joined = pacer.status();
        let own = rate(&mut pacer);
        pacer.cap(60.0, Pacing::Smooth, false);
        std::thread::sleep(Duration::from_millis(500));
        let capped = rate(&mut pacer);
        // The app goes away: the game must run free again although the block still says 60.
        pacer.holds.clear();
        std::thread::sleep(Duration::from_millis(500));
        let free = rate(&mut pacer);
        let cap_left = pacer.block.as_ref().map(|b| b.i32(at::TARGET_MILLI_FPS));
        // And it can be taken back.
        let back = Hold::take(game.id()).is_some();
        // In the background it keeps its cap until the app ends.
        let mut pacer = Pacer::new(|| ());
        pacer.attach(game.id(), false, false);
        for _ in 0..50 {
            if pacer.status().state == State::Running {
                break;
            }
            std::thread::sleep(Duration::from_millis(100));
        }
        pacer.cap(60.0, Pacing::Smooth, false);
        pacer.detach(true);
        let block = Block::open(game.id()).unwrap();
        let count = || {
            std::thread::sleep(Duration::from_millis(500));
            let (from, start) = (block.u64(at::PRESENTS), Instant::now());
            std::thread::sleep(Duration::from_secs(2));
            (block.u64(at::PRESENTS) - from) as f64 / start.elapsed().as_secs_f64()
        };
        let behind = count();
        pacer.release_all();
        let closed = count();
        game.kill().expect("stop play_game");
        _ = game.wait();
        println!(
            "{joined:?}\nown {own:.1}, capped {capped:.1}, let go {free:.1}, behind {behind:.1}, closed {closed:.1}"
        );
        assert_eq!((joined.state, joined.hooks), (State::Running, Hooks::Ready));
        assert!((own - 120.0).abs() < 8.0 && (capped - 60.0).abs() < 2.0 && (free - 120.0).abs() < 8.0);
        assert_eq!(cap_left, Some(0));
        assert!(back);
        assert!((behind - 60.0).abs() < 2.0 && (closed - 120.0).abs() < 8.0);
    }
}
