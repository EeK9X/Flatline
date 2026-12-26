//! What the window and the engine share: the settings and each game's rule, what the engine sees, and requests.
//!
//! The engine (`engine`) measures the game, draws the overlay and holds the caps on its own thread, so nothing in the
//! window, an open question included, can stop it. Both sides may change settings; the window writes the file.

use crate::app::{TABS, Tab};
use crate::engine::{self, Ask, Live};
use crate::win;
use appkit::sys;
use appkit::window::Sender;
use flatline_core::rules::Rules;
use flatline_core::settings::Settings;
use std::sync::atomic::{AtomicIsize, AtomicUsize, Ordering::Relaxed};
use std::sync::{Arc, Mutex, MutexGuard, PoisonError};
use windows::Win32::Foundation::HWND;
use windows::Win32::UI::WindowsAndMessaging::{GetForegroundWindow, IsIconic, IsWindowVisible, WM_APP};

/// Told to the window: the settings changed, or the engine has news.
pub const SETTINGS: u32 = 1;
pub const NEWS: u32 = 2;
/// Whether Start with Windows is on.
pub const AUTOSTART: u32 = 3;
/// Told to the engine: the same, or a request is waiting.
pub const WM_SETTINGS: u32 = WM_APP + 1;
pub const WM_ASK: u32 = WM_APP + 2;
/// To the engine: a game's files were read for signs of Reflex (its number, found).
pub const WM_REFLEX: u32 = WM_APP + 3;

#[derive(Clone, Default)]
pub struct Config {
    pub set: Settings,
    pub rules: Rules,
}

pub struct Shared {
    config: Mutex<Arc<Config>>,
    live: Mutex<Arc<Live>>,
    asks: Mutex<Vec<Ask>>,
    window: Sender,
    engine: AtomicIsize,
    /// The visible window (0: not made yet) and its tab.
    main: AtomicIsize,
    tab: AtomicUsize,
}

/// A thread that panicked while holding it ends the program anyway.
fn lock<T>(m: &Mutex<T>) -> MutexGuard<'_, T> {
    m.lock().unwrap_or_else(PoisonError::into_inner)
}

impl Shared {
    pub fn new(config: Config, window: Sender) -> Arc<Self> {
        Arc::new(Self {
            config: Mutex::new(Arc::new(config)),
            live: Mutex::default(),
            asks: Mutex::default(),
            window,
            engine: AtomicIsize::new(0),
            main: AtomicIsize::new(0),
            tab: AtomicUsize::new(0),
        })
    }

    /// The settings as they are now. Cheap: nothing is copied.
    pub fn config(&self) -> Arc<Config> {
        lock(&self.config).clone()
    }

    /// Changes settings and tells both sides.
    pub fn edit(&self, change: impl FnOnce(&mut Config)) {
        {
            let mut config = lock(&self.config);
            let before = config.clone();
            change(Arc::make_mut(&mut config));
            if before.set == config.set && before.rules == config.rules {
                return;
            }
        }
        self.window.send(SETTINGS, 0);
        self.tell_engine(WM_SETTINGS);
    }

    pub fn live(&self) -> Arc<Live> {
        lock(&self.live).clone()
    }

    /// Shows it when something changed: an open window without a game has nothing to draw.
    pub fn publish(&self, live: Live) {
        let mut now = lock(&self.live);
        if **now != live {
            *now = Arc::new(live);
            self.window.send(NEWS, 0);
        }
    }

    pub fn ask(&self, ask: Ask) {
        lock(&self.asks).push(ask);
        self.tell_engine(WM_ASK);
    }

    pub fn take_asks(&self) -> Vec<Ask> {
        std::mem::take(&mut lock(&self.asks))
    }

    /// The engine's window, once it exists.
    pub fn set_engine(&self, window: HWND) {
        self.engine.store(window.0 as isize, Relaxed);
    }

    fn tell_engine(&self, message: u32) {
        self.post_engine(message, 0, 0);
    }

    /// From any thread.
    pub fn post_engine(&self, message: u32, w: usize, l: isize) {
        let window = self.engine.load(Relaxed);
        if window != 0 {
            sys::post(HWND(window as *mut _), message, w, l);
        }
    }

    /// The window says which tab it shows, so the engine measures only what is looked at. `again`: it just came back.
    pub fn show_tab(&self, window: HWND, tab: Tab, again: bool) {
        let new = self.main.swap(window.0 as isize, Relaxed) == 0;
        if self.tab.swap(tab as usize, Relaxed) != tab as usize || new || again {
            self.tell_engine(engine::WM_TAB);
        }
    }

    fn window(&self) -> HWND {
        HWND(self.main.load(Relaxed) as *mut _)
    }

    /// The tab on screen; None while the window is closed or minimized.
    pub fn tab(&self) -> Option<Tab> {
        let w = self.window();
        // SAFETY: questions about a window; one that is gone answers no.
        let shown = !w.is_invalid() && unsafe { IsWindowVisible(w).as_bool() && !IsIconic(w).as_bool() };
        if shown { TABS.get(self.tab.load(Relaxed)).copied() } else { None }
    }

    pub fn window_in_front(&self) -> bool {
        // SAFETY: no arguments.
        !self.window().is_invalid() && unsafe { GetForegroundWindow() } == self.window()
    }

    /// The display Flatline's window is on, or the main one.
    pub fn window_monitor(&self) -> isize {
        win::monitor_of_window(self.window()).0 as isize
    }
}
