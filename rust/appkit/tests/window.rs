//! A small app in a real window, used from outside like a person would. Needs a desktop.

use std::thread::sleep;
use std::time::Duration;

use appkit::AppInfo;
use appkit::geom::rect;
use appkit::sys::Wide;
use appkit::theme::{self, Mode};
use appkit::ui::Ui;
use appkit::window::{self, App, Event, Host, Options, WM_TEST_PRESS, WM_TEST_QUERY, query};
use windows::Win32::Foundation::*;
use windows::Win32::UI::HiDpi::*;
use windows::Win32::UI::Input::KeyboardAndMouse::*;
use windows::Win32::UI::WindowsAndMessaging::*;

static INFO: AppInfo = AppInfo {
    name: "appkit test",
    id: "appkit-window-test",
    version: "1.0.0",
    settings_file: "settings.ini",
    data_files: &[],
    shipped: &[],
    import_from: &[],
    update_repo: "",
    update_branch: "",
};
const DESIGN: (f32, f32) = (700.0, 900.0);
const MIN_H: f32 = 600.0;
const TABS: u32 = 100;
const BUTTON: u32 = 200;
const SHOW: u32 = 1;
const HIDE: u32 = 2;
const EXIT: u32 = 3;
/// Plus 1 for Ctrl and 2 for Shift.
const HOLD: u32 = 10;

struct Page {
    tab: usize,
}

impl App for Page {
    fn frame(&mut self, ui: &mut Ui) {
        if let Some(t) = ui.tabs(TABS, rect(0.0, 0.0, 600.0, 40.0), &["One", "Two", "Three"], self.tab, None) {
            self.tab = t;
        }
        let view = rect(0.0, 40.0, ui.w, ui.h - 40.0);
        ui.scroll(1, view, |ui, v| {
            ui.click(BUTTON, rect(20.0, v.y + 20.0, 100.0, 32.0));
            2000.0
        });
    }
    fn event(&mut self, host: &'static Host, e: Event) {
        match e {
            Event::Command(SHOW) => host.show(),
            Event::Command(HIDE) | Event::Close => host.hide(),
            Event::Command(EXIT) => host.exit(),
            Event::Command(n) if n >= HOLD => {
                let mut keys = [0u8; 256];
                keys[VK_CONTROL.0 as usize] = if (n - HOLD) & 1 != 0 { 0x80 } else { 0 };
                keys[VK_SHIFT.0 as usize] = if (n - HOLD) & 2 != 0 { 0x80 } else { 0 };
                // SAFETY: the keyboard state of this thread only.
                unsafe { _ = SetKeyboardState(&keys) };
            }
            _ => {}
        }
    }
    fn query(&mut self, ui: &Ui, what: usize) -> Option<isize> {
        [self.tab as isize, ui.w.round() as isize, ui.focus() as isize].get(what).copied()
    }
}

fn find(class: &str) -> HWND {
    let class = Wide::new(class);
    for _ in 0..100 {
        // SAFETY: the name outlives the call.
        if let Ok(h) = unsafe { FindWindowW(class.p(), None) } {
            return h;
        }
        sleep(Duration::from_millis(50));
    }
    panic!("no window");
}
fn send(h: HWND, msg: u32, wp: usize) -> isize {
    // SAFETY: a message without pointers.
    unsafe { SendMessageW(h, msg, Some(WPARAM(wp)), None).0 }
}
fn place_of(h: HWND) -> (i32, i32, i32, i32) {
    let mut r = RECT::default();
    // SAFETY: r is ours.
    unsafe { _ = GetWindowRect(h, &mut r) };
    (r.left, r.top, r.right - r.left, r.bottom - r.top)
}

fn steps() {
    let tray = find("appkit-window-test.Tray");
    let command = |n: u32| {
        send(tray, WM_COMMAND, n as usize);
        sleep(Duration::from_millis(100));
    };
    command(SHOW);
    let h = find("appkit-window-test.Main");
    let own = |n: usize| send(h, WM_TEST_QUERY, query::OWN + n);
    let q = |n: usize| send(h, WM_TEST_QUERY, n);
    let key = |k: VIRTUAL_KEY| {
        send(h, WM_KEYDOWN, k.0 as usize);
        send(h, WM_TEST_PRESS, 9999); // draws
    };
    q(0);

    // The page gets its least height, also at the largest text size on a small or zoomed screen.
    let home = place_of(h);
    assert!(q(query::VIEW_H) >= MIN_H as isize - 1, "view {}", q(query::VIEW_H));
    assert!(own(1) >= DESIGN.0 as isize - 1);

    // Shown again after being hidden: the default size and place, after a drag and after maximizing.
    // SAFETY: a window of this program.
    unsafe { _ = SetWindowPos(h, None, 5, 5, home.2 - 60, home.3 - 40, SWP_NOZORDER) };
    assert_ne!(place_of(h), home);
    command(SHOW);
    assert_ne!(place_of(h), home, "showing an open window leaves it alone");
    command(HIDE);
    command(SHOW);
    assert_eq!(place_of(h), home);
    // SAFETY: as above.
    unsafe { _ = ShowWindow(h, SW_MAXIMIZE) };
    send(h, WM_TEST_PRESS, 9999);
    // SAFETY: as above.
    assert!(unsafe { IsZoomed(h) }.as_bool());
    assert!(q(query::VIEW_H) >= MIN_H as isize - 1, "maximized: view {}", q(query::VIEW_H));
    command(HIDE);
    command(SHOW);
    // SAFETY: as above.
    assert!(!unsafe { IsZoomed(h) }.as_bool());
    assert_eq!(place_of(h), home);

    // Down and Up scroll until the keyboard has moved the focus.
    key(VK_DOWN);
    assert_eq!(q(query::SCROLL), 64);
    key(VK_DOWN);
    key(VK_UP);
    assert_eq!(q(query::SCROLL), 64);
    key(VK_UP);
    key(VK_UP);
    assert_eq!(q(query::SCROLL), 0);

    // Ctrl+Tab from anywhere, round and round; Left and Right on a tab.
    command(HOLD + 1);
    key(VK_TAB);
    assert_eq!((own(0), own(2)), (1, TABS as isize + 1));
    key(VK_TAB);
    key(VK_TAB);
    assert_eq!(own(0), 0);
    command(HOLD + 3);
    key(VK_TAB);
    assert_eq!(own(0), 2);
    command(HOLD);
    key(VK_RIGHT);
    assert_eq!(own(0), 2, "the last tab is the end");
    key(VK_LEFT);
    assert_eq!((own(0), own(2)), (1, TABS as isize + 1));
    // Tab still goes from control to control, and arrows leave other controls alone.
    key(VK_TAB);
    key(VK_TAB);
    assert_eq!(own(2), BUTTON as isize);
    key(VK_LEFT);
    assert_eq!((own(0), own(2)), (1, TABS as isize + 2));
}

#[test]
fn a_window_from_start_to_end() {
    // SAFETY: what an app's manifest asks for.
    unsafe { _ = SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2) };
    theme::set(Mode::Dark, 150);
    let user = std::thread::spawn(|| {
        let done = std::panic::catch_unwind(steps);
        send(find("appkit-window-test.Tray"), WM_COMMAND, EXIT as usize);
        done
    });
    let options =
        Options { design: DESIGN, min_h: MIN_H, maximize: true, largest: f32::INFINITY, ..Options::default() };
    window::run(&INFO, options, |_| Page { tab: 0 });
    assert!(user.join().unwrap().is_ok());
}
