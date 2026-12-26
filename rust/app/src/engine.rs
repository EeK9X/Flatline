//! Measures the game, draws the overlay and holds the caps, on a thread of its own.

use crate::drs::{self, Done, Job, Parts};
use crate::game::{Detector, DriverSide, Game, InGame, dlss, is_ours};
use crate::gamestart::Watch;
use crate::limiter::{self, Conflicts, Facts, Limiter};
use crate::live::{Around, Measured};
use crate::others::{Others, Seen, close_windows};
use crate::overlay::{Overlay, Show};
use crate::pacer::Pacer;
use crate::power::{Act, Guard};
use crate::sensors::{Request, Sensors};
use crate::session::{LIVE_SECONDS, Session, Tick};
use crate::shared::{Config, Shared, WM_ASK, WM_REFLEX, WM_SETTINGS};
use crate::trace::{self, Batch, System, Trace};
use crate::win::{self, Handle};
use crate::{hdr_display, hotkey, other_gpu, probe, vrr};
use appkit::sys::{self, ticks};
use flatline_core::games::{self, Evidence, Verdict};
use flatline_core::osd::{self, Item};
use flatline_core::rules::{CapMode, Method, Pacing};
use flatline_core::text::{file_name, lower, split_list, toggle_list_item};
use flatline_core::{gsync, hdr, keys};
use std::collections::VecDeque;
use std::path::PathBuf;
use std::sync::atomic::{AtomicIsize, Ordering::Relaxed};
use std::sync::{Arc, Mutex, PoisonError};
use std::thread::JoinHandle;
use windows::Win32::Foundation::{HWND, LPARAM, LRESULT, WPARAM};
use windows::Win32::System::Diagnostics::Debug::MessageBeep;
use windows::Win32::System::LibraryLoader::GetModuleHandleW;
use windows::Win32::System::Performance::QueryPerformanceFrequency;
use windows::Win32::System::Threading::{OpenMutexW, PROCESS_QUERY_LIMITED_INFORMATION, SYNCHRONIZATION_SYNCHRONIZE};
use windows::Win32::UI::Accessibility::{HWINEVENTHOOK, SetWinEventHook, UnhookWinEvent};
use windows::Win32::UI::Input::KeyboardAndMouse::{RegisterHotKey, UnregisterHotKey};
use windows::Win32::UI::WindowsAndMessaging::*;
use windows::core::w;

pub use crate::live::Live;

/// What the window asks the engine to do.
pub enum Ask {
    /// Stop or go on measuring and capping.
    Pause(bool),
    /// The app the limiter works on; None: the game in front.
    Pick(Option<(u32, String)>),
    /// The cap slider's value while it moves; 0: it was let go.
    Drag(i32),
    RemoveCaps,
    /// Something for the NVIDIA driver (fixed refresh, present method). The answers are in `Live`.
    Driver(Job),
    /// The G-SYNC values in the registry changed.
    GsyncChanged,
    /// Record a side of the latency comparison: 0 before, 1 after.
    RecordLatency(usize),
    ClearLatency,
    /// Compare with PresentMon for a minute.
    Verify,
    /// Start the session over.
    Reset,
    /// Write every frame measured so far to this CSV file.
    ExportFrames(PathBuf),
    /// Look at everything around the game again.
    CheckOthers,
    /// Put the game on "Never treat as games", or take it off again.
    NotAGame,
    /// Show the left half of the game without the HDR fixes.
    HdrCompare(bool),
    /// Say this on the overlay.
    Say(String),
    /// Fill `Live` for a report and count `Live::reports` up.
    Report,
}

/// A program that starts (its number), the limiter's DLL is ready, the driver answered, another window is in front, the
/// displays changed, another tab shows, the end.
const WM_STARTED: u32 = WM_APP + 10;
const WM_PACER: u32 = WM_APP + 11;
const WM_DRIVER: u32 = WM_APP + 12;
const WM_FRONT: u32 = WM_APP + 13;
const WM_DISPLAYS: u32 = WM_APP + 14;
pub const WM_TAB: u32 = WM_APP + 15;
const WM_STOP: u32 = WM_APP + 16;

const TIMER_SAMPLE: usize = 1;
const TIMER_TICK: usize = 2;
const TIMER_CAP: usize = 3;
const TIMER_NOTICE: usize = 4;

const ACTIVE_MS: u32 = 500;
const IDLE_MS: u32 = 2000;
const TICK_MS: u32 = 100;
const SLOW_TICK_MS: u32 = 1000;
/// Rapid presses of a cap shortcut are saved as one change.
const CAP_COMMIT_MS: u32 = 400;
const CAP_STEP: i32 = 5;

/// The shortcuts, by their numbers for Windows. All but the last two are Flatline's only while a game is in front, because
/// a shortcut is taken from every other program.
#[derive(Clone, Copy, PartialEq)]
enum Key {
    Overlay,
    CapUp,
    CapDown,
    CapToggle,
    Pacing,
    Report,
    NotAGame,
}
const KEYS: [Key; 7] =
    [Key::Overlay, Key::CapUp, Key::CapDown, Key::CapToggle, Key::Pacing, Key::Report, Key::NotAGame];

fn key_text(c: &Config, key: Key) -> &str {
    let s = &c.set;
    match key {
        Key::Overlay => &s.overlay_key,
        Key::CapUp | Key::CapDown | Key::CapToggle | Key::Pacing if !s.game_keys => "",
        Key::CapUp => &s.cap_up_key,
        Key::CapDown => &s.cap_down_key,
        Key::CapToggle => &s.cap_toggle_key,
        Key::Pacing => &s.pacing_key,
        Key::Report => &s.report_key,
        Key::NotAGame => &s.not_a_game_key,
    }
}

/// Where the foreground hook posts.
static WINDOW: AtomicIsize = AtomicIsize::new(0);

fn post(message: u32) {
    let window = WINDOW.load(Relaxed);
    if window != 0 {
        sys::post(HWND(window as *mut _), message, 0, 0);
    }
}

unsafe extern "system" fn on_front(_: HWINEVENTHOOK, _: u32, _: HWND, _: i32, _: i32, _: u32, _: u32) {
    post(WM_FRONT);
}

unsafe extern "system" fn proc(w: HWND, m: u32, wp: WPARAM, lp: LPARAM) -> LRESULT {
    // Sent, not posted, so it doesn't come through the loop.
    if m == WM_DISPLAYCHANGE {
        post(WM_DISPLAYS);
    }
    // SAFETY: Windows' own answer to a message it sent to our window.
    unsafe { DefWindowProcW(w, m, wp, lp) }
}

/// The running engine's thread.
static THREAD: Mutex<Option<JoinHandle<()>>> = Mutex::new(None);

/// Lets go of every game and ends the thread. Waits for it, and for what the driver still has to put back.
pub fn stop() {
    let thread = THREAD.lock().unwrap_or_else(PoisonError::into_inner).take();
    if let Some(thread) = thread {
        post(WM_STOP);
        _ = thread.join();
    }
}

/// Does nothing while it runs already.
pub fn start(shared: &Arc<Shared>, data: PathBuf) {
    let mut running = THREAD.lock().unwrap_or_else(PoisonError::into_inner);
    if running.is_some() {
        return;
    }
    #[cfg(feature = "demo")]
    if std::env::var("FLATLINE_TEST_OPEN").is_ok() {
        return shared.publish(crate::demo::live());
    }
    let theirs = shared.clone();
    // The window must exist before anything is posted to it.
    let (ready, wait) = std::sync::mpsc::channel();
    let thread = std::thread::Builder::new().name("engine".into()).spawn(move || {
        let Some(window) = make_window() else { return };
        WINDOW.store(window.0 as isize, Relaxed);
        theirs.set_engine(window);
        _ = ready.send(());
        // SAFETY: the function is this program's, and the hook ends below on this thread.
        let hook = unsafe {
            SetWinEventHook(
                EVENT_SYSTEM_FOREGROUND,
                EVENT_SYSTEM_FOREGROUND,
                None,
                Some(on_front),
                0,
                0,
                WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS,
            )
        };
        Engine::new(theirs, window, data).run();
        // SAFETY: both were made on this thread.
        unsafe {
            _ = UnhookWinEvent(hook);
            _ = DestroyWindow(window);
        }
    });
    _ = wait.recv();
    *running = thread.ok();
}

/// Never shown. Not a message-only one: those don't hear about display changes.
fn make_window() -> Option<HWND> {
    // SAFETY: the class and its name live as long as the program.
    unsafe {
        let module = GetModuleHandleW(None).ok()?;
        let class = WNDCLASSW {
            lpfnWndProc: Some(proc),
            hInstance: module.into(),
            lpszClassName: w!("FlatlineRustEngine"),
            ..Default::default()
        };
        RegisterClassW(&class);
        CreateWindowExW(
            WS_EX_TOOLWINDOW,
            w!("FlatlineRustEngine"),
            None,
            WS_POPUP,
            0,
            0,
            0,
            0,
            None,
            None,
            Some(module.into()),
            None,
        )
        .ok()
    }
}

fn on_timer(window: HWND, id: usize, ms: u32) {
    // SAFETY: a timer of our own window; setting it again only changes it.
    unsafe { SetTimer(Some(window), id, ms, None) };
}

fn off_timer(window: HWND, id: usize) {
    // SAFETY: as above.
    unsafe { _ = KillTimer(Some(window), id) };
}

/// How many games have a cap in the driver. A note that can't be read counts: "Remove all caps" then says so.
fn capped_games(data: &std::path::Path) -> usize {
    drs::capped_games(data).map_or(1, |games| games.len())
}

/// The normal Flatline runs: it would hold the same games.
fn normal_flatline_runs() -> bool {
    // SAFETY: only asks whether it exists, and closes it at once (Handle).
    unsafe { OpenMutexW(SYNCHRONIZATION_SYNCHRONIZE, false, w!("FlatlineAppMutex")) }.is_ok_and(|h| {
        drop(Handle(h));
        true
    })
}

/// Processor time used so far, in 100 ns.
#[derive(Clone, Copy, Default)]
struct Cpu {
    at: u64,
    process: u64,
    engine: u64,
    trace: u64,
    sensors: u64,
    overlay: u64,
}

/// Asked of the driver about DLSS in one run of a game.
#[derive(Default)]
struct DlssAsk {
    pid: u32,
    asks: u32,
    at: u64,
    modules: u32,
}

struct Engine {
    shared: Arc<Shared>,
    window: HWND,
    config: Arc<Config>,
    live: Live,
    trace: Trace,
    detector: Detector,
    others: Others,
    session: Session,
    limiter: Limiter,
    sensors: Sensors,
    overlay: Overlay,
    guard: Guard,
    watch: Option<Watch>,
    watch_failed: Option<u64>,
    /// Programs that came and went since the last measurement.
    system: Vec<System>,
    /// The window in front and for how many samples; it is measured from the third on.
    candidate: (isize, u32),
    /// Samples in a row without a game in front.
    without: u32,
    ticks: u32,
    tick_ms: u32,
    sample_ms: u32,
    /// The shortcuts Windows gave us, and what they are.
    held: [Option<String>; KEYS.len()],
    dlss: DlssAsk,
    /// The game on an NVIDIA display with "frame doubling" set so.
    frame_split: u32,
    amd: bool,
    ram: Option<(u32, Handle)>,
    display_stale: bool,
    /// Auto HDR for the game with this number.
    auto_hdr: (u32, bool),
    cpu: VecDeque<Cpu>,
    /// A message on the overlay, until when, and on which display.
    notice: (String, u64, isize),
    max_hz: f64,
}

impl Engine {
    fn new(shared: Arc<Shared>, window: HWND, data: PathBuf) -> Self {
        let news = shared.clone();
        let drs = drs::Worker::start(data.clone(), move || news.post_engine(WM_DRIVER, 0, 0));
        let ready = shared.clone();
        let pacer = Pacer::new(move || ready.post_engine(WM_PACER, 0, 0));
        let live = Live { capped_games: capped_games(&data), ..Live::default() };
        Self {
            config: shared.config(),
            window,
            live,
            trace: Trace::default(),
            detector: Detector::default(),
            others: Others::default(),
            session: Session::new(&data),
            limiter: Limiter::new(data, pacer, drs),
            sensors: Sensors::default(),
            overlay: Overlay::default(),
            guard: Guard::default(),
            watch: None,
            watch_failed: None,
            system: Vec::new(),
            candidate: (0, 0),
            without: 0,
            ticks: 0,
            tick_ms: 0,
            sample_ms: 0,
            held: Default::default(),
            dlss: DlssAsk::default(),
            frame_split: gsync::TWEAKS[gsync::FRAME_DOUBLING].driver_default,
            amd: false,
            ram: None,
            display_stale: true,
            auto_hdr: (0, false),
            cpu: VecDeque::new(),
            notice: Default::default(),
            max_hz: 0.0,
            shared,
        }
    }

    fn run(mut self) {
        self.trace.set_input(self.config.set.latency_input);
        self.read_card();
        self.hold_keys();
        self.set_sample(ACTIVE_MS);
        self.set_tick();
        let mut m = MSG::default();
        // SAFETY: `m` is filled by Windows; no windows are touched but our own.
        while unsafe { GetMessageW(&mut m, None, 0, 0) }.0 > 0 {
            if m.hwnd != self.window {
                // SAFETY: hands a message to the window it is for (the overlay's).
                unsafe { DispatchMessageW(&m) };
                continue;
            }
            match m.message {
                WM_TIMER => match m.wParam.0 {
                    TIMER_SAMPLE => self.sample(),
                    TIMER_TICK => self.tick(),
                    TIMER_CAP => self.commit_cap(),
                    TIMER_NOTICE => {
                        off_timer(self.window, TIMER_NOTICE);
                        self.live.notice.clear();
                        self.draw();
                    }
                    _ => (),
                },
                WM_HOTKEY => self.key(m.wParam.0),
                WM_ASK => {
                    for ask in self.shared.take_asks() {
                        self.answer(ask);
                    }
                }
                WM_SETTINGS => self.settings_changed(),
                WM_REFLEX => self.others.reflex_scanned(m.wParam.0 as u32, m.lParam.0 != 0),
                WM_STARTED => self.program_started(m.wParam.0 as u32),
                WM_PACER => self.limit(),
                WM_DRIVER => self.driver_news(),
                WM_FRONT => self.sample(),
                WM_DISPLAYS => {
                    self.detector.displays_changed();
                    self.display_stale = true;
                    self.sample();
                }
                WM_TAB => {
                    if self.shared.tab() == Some(crate::app::Tab::Hdr) {
                        // Windows' settings may have changed meanwhile.
                        (self.display_stale, self.auto_hdr.0) = (true, 0);
                    }
                    self.tick();
                    self.publish();
                }
                WM_STOP => break,
                // SAFETY: as above.
                _ => _ = unsafe { DispatchMessageW(&m) },
            }
        }
        self.pause();
        self.overlay.draw(&self.live, &self.config, Show::Hidden);
        self.limiter.stop();
    }

    // ---- the game in front ----

    fn set_sample(&mut self, ms: u32) {
        if ms != self.sample_ms {
            self.sample_ms = ms;
            on_timer(self.window, TIMER_SAMPLE, ms);
        }
    }

    fn sample(&mut self) {
        if self.live.paused {
            return;
        }
        let was = (self.live.in_front, self.live.game.as_ref().map(|g| g.pid));
        self.look();
        if (self.live.in_front, self.live.game.as_ref().map(|g| g.pid)) != was {
            self.hold_keys();
            self.set_tick();
            self.publish();
            self.draw();
        }
    }

    fn look(&mut self) {
        let c = self.config.clone();
        let picked = if self.limiter.view.picked { self.limiter.view.exe.clone() } else { String::new() };
        let window = win::foreground_window();
        let app = window.and_then(|w| Some((w, self.detector.candidate(w, &c.set, &c.rules, &picked)?)));
        let Some((window, app)) = app else {
            self.candidate = (0, 0);
            self.live.in_front = false;
            self.without += 1;
            if self.without >= 2 && self.live.game.as_ref().is_some_and(|g| !win::is_running(g.pid)) {
                self.leave_game();
            }
            self.set_sample(IDLE_MS);
            return;
        };
        self.without = 0;
        self.set_sample(ACTIVE_MS);
        if self.candidate.0 != window.0 as isize {
            self.candidate = (window.0 as isize, 0);
        }
        self.candidate.1 += 1;
        if self.candidate.1 < 3 {
            return;
        }
        if self.session.pid != app.pid {
            self.watch_game(app.pid, file_name(&app.path));
        }
        let (inside, driver) = (self.in_game(app.pid), self.driver_side(app.pid));
        let path = self.trace.path();
        let Some(game) = self.detector.measure(window, app, &c.set, path, inside, driver) else { return };
        self.live.in_front = true;
        let new = self.live.game.as_ref().is_none_or(|g| g.pid != game.pid);
        if new {
            self.hint_new_game(&game);
            self.display_stale = true;
        }
        if self.live.game.as_ref().is_some_and(|g| g.monitor != game.monitor) {
            self.display_stale = true;
        }
        self.max_hz = game.max_hz.into();
        let seen = Seen {
            pid: game.pid,
            window: game.window,
            path: &game.path,
            model: &game.model,
            traced: game.trace == trace::State::Running,
        };
        let events = std::mem::take(&mut self.system);
        let changed = self.others.update(seen, &mut self.detector.modules, events, &self.shared);
        if changed || new {
            self.surroundings();
        }
        self.ask_about_dlss(game.pid);
        self.live.game = Some(Arc::new(game));
        if new {
            self.limit();
        }
    }

    /// Another game to measure; 0: none.
    fn watch_game(&mut self, pid: u32, exe: &str) {
        let batch = self.trace.take();
        self.take_in(batch, false);
        self.session.switch(pid, exe, self.config.set.vrr_min_hz);
        self.trace.set_target(pid);
        self.system.clear();
        self.live.dlss = None;
        self.dlss = DlssAsk { pid, ..DlssAsk::default() };
    }

    fn leave_game(&mut self) {
        self.watch_game(0, "");
        self.others = Others::default();
        self.live.game = None;
        self.live.in_front = false;
        self.limiter.hdr_compare = false;
        self.ram = None;
        self.surroundings();
        self.measured(true);
        self.limit();
    }

    /// What the limiter's DLL reads in the game about its upscaler.
    fn in_game(&self, pid: u32) -> InGame {
        let live = &self.limiter.view.live;
        if live.pid != pid || !self.limiter.view.ready() {
            return InGame::default();
        }
        let size = |(w, h): (u32, u32)| (w.min(1 << 16) as i32, h.min(1 << 16) as i32);
        InGame {
            hooked: true,
            recent: live.upscale_tick != 0 && ticks().saturating_sub(live.upscale_tick) < 2000,
            upscaler: live.upscaler,
            quality: live.upscaler_quality,
            preset: live.upscaler_preset,
            render: size(live.render),
            output: size(live.output),
        }
    }

    fn driver_side(&self, pid: u32) -> DriverSide {
        let mut out = DriverSide::default();
        if self.limiter.view.pid == pid
            && let Some(p) = &self.limiter.view.profile
        {
            out.supplies |= bits(p.driver_dlss);
            out.forced = [p.sr_preset, p.rr_preset, p.fg_preset];
        }
        if self.dlss.pid == pid
            && let Some(s) = &self.live.dlss
        {
            out.supplies |= bits(s.from_driver);
            out.applied = [s.sr_preset, s.rr_preset, s.fg_preset];
        }
        out
    }

    /// When the game's DLLs change, then every 5 seconds at most 6 times, until it has started each part it loaded.
    fn ask_about_dlss(&mut self, pid: u32) {
        let parts = self.detector.dlss_parts();
        if parts == 0 || !matches!(self.limiter.view.driver, drs::Driver::Here(_)) {
            return;
        }
        let now = ticks();
        let ask = &mut self.dlss;
        let started = self.live.dlss.as_ref().map_or(0, |s| bits(s.started));
        let changed = ask.asks == 0 || ask.modules != self.detector.modules.version;
        let waiting = started & parts != parts && ask.asks < 6 && now - ask.at >= 5000;
        if changed || waiting {
            ask.asks = if changed { 1 } else { ask.asks + 1 };
            (ask.at, ask.modules) = (now, self.detector.modules.version);
            self.limiter.drs.ask(Job::DlssState { pid });
        }
    }

    /// Copies what runs around the game to where it is shown.
    fn surroundings(&mut self) {
        let o = &self.others;
        self.live.others = Around {
            pid: o.pid(),
            findings: o.findings.clone(),
            closable: o.closable.clone(),
            notice_until: o.notice_until,
            reflex: o.reflex,
            modules_readable: o.modules_readable(),
            no_frame_gen: o.pid() != 0 && o.frame_gen_tools(self.amd) == 0,
        };
        let count = o.findings.iter().filter(|f| f.kind == flatline_core::overlays::Kind::Conflict).count();
        self.limiter.view.conflicts = Conflicts { count, short: o.conflicts_short.clone(), names: o.conflicts.clone() };
    }

    /// Once for an app that may not be a game: how to say so. Never for games from a store or with a game engine.
    fn hint_new_game(&mut self, game: &Game) {
        let c = self.config.clone();
        let key = c.set.not_a_game_key.trim();
        let name = lower(&game.exe);
        if key.is_empty()
            || self.detector.verdict(&c.set, &game.path) != Verdict::Unlisted
            || c.rules.get(&game.exe).is_some()
            || games::game_signals(&game.path, &self.detector.modules.of(game.pid).paths).evidence == Evidence::Strong
            || split_list(&c.set.hinted_games).contains(&name)
        {
            return;
        }
        self.shared.edit(|c| _ = toggle_list_item(&mut c.set.hinted_games, &name));
        self.say(format!("New game: {} · {key} if it isn't one", game.exe), game.monitor);
    }

    /// Adds the app to "Never treat as games" or takes it off, so the shortcut undoes itself.
    fn toggle_game(&mut self, path: &str, monitor: isize) {
        let c = self.config.clone();
        let name = file_name(path).to_owned();
        if name.is_empty() || is_ours(path) {
            return;
        }
        let key = c.set.not_a_game_key.trim();
        let undo = if key.is_empty() { String::new() } else { format!(" · {key} undoes") };
        let text = match self.detector.verdict(&c.set, path) {
            Verdict::BuiltIn(_) | Verdict::WindowsFolder => format!("{name} is never treated as a game"),
            Verdict::UserBlocked => {
                self.shared.edit(|c| _ = toggle_list_item(&mut c.set.exclusions, &name));
                format!("{name}: a game again{undo}")
            }
            verdict => {
                self.shared.edit(|c| {
                    if verdict == Verdict::UserAllowed {
                        toggle_list_item(&mut c.set.always_games, &name);
                    }
                    toggle_list_item(&mut c.set.exclusions, &name);
                });
                self.config = self.shared.config();
                self.forget(&name);
                format!("{name}: not a game{undo}")
            }
        };
        self.config = self.shared.config();
        self.sample();
        self.say(text, monitor);
        self.publish();
    }

    /// Lets go of an app that is no longer a game: no measuring, no cap.
    fn forget(&mut self, name: &str) {
        let is = |exe: &str| lower(exe) == lower(name);
        if self.limiter.view.has_game() && is(&self.limiter.view.exe) {
            self.limiter.forget();
        }
        if self.live.game.as_ref().is_some_and(|g| is(&g.exe)) || is(&self.session.exe) {
            self.leave_game();
        }
    }

    fn program_started(&mut self, pid: u32) {
        if self.live.paused || pid == 0 || self.live.normal_runs {
            return;
        }
        if self.display_stale {
            self.read_display();
        }
        let display = self.live.display.unwrap_or_default();
        self.limiter.started(&self.config, pid, &display);
    }

    // ---- what is measured ----

    /// Something on screen shows live values.
    fn busy(&self) -> bool {
        use crate::app::Tab;
        if self.live.paused {
            return false;
        }
        let covered =
            self.live.in_front && self.live.game.as_ref().is_some_and(|g| self.shared.window_monitor() == g.monitor);
        self.live.in_front && self.config.set.overlay_shown
            || self.session.verifying()
            || self.preview().is_some()
            || matches!(self.shared.tab(), Some(Tab::Overview | Tab::Analyzer)) && self.session.pid != 0 && !covered
    }

    fn set_tick(&mut self) {
        let ms = if self.busy() { TICK_MS } else { SLOW_TICK_MS };
        if ms != self.tick_ms {
            self.tick_ms = ms;
            on_timer(self.window, TIMER_TICK, ms);
        }
    }

    /// The Overlay tab is open and Flatline's window is in front: the display to show the sample on.
    fn preview(&self) -> Option<isize> {
        (self.shared.tab() == Some(crate::app::Tab::Overlay) && self.shared.window_in_front())
            .then(|| self.shared.window_monitor())
    }

    fn take_in(&mut self, batch: Batch, second: bool) {
        self.ticks = self.ticks.wrapping_add(1);
        let slow = self.tick_ms >= SLOW_TICK_MS;
        let game = self.live.game.as_ref().filter(|g| g.pid == self.session.pid);
        let display_hz = game.map_or(0, |g| g.hz).into();
        self.trace.set_companion(self.others.lossless_pid());
        let tick = Tick {
            phosphor: self.others.has_phosphor(),
            vrr_min_hz: self.config.set.vrr_min_hz,
            display_hz,
            frame_split: self.frame_split,
            tools: self.others.frame_gen_tools(self.amd),
            looked_inside: self.others.pid() == self.session.pid && self.session.pid != 0,
            show_rates: Item::RealFps.shown_in(self.config.set.items),
            in_front: self.live.in_front,
            values: slow || self.ticks.is_multiple_of(2),
            recent: slow || self.ticks.is_multiple_of(5),
            second,
        };
        if self.others.note_markers(batch.reflex) {
            self.surroundings();
        }
        if let Some((text, ms)) = self.session.add(&batch, tick) {
            self.say_for(text, ms, 0);
        }
        self.system.extend(batch.system);
        // Without a game nobody reads them.
        if self.live.game.is_none() {
            self.system.clear();
        }
    }

    fn tick(&mut self) {
        if self.live.paused {
            // Caps stay on.
            self.look_for_normal();
            self.limit();
            if self.shared.tab().is_some() {
                self.publish();
            }
            return;
        }
        let slow = self.tick_ms >= SLOW_TICK_MS;
        let next = self.ticks.wrapping_add(1);
        let second = slow || next.is_multiple_of(10);
        let values = slow || next.is_multiple_of(2);
        let batch = self.trace.take();
        self.take_in(batch, second);
        let finished = self.session.check_verification();
        if second {
            self.each_second();
        }
        let graph = Item::Graph.shown_in(self.config.set.items);
        let every = osd::RATES.get(self.config.set.rate).map_or(1, |r| r.1);
        let due = if slow || every <= 1 { values || graph } else { self.ticks.is_multiple_of(every) };
        let shown = self.shared.tab().is_some();
        if due || shown || finished {
            self.measured(values || finished);
        }
        if due {
            self.draw();
        }
        if shown && (values || finished) {
            self.publish();
        }
        self.set_tick();
    }

    /// Copies the session to where it is shown.
    fn measured(&mut self, all: bool) {
        let s = &self.session;
        let m = &mut self.live.measured;
        if s.pid != m.pid {
            *m = Measured { pid: s.pid, exe: s.exe.clone(), ..Measured::default() };
        }
        m.fast = s.fast;
        m.recent = s.recent;
        m.rates = s.rates;
        m.graph = Arc::new(s.graph(f64::from(self.config.set.graph_span).max(LIVE_SECONDS)));
        m.frequency = s.frequency();
        if all {
            m.message.clone_from(&s.message);
            m.verifying = s.verifying();
            m.loss = s.loss;
            m.truncated = s.analyzer.truncated();
            if s.verified.number != m.verified.number {
                m.verified = s.verified.clone();
            }
            // Over the whole session only for the pages that show it.
            if self.shared.tab().is_some() {
                m.whole = s.analyzer.stats();
                m.generated = s.generated();
            }
            self.live.latency = s.latency();
            self.live.latency_choice = s.latency_choice();
        }
    }

    fn look_for_normal(&mut self) {
        let normal = normal_flatline_runs();
        self.live.normal_runs = normal;
        self.limiter.view.normal_runs = normal;
    }

    fn each_second(&mut self) {
        self.look_for_normal();
        self.sync_watch();
        self.hold_keys();
        self.limit();
        let c = self.config.clone();
        // GPU power.
        let fresh = |tick: u64| tick != 0 && ticks().saturating_sub(tick) < 2500;
        self.live.sensors = self.sensors.latest();
        let watts = self.live.sensors.power_w.filter(|_| fresh(self.live.sensors.tick));
        // The game that is measured draws the power, whichever app the limiter works on.
        let game = if self.session.pid != 0 { self.session.pid } else { self.limiter.view.pid };
        for act in self.guard.tick(&c.set.power, watts, game, self.limiter.view.can_lower(&c), ticks()) {
            match act {
                // SAFETY: plays Windows' own warning sound.
                Act::Sound => unsafe {
                    if c.set.power.sound {
                        _ = MessageBeep(MB_ICONWARNING);
                    }
                },
                Act::Cap(_) => (),
                Act::Close(pid) => close_windows(pid),
            }
        }
        self.power_cap();
        // Memory of the game, only while the row shows.
        let wanted = c.set.overlay_shown && self.session.pid != 0 && Item::GameRam.shown_in(c.set.items);
        if !wanted {
            self.ram = None;
        } else if self.ram.as_ref().is_none_or(|(pid, _)| *pid != self.session.pid) {
            self.ram =
                win::open_process(self.session.pid, PROCESS_QUERY_LIMITED_INFORMATION).map(|h| (self.session.pid, h));
        }
        let bytes = self.ram.as_ref().and_then(|(_, h)| probe::working_set(h));
        self.live.game_ram_gb = bytes.map(|b| b as f64 / f64::from(1 << 30));
        self.live.skipped =
            self.detector.skipped.as_ref().map(|(exe, why)| format!("{exe}: {}", why.text())).unwrap_or_default();
        if self.cpu.back().is_none_or(|last| ticks() - last.at >= 5000) {
            self.cpu.push_back(self.cpu_now());
            if self.cpu.len() > 13 {
                self.cpu.pop_front();
            }
        }
    }

    /// The power guard's lower cap reaches the game, or is taken back.
    fn power_cap(&mut self) {
        let cap = (self.guard.capped != 0).then_some(self.config.set.power.cap_fps);
        if cap != self.limiter.view.power_cap {
            self.limiter.view.power_cap = cap;
            self.limiter.send_cap(&self.config);
        }
        self.live.power = self.guard.view(ticks());
    }

    fn cpu_now(&self) -> Cpu {
        Cpu {
            at: ticks(),
            process: win::cpu_time(None),
            // SAFETY: a number that always means the calling thread.
            engine: win::cpu_time(Some(unsafe { windows::Win32::System::Threading::GetCurrentThread() })),
            trace: self.trace.cpu_time(),
            sensors: self.sensors.cpu_time(),
            overlay: self.overlay.draw_ticks,
        }
    }

    /// Flatline's own use of the processor in the last minute, for the report.
    fn cpu_report(&self) -> String {
        let (Some(then), now) = (self.cpu.front(), self.cpu_now()) else { return "Not sampled yet.\n".into() };
        let wall = (now.at - then.at) as f64 * 10_000.0;
        if wall <= 0.0 {
            return "Not sampled yet.\n".into();
        }
        let cores = std::thread::available_parallelism().map_or(1, |n| n.get()) as f64;
        let mut frequency = 0;
        // SAFETY: writes one number.
        unsafe { _ = QueryPerformanceFrequency(&mut frequency) };
        let overlay = (now.overlay - then.overlay) as f64 * 1e7 / (frequency.max(1) as f64);
        let share =
            |used: f64| format!("{:.2}% ({:.1}% of one thread)", used / wall / cores * 100.0, used / wall * 100.0);
        let process = now.process.saturating_sub(then.process) as f64;
        let engine = now.engine.saturating_sub(then.engine) as f64;
        let trace = now.trace.saturating_sub(then.trace) as f64;
        let sensors = now.sensors.saturating_sub(then.sensors) as f64;
        format!(
            "Last {} s, as Task Manager counts it ({cores} logical CPUs):\nTotal: {}\nFrame capture (ETW): {}\n\
             Measuring and overlay thread: {}, of which overlay drawing {}\nGPU and CPU readings: {}\n\
             Window and other: {}\nOverlay redraws so far: {}, analyzer tick every {} ms\n",
            (now.at - then.at) / 1000,
            share(process),
            share(trace),
            share(engine),
            share(overlay.min(engine)),
            share(sensors),
            share((process - engine - trace - sensors).max(0.0)),
            self.overlay.draws,
            self.tick_ms
        )
    }

    // ---- caps and HDR ----

    fn limit(&mut self) {
        let c = self.config.clone();
        let hdr = self.shared.tab() == Some(crate::app::Tab::Hdr);
        if self.display_stale && (hdr || self.limiter.view.running() && self.limiter.view.rule(&c).loads_features()) {
            self.read_display();
        }
        let two = self.session.analyzer.recent_stats(2.0);
        let facts = Facts {
            session: (self.session.pid != 0).then_some((self.session.pid, self.session.exe.as_str())),
            max_hz: self.max_hz,
            recent_fps: if two.present_intervals >= 30 { two.avg_fps } else { 0.0 },
            reflex: if self.others.pid() == self.session.pid { self.others.reflex.supported() } else { None },
            display: self.live.display.unwrap_or_default(),
            now: ticks(),
        };
        self.limiter.tick(&c, &facts);
        if let Some(exe) = self.limiter.join_next.take() {
            self.shared.edit(|c| limiter::change_rule(c, &exe, |rule| rule.join_at_start = true));
        }
        let view = &self.limiter.view;
        self.live.hdr_compare = self.limiter.hdr_compare;
        self.live.hdr_game = view.running().then(|| {
            let g = self.live.game.as_ref().filter(|g| g.pid == view.pid);
            let ours = self.others.pid() == view.pid;
            if self.auto_hdr.0 != view.pid {
                let path = win::process_path(view.pid).unwrap_or_default();
                self.auto_hdr = (view.pid, hdr_display::auto_hdr_on() || hdr_display::auto_hdr_forced(&path));
            }
            hdr::Game {
                name: g.filter(|g| !g.title.is_empty()).map_or(&view.exe, |g| &g.title).clone(),
                signal: view.live.hdr_signal,
                guessed: view.live.hdr_guessed,
                made_by: view.live.hdr_made_by,
                tools: if ours { self.others.hdr_tools.iter().copied().collect() } else { Default::default() },
                reshade: ours && self.others.has_reshade(),
                rtx_hdr: view.profile.as_ref().is_some_and(|p| p.rtx_hdr),
                auto_hdr: self.auto_hdr.1,
            }
        });
    }

    fn read_display(&mut self) {
        self.display_stale = false;
        let monitor = match &self.live.game {
            Some(game) => game.monitor,
            None => self.shared.window_monitor(),
        };
        self.live.display = hdr_display::read(windows::Win32::Graphics::Gdi::HMONITOR(monitor as *mut _));
    }

    fn sync_watch(&mut self) {
        let wanted = !self.live.normal_runs && Limiter::watches_starts(&self.config);
        if !wanted {
            self.watch = None;
        } else if self.watch.is_none() && self.watch_failed.is_none_or(|at| ticks() - at >= 60_000) {
            self.watch = Watch::start(self.window, WM_STARTED);
            self.watch_failed = self.watch.is_none().then(ticks);
        }
    }

    /// The card's own settings, and which card it is when it isn't NVIDIA's.
    fn read_card(&mut self) {
        let nvidia = vrr::read();
        let split = nvidia.as_ref().and_then(|v| v.tweaks[gsync::FRAME_DOUBLING]);
        self.live.gsync.clone_from(&nvidia);
        self.frame_split = split.unwrap_or(gsync::TWEAKS[gsync::FRAME_DOUBLING].driver_default);
        if nvidia.is_none() {
            self.live.other_gpu = other_gpu::read();
            let vendor = self.live.other_gpu.as_ref().map(|g| g.vendor);
            self.limiter.view.other_card = vendor;
            self.amd = vendor == Some(flatline_core::other_gpu::Vendor::Amd);
        }
    }

    fn driver_news(&mut self) {
        let now = ticks();
        let data = self.limiter.data();
        for done in self.limiter.drs.take() {
            let ours = self.limiter.answer(&done, now);
            match done {
                Done::DlssState { pid, result } if pid == self.dlss.pid => self.live.dlss = result.ok(),
                Done::FixedRefreshNow(result) => self.live.fixed_refresh = Some(result),
                Done::FixedRefresh { result, .. } => {
                    self.live.fixed_refresh_error = result.err().unwrap_or_default();
                    self.limiter.drs.ask(Job::FixedRefreshNow);
                }
                Done::PresentMethod { result, .. } => self.live.present_method = Some(result),
                Done::UncapAll(result) => {
                    self.live.caps_message = match result {
                        Ok(text) | Err(text) => text,
                    }
                }
                _ => (),
            }
            if ours {
                self.live.capped_games = capped_games(&data);
            }
        }
        self.limit();
        self.publish();
    }

    // ---- the overlay ----

    /// A message on the overlay, long enough to read it: about 17 characters a second.
    fn say(&mut self, text: String, monitor: isize) {
        let ms = (text.chars().count() as u64 * 60).max(5000);
        self.say_for(text, ms, monitor);
    }

    fn say_for(&mut self, text: String, ms: u64, monitor: isize) {
        self.live.notice.clone_from(&text);
        self.live.notice_monitor = monitor;
        self.notice = (text, ticks() + ms, monitor);
        on_timer(self.window, TIMER_NOTICE, ms.min(60_000) as u32);
        self.draw();
    }

    fn draw(&mut self) {
        let c = self.config.clone();
        let show = if let Some(monitor) = self.preview() {
            Show::Preview(monitor)
        } else if self.live.in_front && c.set.overlay_shown && !self.live.paused {
            Show::Game
        } else if !self.live.notice.is_empty() {
            Show::Notice
        } else {
            Show::Hidden
        };
        let mask = if matches!(show, Show::Preview(_) | Show::Game) { c.set.items } else { 0 };
        self.sensors.request(Request {
            gpu: mask & osd::Group::Gpu.mask() & !osd::RISKY_ITEMS != 0,
            gpu_power: Item::GpuPower.shown_in(mask) || Guard::wanted(&c.set.power) && self.session.pid != 0,
            gpu_voltage: Item::GpuVoltage.shown_in(mask),
            cpu: mask & osd::Group::Cpu.mask() != 0,
        });
        self.live.sensors = self.sensors.latest();
        self.live.limiter = self.limiter.view.clone();
        self.live.power = self.guard.view(ticks());
        self.overlay.draw(&self.live, &c, show);
        self.live.overlay_too_tall = self.overlay.too_tall;
    }

    fn publish(&mut self) {
        self.live.limiter = self.limiter.view.clone();
        self.shared.publish(self.live.clone());
    }

    // ---- shortcuts ----

    /// Takes and gives back the shortcuts: with a game in front or without, and after a change of keys. One that was taken
    /// by another program is tried again each second.
    fn hold_keys(&mut self) {
        for (i, key) in KEYS.into_iter().enumerate() {
            let always = matches!(key, Key::Report | Key::NotAGame);
            let text = if self.live.in_front || always { key_text(&self.config, key).trim() } else { "" };
            if self.held[i].as_deref() == Some(text) || text.is_empty() && self.held[i].is_none() {
                continue;
            }
            // SAFETY: a shortcut of our own window.
            unsafe {
                if self.held[i].take().is_some() {
                    _ = UnregisterHotKey(Some(self.window), i as i32);
                }
                if let Some((modifiers, vk)) = hotkey::parse(text)
                    && RegisterHotKey(Some(self.window), i as i32, modifiers, vk).is_ok()
                {
                    self.held[i] = Some(text.to_owned());
                }
            }
        }
    }

    fn key(&mut self, id: usize) {
        let Some(key) = KEYS.get(id).copied() else { return };
        match key {
            Key::Overlay => {
                if self.guard.cancel() {
                    self.power_cap();
                } else {
                    self.shared.edit(|c| c.set.overlay_shown = !c.set.overlay_shown);
                    self.config = self.shared.config();
                }
                self.draw();
            }
            Key::Report => self.report(),
            Key::NotAGame => {
                let Some(window) = win::foreground_window() else { return };
                let pid = win::window_pid(window);
                if pid != std::process::id()
                    && let Some(path) = win::process_path(pid)
                {
                    self.toggle_game(&path, win::monitor_of_window(window).0 as isize);
                }
            }
            _ => self.cap_key(key),
        }
    }

    fn cap_key(&mut self, key: Key) {
        let c = self.config.clone();
        let monitor = self.live.game.as_ref().map_or(0, |g| g.monitor);
        let view = &self.limiter.view;
        if !view.has_game() {
            return self.say("Flatline: start a game first".into(), monitor);
        }
        let exe = view.exe.clone();
        if key == Key::Pacing {
            let next = if view.pacing(&c) == Pacing::Smooth { Pacing::LowLatency } else { Pacing::Smooth };
            let text = keys::pacing_text(next, view.using_live(&c));
            self.change(|c| {
                // New games start with the pacing picked last.
                c.set.pacing = next;
                limiter::change_rule(c, &exe, |rule| rule.pacing = Some(next));
            });
            return self.say(text, monitor);
        }
        if view.using_game(&c) {
            return self.say("This game uses its own limiter: set the cap in the game".into(), monitor);
        }
        let driver_cap = !view.using_live(&c) && view.method(&c) == Method::Driver;
        if key == Key::CapToggle {
            self.commit_cap();
            let (mode, fps) = keys::toggle_cap(&self.limiter.view.rule(&self.config));
            self.change(|c| limiter::change_rule(c, &exe, |rule| (rule.mode, rule.fps) = (mode, fps)));
            let text = keys::cap_text(mode, self.limiter.view.desired(&self.config), driver_cap);
            return self.say(text, monitor);
        }
        let manual = view.mode(&c) == CapMode::Manual;
        let from = if manual && view.drag > 0 { view.drag } else { view.desired(&c) };
        let step = if key == Key::CapUp { CAP_STEP } else { -CAP_STEP };
        let (mode, fps) = keys::step_cap(from, view.recommended(), step);
        if !manual {
            self.change(|c| limiter::change_rule(c, &exe, |rule| (rule.mode, rule.fps) = (mode, fps)));
        }
        self.limiter.view.drag = fps;
        self.limiter.send_cap(&self.config);
        on_timer(self.window, TIMER_CAP, CAP_COMMIT_MS);
        self.say(keys::cap_text(mode, fps, driver_cap), monitor);
    }

    /// Saves the cap the shortcuts stepped to.
    fn commit_cap(&mut self) {
        off_timer(self.window, TIMER_CAP);
        let fps = std::mem::take(&mut self.limiter.view.drag);
        if fps > 0 {
            let exe = self.limiter.view.exe.clone();
            self.change(|c| limiter::change_rule(c, &exe, |r| (r.mode, r.fps) = (CapMode::Manual, fps)));
        }
    }

    /// Changes settings from the engine and uses them at once.
    fn change(&mut self, f: impl FnOnce(&mut Config)) {
        self.shared.edit(f);
        self.config = self.shared.config();
        self.limit();
    }

    fn settings_changed(&mut self) {
        let old = std::mem::replace(&mut self.config, self.shared.config());
        let (old, new) = (&old.set, &self.config.set);
        if old.latency_input != new.latency_input {
            self.trace.set_input(new.latency_input);
            self.session.input_tracking_changed();
        }
        if (&old.exclusions, &old.always_games) != (&new.exclusions, &new.always_games) {
            self.sample();
        }
        self.hold_keys();
        self.limit();
        self.set_tick();
        self.draw();
        if self.shared.tab().is_some() {
            self.publish();
        }
    }

    // ---- requests ----

    fn pause(&mut self) {
        self.leave_game();
        self.live.paused = true;
        self.watch = None;
        self.guard = Guard::default();
        self.power_cap();
        self.live.hdr_game = None;
        self.hold_keys();
    }

    fn report(&mut self) {
        self.live.cpu_use = self.cpu_report();
        self.live.started.clone_from(&self.session.started);
        self.live.latency_report = self.session.latency_report(self.config.set.latency_input);
        self.measured(true);
        self.live.measured.whole = self.session.analyzer.stats();
        self.live.measured.generated = self.session.generated();
        self.live.sensors = self.sensors.latest();
        self.live.reports += 1;
        self.publish();
    }

    fn answer(&mut self, ask: Ask) {
        match ask {
            Ask::Pause(true) => {
                off_timer(self.window, TIMER_SAMPLE);
                self.sample_ms = 0;
                self.pause();
                self.set_tick();
            }
            Ask::Pause(false) => {
                self.live.paused = false;
                self.set_sample(ACTIVE_MS);
                self.set_tick();
                self.sample();
            }
            Ask::Pick(app) => {
                self.limiter.pick(app);
                self.limit();
            }
            Ask::Drag(fps) => {
                self.limiter.view.drag = fps;
                self.limiter.send_cap(&self.config);
                return;
            }
            Ask::RemoveCaps => {
                let exe = self.limiter.view.exe.clone();
                self.change(|c| _ = limiter::remove_all_caps(c, &exe));
                self.limiter.pacer.release_others();
                self.limiter.drs.ask(Job::UncapAll);
            }
            Ask::Driver(job) => self.limiter.drs.ask(job),
            Ask::GsyncChanged => self.read_card(),
            Ask::RecordLatency(side) => self.session.record_latency(side),
            Ask::ClearLatency => self.session.clear_latency(),
            Ask::Verify => {
                if let Err(why) = self.session.start_verifying() {
                    self.session.message = why;
                }
            }
            Ask::Reset => self.session.reset(self.config.set.vrr_min_hz),
            Ask::ExportFrames(path) => self.session.export(&path),
            Ask::CheckOthers => {
                self.others.refresh(&mut self.detector.modules);
                self.surroundings();
                self.live.checks += 1;
            }
            Ask::NotAGame => {
                let (path, monitor) = match &self.live.game {
                    Some(g) => (g.path.clone(), g.monitor),
                    None => (self.limiter.view.exe.clone(), 0),
                };
                self.toggle_game(&path, monitor);
            }
            Ask::HdrCompare(on) => {
                self.limiter.hdr_compare = on;
                self.limit();
            }
            Ask::Say(text) => return self.say_for(text, 3000, 0),
            Ask::Report => return self.report(),
        }
        self.measured(true);
        self.draw();
        self.publish();
    }
}

fn bits(p: Parts) -> u32 {
    [(p.sr, dlss::SR), (p.rr, dlss::RR), (p.fg, dlss::FG)].into_iter().filter(|x| x.0).map(|x| x.1).sum()
}
