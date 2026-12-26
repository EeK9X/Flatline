//! A small app in a real window, used from outside like a person would. Needs a desktop.

use std::thread::sleep;
use std::time::Duration;

use appkit::AppInfo;
use appkit::dialog::{Dialog, OK};
use appkit::geom::rect;
use appkit::sys::Wide;
use appkit::theme::{self, DARK, LIGHT, Mode, Palette, rgb};
use appkit::ui::{Kind, TextBox, Ui};
use appkit::window::{self, App, Event, Host, Item, Options, Raw, WM_TEST_PRESS, WM_TEST_QUERY, query};
use windows::Win32::Foundation::*;
use windows::Win32::Graphics::Gdi::{ClientToScreen, GetDC, GetPixel, ReleaseDC};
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
const OFF: u32 = 201;
const BOX: u32 = 202;
const SHOW: u32 = 1;
const HIDE: u32 = 2;
const EXIT: u32 = 3;
const ASK: u32 = 4;
const MENU: u32 = 5;
const TYPE: u32 = 6;
const GREEN: u32 = 7;
const STANDARD: u32 = 8;
/// Plus 1 for Ctrl and 2 for Shift.
const HOLD: u32 = 10;

#[derive(Default)]
struct Page {
    tab: usize,
    typed: String,
    timers: isize,
    f11: isize,
    alt_enter: isize,
}

impl App for Page {
    fn frame(&mut self, ui: &mut Ui) {
        if let Some(t) = ui.tabs(TABS, rect(0.0, 0.0, 600.0, 40.0), &["One", "Two", "Three"], self.tab, None) {
            self.tab = t;
        }
        let view = rect(0.0, 40.0, ui.w, ui.h - 40.0);
        ui.scroll(1, view, |ui, v| {
            ui.click(BUTTON, rect(20.0, v.y + 20.0, 100.0, 32.0));
            ui.enabled(false, |ui| ui.button(OFF, rect(140.0, v.y + 20.0, 100.0, 32.0), "Off", Kind::Normal));
            ui.tip("Why it is off");
            ui.text_box(BOX, rect(260.0, v.y + 20.0, 200.0, 32.0), &mut self.typed, TextBox::default());
            2000.0
        });
    }
    fn input(&mut self, _ui: &mut Ui, raw: Raw) -> bool {
        let mine = matches!(raw, Raw::Key { vk, alt: true, .. } if vk == VK_RETURN.0);
        self.alt_enter += mine as isize;
        mine
    }
    fn event(&mut self, host: &'static Host, e: Event) {
        match e {
            Event::Command(SHOW) => host.show(),
            Event::Command(HIDE) | Event::Close => host.hide(),
            Event::Command(EXIT) => host.exit(),
            Event::Command(TYPE) => host.focus(BOX),
            Event::Command(MENU) => _ = host.menu_at(&[Item::new(1, "One")], Some((50.0, 50.0))),
            Event::Command(n @ (GREEN | STANDARD)) => {
                static OWN: (Palette, Palette) = (Palette { surface2: rgb(0x107C10), ..DARK }, LIGHT);
                theme::set_palettes((n == GREEN).then_some(&OWN));
                host.apply_look();
            }
            Event::Command(ASK) => {
                host.timer(1, 10, 0);
                Dialog::new(INFO.name, "Wait", "").button(OK, "OK", Kind::Primary).show(host.main_window());
                host.timer(1, 0, 0);
                self.timers = 0;
            }
            Event::Timer(1) => self.timers += 1,
            Event::Key { vk, .. } if vk == VK_F11.0 => self.f11 += 1,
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
        [self.tab as isize, ui.w.round() as isize, ui.focus() as isize, self.timers, self.f11, self.alt_enter]
            .get(what)
            .copied()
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

/// Pixels per unit.
fn home_scale(h: HWND) -> f32 {
    let mut r = RECT::default();
    // SAFETY: r is ours.
    unsafe { _ = GetClientRect(h, &mut r) };
    r.right as f32 / send(h, WM_TEST_QUERY, query::OWN + 1) as f32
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

    // A text box leaves F11 and Alt+Enter to the app, and takes letters without losing the last one.
    let wait = |ms| sleep(Duration::from_millis(ms));
    command(TYPE);
    wait(200);
    // SAFETY: the class name is a constant.
    let edit = unsafe { FindWindowExW(Some(h), None, windows::core::w!("Edit"), None) }.unwrap();
    let post = |w: HWND, msg: u32, wp: usize, lp: isize| {
        // SAFETY: a message without pointers.
        unsafe { PostMessageW(Some(w), msg, WPARAM(wp), LPARAM(lp)) }.unwrap();
        wait(100);
    };
    post(edit, WM_KEYDOWN, VK_F11.0 as usize, 0);
    post(edit, WM_SYSKEYDOWN, VK_RETURN.0 as usize, 1 << 29);
    assert_eq!((own(4), own(5)), (1, 1));
    post(edit, WM_CHAR, b'a' as usize, 0);
    command(TYPE);
    post(edit, WM_CHAR, b'b' as usize, 0);
    assert_eq!(send(edit, WM_GETTEXTLENGTH, 0), 2);

    // After a look at another window the text box has the keyboard again, and what is selected stays.
    let focus = || {
        let mut g = GUITHREADINFO { cbSize: size_of::<GUITHREADINFO>() as u32, ..Default::default() };
        // SAFETY: a structure of our own.
        unsafe { GetGUIThreadInfo(GetWindowThreadProcessId(h, None), &mut g) }.unwrap();
        g.hwndFocus
    };
    assert_eq!(focus(), edit);
    for w in [tray, h] {
        // SAFETY: windows of this program.
        unsafe { _ = SetForegroundWindow(w) };
        wait(200);
    }
    assert_eq!(focus(), edit);
    post(edit, WM_CHAR, b'c' as usize, 0);
    assert_eq!(send(edit, WM_GETTEXTLENGTH, 0), 3);

    // Other colors while the window is open, in Windows' own text box too.
    let box_color = || {
        let (_, _, w, t) = place_of(edit);
        // SAFETY: a window of this program; its DC is given back.
        unsafe {
            let dc = GetDC(Some(edit));
            let c = GetPixel(dc, w - 2, t - 2);
            ReleaseDC(Some(edit), dc);
            c.0.swap_bytes() >> 8
        }
    };
    for (n, color) in [(GREEN, rgb(0x107C10)), (STANDARD, DARK.surface2)] {
        command(n);
        wait(200);
        assert_eq!(box_color(), color.0 & 0xFF_FFFF);
    }

    // A control that is off still says why.
    let s = home_scale(h);
    let (x, y) = ((190.0 * s) as i32, (76.0 * s) as i32);
    let mut p = POINT { x, y };
    // SAFETY: our own window and point.
    unsafe {
        _ = ClientToScreen(h, &mut p);
        _ = SetCursorPos(p.x, p.y);
    }
    post(h, WM_MOUSEMOVE, 0, (y as isize) << 16 | x as isize);
    wait(700);
    assert_eq!(q(query::TIP), OFF as isize);

    // A menu gives the keyboard back.
    // SAFETY: reads which window is in front.
    let front = || unsafe { GetForegroundWindow() };
    // SAFETY: a window of this program.
    unsafe { _ = SetForegroundWindow(h) };
    assert_eq!(front(), h);
    post(tray, WM_COMMAND, MENU as usize, 0);
    wait(300);
    assert_ne!(front(), h);
    post(tray, WM_CANCELMODE, 0, 0);
    wait(200);
    assert_eq!(front(), h);

    // Timers don't pile up while a question is open.
    post(tray, WM_COMMAND, ASK as usize, 0);
    let d = find("TDialog");
    wait(1500);
    post(d, WM_COMMAND, OK as usize, 0);
    wait(300);
    assert!(own(3) <= 2, "{} timers at once", own(3));
}

#[test]
fn a_window_from_start_to_end() {
    // SAFETY: what an app's manifest asks for.
    unsafe { _ = SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2) };
    theme::set(Mode::Dark, 150);
    std::thread::spawn(|| {
        sleep(Duration::from_secs(90));
        eprintln!("no end after 90 seconds. Is there a desktop? On Linux: start Xvfb and set DISPLAY.");
        std::process::exit(1);
    });
    let user = std::thread::spawn(|| {
        let done = std::panic::catch_unwind(steps);
        send(find("appkit-window-test.Tray"), WM_COMMAND, EXIT as usize);
        done
    });
    let options =
        Options { design: DESIGN, min_h: MIN_H, maximize: true, largest: f32::INFINITY, ..Options::default() };
    window::run(&INFO, options, |_| Page::default());
    assert!(user.join().unwrap().is_ok());
}
