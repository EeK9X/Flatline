//! The app's window, tray icon and message loop.
//!
//! Two windows exist. A hidden one lives as long as the app: it owns the tray icon and timers and gets commands and
//! messages from other threads. The visible one is made the first time it is shown, so an app that starts in the
//! tray doesn't pay for it.
//!
//! The app is only ever called from this thread, one call at a time. While it is busy inside a call (a dialog is
//! open), the last frame is copied to the window when Windows asks for a repaint, and events wait in line.

use std::cell::{Cell, RefCell};
use std::collections::VecDeque;
use std::path::{Path, PathBuf};

use windows::Win32::Foundation::*;
use windows::Win32::Graphics::Gdi::*;
use windows::Win32::Storage::FileSystem::*;
use windows::Win32::UI::Controls::WM_MOUSELEAVE;
use windows::Win32::UI::HiDpi::AdjustWindowRectExForDpi;
use windows::Win32::UI::Input::KeyboardAndMouse::*;
use windows::Win32::UI::Shell::*;
use windows::Win32::UI::WindowsAndMessaging::*;
use windows::core::{PCWSTR, w};

use crate::AppInfo;
use crate::canvas::{Canvas, Gdi};
use crate::geom::Rect;
use crate::sys::{self, Wide, copy_wide, dpi_of, instance, work_area};
use crate::theme;
use crate::ui::{Id, Input, Todo, Ui, key_down};

const WM_POSTED: u32 = WM_APP + 1;
const WM_SECOND: u32 = WM_APP + 2;
const WM_TRAY: u32 = WM_APP + 3;
/// Tests: press the control numbered wp. 1 when it was on the page.
pub const WM_TEST_PRESS: u32 = WM_APP + 30;
/// Tests: read number wp (see [`query`]) about the last frame.
pub const WM_TEST_QUERY: u32 = WM_APP + 31;

/// What `WM_TEST_QUERY` answers.
pub mod query {
    pub const CLIPPED: usize = 0;
    pub const OUTSIDE: usize = 1;
    pub const CONTENT_H: usize = 2;
    pub const VIEW_H: usize = 3;
    pub const DARK: usize = 4;
    pub const TEXT_SIZE: usize = 5;
    pub const SCROLL: usize = 6;
    pub const TIP: usize = 7;
    /// 8: free for the app, see [`super::Host::set_test_value`].
    pub const APP: usize = 8;
    pub const DUPLICATE_IDS: usize = 9;
    /// Plus a control's number: 1 when the last frame had it.
    pub const DRAWN: usize = 1000;
    /// Plus a number of the app's own, answered by [`super::App::query`].
    pub const OWN: usize = 1 << 32;
}

const TIMER_TIP: usize = 1;
const TIMER_TIP_HIDE: usize = 2;
/// Of the hidden window: the tray icon is tried again.
const TIMER_ICON: usize = usize::MAX;
const TIP_DELAY_MS: u32 = 500;
const TIP_SHOW_MS: u32 = 8000;
/// Number of the icon in the exe's resources.
const ICON: PCWSTR = PCWSTR(std::ptr::without_provenance(1));
/// Corner square that resizes the window.
const GRIP: f32 = 16.0;

#[derive(Clone, Copy)]
pub struct Options {
    /// Size of the page at the default size, in layout units.
    pub design: (f32, f32),
    /// The page always gets at least this height (or its design height, when that is less), unless it is fluid: in a
    /// window that is too low for it everything is drawn smaller, and [`Ui::w`] is then more than the design width.
    pub min_h: f32,
    /// true: a wider window gives the page more room (lists, two columns). false: everything grows with the width.
    pub fluid: bool,
    pub resizable: bool,
    pub maximize: bool,
    /// How many times its design size the window may be wide when the page grows with it.
    pub largest: f32,
    /// Extra messages to pass on as [`Event::Message`], for example `WM_HOTKEY`. Not ones that carry a pointer.
    pub forward: &'static [u32],
}

impl Default for Options {
    fn default() -> Self {
        Options {
            design: (580.0, 626.0),
            min_h: 240.0,
            fluid: false,
            resizable: true,
            maximize: false,
            largest: 2.5,
            forward: &[],
        }
    }
}

#[derive(Clone, Copy, Debug, PartialEq)]
pub enum Event {
    /// A tray menu line, or a command sent by a test.
    Command(u32),
    /// From [`Sender::send`].
    Posted(u32, usize),
    /// From [`Host::timer`].
    Timer(u32),
    TrayClick,
    /// Right click on the tray icon: show [`Host::menu`].
    TrayMenu,
    /// The app was started again. Usually: show the window.
    SecondStart,
    /// The X button or Alt+F4. Hide or exit.
    Close,
    /// Esc, when no control used it. Close a panel or hide the window.
    Escape,
    /// A key no control used, or any key with Ctrl.
    Key {
        vk: u16,
        ctrl: bool,
        shift: bool,
    },
    /// The window came to the front.
    Activated,
    /// Another window came to the front.
    Deactivated,
    /// The window was hidden.
    Hidden,
    /// Something changed in the folder given to [`Host::watch`].
    FolderChanged,
    /// Dark or light changed in Windows; the look is already applied.
    ThemeChanged,
    /// The PC goes to sleep: let go of held keys, stop reading devices.
    Suspend,
    Resume,
    Message {
        msg: u32,
        wp: usize,
        lp: isize,
    },
    /// The app ends now. Undo what must not stay.
    Exit,
}

/// Input before the controls see it, for pages that work in their own way (a game menu, a picture viewer).
#[derive(Clone, Copy, Debug, PartialEq)]
pub enum Raw {
    Key {
        vk: u16,
        /// Held down: Windows repeats it.
        repeat: bool,
        ctrl: bool,
        shift: bool,
        alt: bool,
    },
    /// Typed text, outside a text box.
    Char(char),
    /// Notches of the mouse wheel, down is more than 0.
    Wheel(f32),
    /// The right button was released, or the menu key pressed. [`Ui::pointer_at`] and [`Ui::hover`] say where.
    Menu { keyboard: bool },
}

pub trait App: 'static {
    /// Sees keys, typing and the wheel first. True: used, the controls don't get it and the page is drawn again.
    fn input(&mut self, _ui: &mut Ui, _raw: Raw) -> bool {
        false
    }
    /// Tests: answers `WM_TEST_QUERY` for numbers from [`query::OWN`] on (given without it).
    fn query(&mut self, _ui: &Ui, _what: usize) -> Option<isize> {
        None
    }
    /// Lays out, draws and answers the page. See [`crate::ui`].
    fn frame(&mut self, ui: &mut Ui);
    /// Something happened. Must handle at least [`Event::Close`].
    fn event(&mut self, host: &'static Host, event: Event);
}

/// Sends numbers to the app from other threads; put data in a shared place first.
#[derive(Clone, Copy)]
pub struct Sender(isize);

impl Sender {
    /// Sends to nobody, for tests.
    #[cfg(test)]
    pub(crate) fn nobody() -> Sender {
        Sender(0)
    }
    pub fn send(&self, what: u32, value: usize) -> bool {
        sys::post(HWND(self.0 as *mut _), WM_POSTED, value, what as isize)
    }
}

/// One line of a menu.
#[derive(Clone, Default)]
pub struct Item {
    pub id: u32,
    pub label: String,
    pub checked: bool,
    pub disabled: bool,
    /// Bold: what a click on the icon does.
    pub main: bool,
}

impl Item {
    pub fn new(id: u32, label: &str) -> Item {
        Item { id, label: label.into(), ..Item::default() }
    }
    pub fn checked(self, checked: bool) -> Item {
        Item { checked, ..self }
    }
    pub fn line() -> Item {
        Item::default()
    }
}

/// The window from the app's side. Changes to the window happen after the app's call returns.
pub struct Host {
    info: &'static AppInfo,
    opts: Options,
    tray: Cell<HWND>,
    main: Cell<HWND>,
    scale: Cell<f32>,
    /// The last frame.
    back: Cell<(HDC, i32, i32)>,
    hot: Cell<bool>,
    ask: Cell<Asks>,
    sized_for: Cell<u32>,
    events: RefCell<VecDeque<Event>>,
    icon: RefCell<Option<NOTIFYICONDATAW>>,
    watch: Cell<HANDLE>,
    watched: RefCell<PathBuf>,
    brush: Cell<(u32, HBRUSH)>,
    test_value: Cell<isize>,
    /// Where the window was before it covered the screen, and the text size then.
    full: Cell<Option<(WINDOWPLACEMENT, u32)>>,
}

#[derive(Clone, Copy, Default)]
struct Asks {
    focus: Option<Id>,
    show: bool,
    hide: bool,
    look: bool,
    exit: bool,
}

impl Host {
    pub fn info(&self) -> &'static AppInfo {
        self.info
    }
    fn ask(&self, f: impl FnOnce(&mut Asks)) {
        let mut a = self.ask.get();
        f(&mut a);
        self.ask.set(a);
    }
    /// Opens the window or brings it to the front.
    pub fn show(&self) {
        self.ask(|a| (a.show, a.hide) = (true, false));
    }
    pub fn hide(&self) {
        self.ask(|a| (a.show, a.hide) = (false, true));
    }
    /// Ends the app after this call.
    pub fn exit(&self) {
        self.ask(|a| a.exit = true);
        self.nudge();
    }
    /// Gives a control the keyboard. While drawing, use [`Ui::set_focus`].
    pub fn focus(&self, id: Id) {
        self.ask(|a| a.focus = Some(id));
        self.nudge();
    }
    /// Applies [`theme::set`] to the open window.
    pub fn apply_look(&self) {
        self.ask(|a| a.look = true);
        self.nudge();
    }
    /// Wakes the message loop, so asks made outside a message are seen.
    fn nudge(&self) {
        sys::post(self.tray.get(), WM_NULL, 0, 0);
    }
    /// Draws the page again soon. Does nothing while the window is hidden.
    pub fn repaint(&self) {
        if let Some(h) = self.main_window() {
            // SAFETY: our own window.
            unsafe { _ = InvalidateRect(Some(h), None, false) };
        }
    }
    /// Draws only this part of the page again (units on the screen). The page still runs as a whole.
    pub fn repaint_part(&self, r: Rect) {
        let s = self.scale.get();
        let out = RECT {
            left: (r.x * s).floor() as i32 - 1,
            top: (r.y * s).floor() as i32 - 1,
            right: (r.right() * s).ceil() as i32 + 1,
            bottom: (r.bottom() * s).ceil() as i32 + 1,
        };
        if let Some(h) = self.main_window() {
            // SAFETY: our own window; the box is copied.
            unsafe { _ = InvalidateRect(Some(h), Some(&out), false) };
        }
    }
    /// The visible window, as owner for dialogs. None before it was first shown.
    pub fn main_window(&self) -> Option<HWND> {
        Some(self.main.get()).filter(|h| !h.is_invalid())
    }
    pub fn is_visible(&self) -> bool {
        // SAFETY: reads the state of our own window.
        self.main_window().is_some_and(|h| unsafe { IsWindowVisible(h).as_bool() && !IsIconic(h).as_bool() })
    }
    /// Whether the window is the one in front.
    pub fn is_active(&self) -> bool {
        // SAFETY: only compares a handle.
        self.main_window().is_some_and(|h| unsafe { GetForegroundWindow() == h })
    }

    // ---- full screen ----

    pub fn is_full_screen(&self) -> bool {
        self.full.get().is_some()
    }
    /// Covers the whole screen the window is on, without a border, or goes back to where it was.
    pub fn full_screen(&self, on: bool) {
        let Some(h) = self.main_window() else { return };
        if on == self.is_full_screen() {
            return;
        }
        let flags = SWP_FRAMECHANGED | SWP_NOZORDER | SWP_NOOWNERZORDER;
        // SAFETY: our own window and structures of our own.
        unsafe {
            if on {
                let mut p = WINDOWPLACEMENT { length: size_of::<WINDOWPLACEMENT>() as u32, ..Default::default() };
                _ = GetWindowPlacement(h, &mut p);
                self.full.set(Some((p, theme::text_size())));
                self.set_style(h, WS_POPUP | WS_CLIPCHILDREN);
                self.cover_screen(h);
            } else if let Some((p, size)) = self.full.take() {
                self.set_style(h, self.style());
                _ = SetWindowPlacement(h, &p);
                _ = SetWindowPos(h, None, 0, 0, 0, 0, flags | SWP_NOMOVE | SWP_NOSIZE);
                if size != theme::text_size() {
                    self.place(h, false);
                }
            }
        }
        self.repaint();
    }
    /// Changes the frame but not whether the window shows.
    fn set_style(&self, h: HWND, style: WINDOW_STYLE) {
        // SAFETY: our own window.
        unsafe {
            let shown = GetWindowLongPtrW(h, GWL_STYLE) as u32 & WS_VISIBLE.0;
            SetWindowLongPtrW(h, GWL_STYLE, (style.0 | shown) as isize);
        }
    }
    fn cover_screen(&self, h: HWND) {
        let mut m = MONITORINFO { cbSize: size_of::<MONITORINFO>() as u32, ..Default::default() };
        // SAFETY: a structure of our own, and our own window.
        unsafe {
            _ = GetMonitorInfoW(MonitorFromWindow(h, MONITOR_DEFAULTTONEAREST), &mut m);
            let r = m.rcMonitor;
            let (w, t) = (r.right - r.left, r.bottom - r.top);
            _ = SetWindowPos(h, Some(HWND_TOP), r.left, r.top, w, t, SWP_FRAMECHANGED | SWP_NOOWNERZORDER);
        }
    }

    /// The hidden window, for Windows features that need one (hotkeys, raw input).
    pub fn hidden_window(&self) -> HWND {
        self.tray.get()
    }
    pub fn resizable(&self) -> bool {
        self.opts.resizable
    }
    pub fn sender(&self) -> Sender {
        Sender(self.tray.get().0 as isize)
    }
    /// [`Event::Timer`] every `ms`, give or take `slack_ms` (Windows then wakes the PC less often). 0 stops it.
    pub fn timer(&self, id: u32, ms: u32, slack_ms: u32) {
        // SAFETY: a timer on our own window, without a callback.
        unsafe {
            if ms == 0 {
                _ = KillTimer(Some(self.tray.get()), id as usize);
            } else {
                SetCoalescableTimer(Some(self.tray.get()), id as usize, ms, None, slack_ms);
            }
        }
    }
    /// Sends [`Event::FolderChanged`] when a file in this folder changes. Costs nothing while nothing happens.
    pub fn watch(&self, folder: &Path) {
        self.watched.replace(folder.to_path_buf());
        self.watch_again();
    }
    fn watch_again(&self) {
        let path = Wide::new(&*self.watched.borrow());
        let what = FILE_NOTIFY_CHANGE_LAST_WRITE | FILE_NOTIFY_CHANGE_FILE_NAME;
        // SAFETY: the path outlives the call; an old handle is closed once.
        unsafe {
            let old = self.watch.replace(FindFirstChangeNotificationW(path.p(), false, what).unwrap_or_default());
            if !old.is_invalid() {
                _ = FindCloseChangeNotification(old);
            }
        }
    }
    /// Number `query::APP` answers in tests.
    pub fn set_test_value(&self, v: isize) {
        self.test_value.set(v);
    }

    // ---- tray ----

    /// Puts the app's icon in the tray. `tip`: text while the pointer rests on it.
    pub fn tray_icon(&self, tip: &str) {
        let mut n = NOTIFYICONDATAW {
            cbSize: size_of::<NOTIFYICONDATAW>() as u32,
            hWnd: self.tray.get(),
            uID: 1,
            uFlags: NIF_ICON | NIF_TIP | NIF_MESSAGE,
            uCallbackMessage: WM_TRAY,
            hIcon: small_icon(),
            ..Default::default()
        };
        copy_wide(&mut n.szTip, tip);
        self.icon.replace(Some(n));
        self.put_icon();
    }

    /// Right after sign-in Windows can be too busy to take the icon: then it is tried again. Without a taskbar there is
    /// nothing to wait for, Windows says when it comes.
    fn put_icon(&self) {
        let Some(n) = *self.icon.borrow() else { return };
        // SAFETY: a filled-in structure of our own, and a timer on our own window.
        unsafe {
            let there = Shell_NotifyIconW(NIM_MODIFY, &n).as_bool() || Shell_NotifyIconW(NIM_ADD, &n).as_bool();
            if there || sys::find_window("Shell_TrayWnd").is_none() {
                _ = KillTimer(Some(self.tray.get()), TIMER_ICON);
            } else {
                SetTimer(Some(self.tray.get()), TIMER_ICON, 2000, None);
            }
        }
    }

    /// A Windows notification from the tray icon.
    pub fn notify(&self, title: &str, text: &str) {
        if let Some(mut n) = *self.icon.borrow() {
            n.uFlags = NIF_INFO;
            n.dwInfoFlags = NIIF_INFO;
            copy_wide(&mut n.szInfoTitle, title);
            copy_wide(&mut n.szInfo, text);
            // SAFETY: a filled-in structure of our own.
            unsafe { _ = Shell_NotifyIconW(NIM_MODIFY, &n) };
        }
    }

    fn remove_icon(&self) {
        if let Some(n) = self.icon.borrow_mut().take() {
            // SAFETY: a filled-in structure of our own.
            unsafe { _ = Shell_NotifyIconW(NIM_DELETE, &n) };
        }
    }

    /// Shows a menu at the pointer; returns the chosen id.
    pub fn menu(&self, items: &[Item]) -> Option<u32> {
        self.menu_at(items, None)
    }

    /// Shows a menu at a point of the page (units on the screen), for the menu key.
    pub fn menu_at(&self, items: &[Item], point: Option<(f32, f32)>) -> Option<u32> {
        // SAFETY: the menu is made, shown and destroyed here; label texts are copied by Windows. Taking the
        // foreground first and the empty message after are what Microsoft asks of tray menus, so they close.
        let id = unsafe {
            let m = CreatePopupMenu().ok()?;
            for i in items {
                let mut f = if i.id == 0 { MF_SEPARATOR } else { MF_STRING };
                if i.checked {
                    f |= MF_CHECKED;
                }
                if i.disabled {
                    f |= MF_GRAYED;
                }
                _ = AppendMenuW(m, f, i.id as usize, Wide::new(i.label.replace('&', "&&")).p());
                if i.main {
                    _ = SetMenuDefaultItem(m, i.id, 0);
                }
            }
            let mut at = POINT::default();
            if let (Some((x, y)), Some(h)) = (point, self.main_window()) {
                let s = self.scale.get();
                at = POINT { x: (x * s) as i32, y: (y * s) as i32 };
                _ = ClientToScreen(h, &mut at);
            } else {
                _ = GetCursorPos(&mut at);
            }
            let (active, focus) = (self.is_active(), GetFocus());
            _ = SetForegroundWindow(self.tray.get());
            let id = TrackPopupMenu(m, TPM_RIGHTBUTTON | TPM_RETURNCMD, at.x, at.y, None, self.tray.get(), None);
            self.nudge();
            // The keyboard goes back to where it was, unless the user went to another program meanwhile.
            if let Some(h) = self.main_window().filter(|_| active && GetForegroundWindow() == self.tray.get()) {
                _ = SetForegroundWindow(h);
                _ = SetFocus(Some(focus));
            }
            _ = DestroyMenu(m);
            id.0 as u32
        };
        (id != 0).then_some(id)
    }

    // ---- size ----

    fn style(&self) -> WINDOW_STYLE {
        let mut s = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX | WS_CLIPCHILDREN;
        if self.opts.resizable {
            s |= WS_THICKFRAME;
        }
        if self.opts.maximize {
            s |= WS_MAXIMIZEBOX;
        }
        s
    }

    /// Outer size for a client size.
    fn outer(&self, w: f32, h: f32, dpi: u32) -> (i32, i32) {
        let mut r = RECT { left: 0, top: 0, right: w.round() as i32, bottom: h.round() as i32 };
        // SAFETY: changes only r.
        unsafe { _ = AdjustWindowRectExForDpi(&mut r, self.style(), false, WINDOW_EX_STYLE(0), dpi) };
        (r.right - r.left, r.bottom - r.top)
    }

    /// The largest scale at which a page that isn't fluid fits this client area.
    fn fit(&self, w: i32, h: i32) -> f32 {
        let (dw, dh) = self.opts.design;
        (w as f32 / dw).min(h as f32 / self.opts.min_h.min(dh))
    }

    /// The default size for the text size, inside the work area of the window's screen. `center`: in the middle of the
    /// screen the pointer is on.
    fn place(&self, h: HWND, center: bool) {
        let area = work_area(if center { None } else { Some(h) });
        let (aw, ah) = (area.right - area.left, area.bottom - area.top);
        if center {
            // Goes there first: the other screen can have another scale.
            // SAFETY: our own window.
            unsafe {
                _ = SetWindowPos(
                    h,
                    None,
                    area.left + aw / 4,
                    area.top + ah / 4,
                    aw / 2,
                    ah / 2,
                    SWP_NOZORDER | SWP_NOACTIVATE,
                )
            };
        }
        let dpi = dpi_of(h);
        let mut s = dpi as f32 / 96.0 * theme::text_size() as f32 / 100.0;
        if !self.opts.fluid {
            let frame = self.outer(0.0, 0.0, dpi);
            s = s.min(self.fit(aw - frame.0, ah - frame.1));
        }
        let (w, t) = self.outer(self.opts.design.0 * s, self.opts.design.1 * s, dpi);
        let (w, t) = (w.min(aw), t.min(ah));
        let mut r = RECT::default();
        // SAFETY: our own window; r is ours.
        unsafe { _ = GetWindowRect(h, &mut r) };
        let (x, y) = if center { (area.left + (aw - w) / 2, area.top + (ah - t) / 2) } else { (r.left, r.top) };
        let (x, y) = (x.clamp(area.left, area.right - w), y.clamp(area.top, area.bottom - t));
        // SAFETY: as above.
        unsafe { _ = SetWindowPos(h, None, x, y, w, t, SWP_NOZORDER | SWP_NOACTIVATE) };
    }

    fn limits(&self, h: HWND, m: &mut MINMAXINFO) {
        let dpi = dpi_of(h);
        let s = dpi as f32 / 96.0;
        let small = (theme::text_size() as f32 / 100.0).min(0.8);
        let lo = self.outer(self.opts.design.0 * s * small, self.opts.min_h * s * small.max(0.8), dpi);
        m.ptMinTrackSize = POINT { x: lo.0, y: lo.1 };
        if !self.opts.fluid && self.opts.largest.is_finite() {
            m.ptMaxTrackSize.x = self.outer(self.opts.design.0 * s * self.opts.largest, 0.0, dpi).0;
        }
    }

    /// Background of text boxes.
    fn edit_brush(&self, dc: HDC) -> HBRUSH {
        let p = theme::palette();
        let bg = p.surface2.cref();
        // SAFETY: colors for the DC Windows gave us; the old brush is replaced before it is deleted.
        unsafe {
            SetTextColor(dc, p.text.cref());
            SetBkColor(dc, bg);
            let (c, b) = self.brush.get();
            if b.is_invalid() || c != bg.0 {
                self.brush.set((bg.0, CreateSolidBrush(bg)));
                if !b.is_invalid() {
                    _ = DeleteObject(b.into());
                }
            }
        }
        self.brush.get().1
    }
}

fn is_f_key(vk: VIRTUAL_KEY) -> bool {
    (VK_F1.0..=VK_F24.0).contains(&vk.0)
}

fn small_icon() -> HICON {
    // SAFETY: an icon from our own exe, kept for the life of the app.
    unsafe {
        let (w, h) = (GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON));
        LoadImageW(Some(instance()), ICON, IMAGE_ICON, w, h, LR_DEFAULTCOLOR)
            .map(|h| HICON(h.0))
            .or_else(|_| LoadIconW(None, IDI_APPLICATION))
            .unwrap_or_default()
    }
}

/// Tells the running copy that the app was started again. False when it can't be found.
pub fn wake_running(info: &AppInfo) -> bool {
    let Some(h) = sys::find_window(&info.tray_class()) else {
        return false;
    };
    let mut pid = 0;
    // SAFETY: lets the other copy come to the front, which only the program just started may allow.
    unsafe {
        GetWindowThreadProcessId(h, Some(&mut pid));
        _ = AllowSetForegroundWindow(pid);
    }
    sys::post(h, WM_SECOND, 0, 0)
}

struct Shell<A> {
    host: Host,
    state: RefCell<Option<(A, Ui)>>,
    taskbar_created: u32,
}

/// Makes the app with `make` and runs it until [`Host::exit`]. In `make`, call [`Host::show`] unless the app starts in
/// the tray.
pub fn run<A: App>(info: &'static AppInfo, opts: Options, make: impl FnOnce(&'static Host) -> A) {
    let host = Host {
        info,
        opts,
        tray: Cell::default(),
        main: Cell::default(),
        scale: Cell::new(1.0),
        back: Cell::default(),
        hot: Cell::default(),
        ask: Cell::default(),
        sized_for: Cell::new(theme::text_size()),
        events: RefCell::default(),
        icon: RefCell::default(),
        watch: Cell::default(),
        watched: RefCell::default(),
        brush: Cell::default(),
        test_value: Cell::default(),
        full: Cell::default(),
    };
    // SAFETY: registers a message by its documented name.
    let taskbar_created = unsafe { RegisterWindowMessageW(w!("TaskbarCreated")) };
    // One per program, needed until it ends.
    let shell: &'static Shell<A> = Box::leak(Box::new(Shell { host, state: RefCell::new(None), taskbar_created }));
    let host = &shell.host;
    let (tray_class, main_class) = (Wide::new(info.tray_class()), Wide::new(info.main_class()));
    // SAFETY: both classes point to a function that lives as long as the program, and texts that outlive the calls.
    unsafe {
        let big = LoadIconW(Some(instance()), ICON).unwrap_or_default();
        for class in [&tray_class, &main_class] {
            RegisterClassExW(&WNDCLASSEXW {
                cbSize: size_of::<WNDCLASSEXW>() as u32,
                style: CS_DBLCLKS,
                lpfnWndProc: Some(proc::<A>),
                hInstance: instance(),
                lpszClassName: class.p(),
                hIcon: big,
                hIconSm: small_icon(),
                ..Default::default()
            });
        }
        let made = CreateWindowExW(
            WINDOW_EX_STYLE(0),
            tray_class.p(),
            Wide::new(info.name).p(),
            WS_OVERLAPPED,
            0,
            0,
            0,
            0,
            None,
            None,
            Some(instance()),
            Some((&raw const *shell).cast()),
        );
        host.tray.set(made.unwrap_or_default());
    }
    theme::apply_to_menus();
    *shell.state.borrow_mut() = Some((make(host), Ui::new(host)));
    shell.settle();
    shell.pump();
    shell.with(|app, _| app.event(host, Event::Exit));
    host.remove_icon();
    // SAFETY: our own windows, no longer used.
    unsafe {
        if let Some(h) = host.main_window() {
            _ = DestroyWindow(h);
        }
        _ = DestroyWindow(host.tray.get());
    }
}

impl<A: App> Shell<A> {
    /// Runs `f` with the app, unless it is already busy (then None).
    fn with<R>(&self, f: impl FnOnce(&mut A, &mut Ui) -> R) -> Option<R> {
        let mut state = self.state.try_borrow_mut().ok()?;
        let (app, ui) = state.as_mut()?;
        Some(f(app, ui))
    }

    fn event(&'static self, e: Event) {
        self.host.events.borrow_mut().push_back(e);
        self.settle();
    }

    /// Does what the app asked for and hands it the events that waited.
    fn settle(&'static self) {
        let host = &self.host;
        loop {
            if self.state.try_borrow_mut().is_err() {
                return;
            }
            let ask = host.ask.take();
            if ask.exit {
                host.ask(|a| a.exit = true);
                return;
            }
            if let Some(id) = ask.focus {
                self.with(|_, ui| ui.set_focus(id));
                // The next frame scrolls to it.
                host.repaint();
            }
            if ask.look {
                self.apply_look();
            }
            if ask.show {
                self.show();
            }
            if ask.hide
                && let Some(h) = host.main_window()
            {
                // SAFETY: our own window.
                unsafe { _ = ShowWindow(h, SW_HIDE) };
            }
            let next = host.events.borrow_mut().pop_front();
            match next {
                Some(e) => {
                    if self.with(|app, _| app.event(host, e)).is_none() {
                        host.events.borrow_mut().push_front(e);
                        return;
                    }
                }
                None if ask.look || ask.show || ask.hide => {}
                None => return,
            }
        }
    }

    fn pump(&'static self) {
        let host = &self.host;
        loop {
            let watch = host.watch.get();
            let handles = if watch.is_invalid() { &[][..] } else { &[watch][..] };
            // SAFETY: waits for a handle of our own or a message.
            let got = unsafe { MsgWaitForMultipleObjectsEx(Some(handles), u32::MAX, QS_ALLINPUT, MWMO_INPUTAVAILABLE) };
            if got == WAIT_OBJECT_0 && !handles.is_empty() {
                // SAFETY: our own handle, asked to report the next change.
                if unsafe { FindNextChangeNotification(watch) }.is_err() {
                    host.watch_again();
                }
                self.event(Event::FolderChanged);
            } else if got == WAIT_FAILED {
                host.watch_again();
            }
            let mut m = MSG::default();
            // SAFETY: the standard message loop.
            while unsafe { PeekMessageW(&mut m, None, 0, 0, PM_REMOVE) }.as_bool() {
                if m.message == WM_QUIT {
                    return;
                }
                if !self.edit_key(&m) {
                    // SAFETY: as above.
                    unsafe {
                        _ = TranslateMessage(&m);
                        DispatchMessageW(&m);
                    }
                }
                if host.ask.get().exit {
                    return;
                }
            }
            if host.ask.get().exit {
                return;
            }
        }
    }

    /// Tab, Esc, Enter and Ctrl keys typed in a text box belong to the page. True when used.
    fn edit_key(&'static self, m: &MSG) -> bool {
        if !matches!(m.message, WM_KEYDOWN | WM_CHAR | WM_SYSKEYDOWN | WM_SYSCHAR) {
            return false;
        }
        let Some(Some(_)) = self.with(|_, ui| ui.edit_id(m.hwnd)) else {
            return false;
        };
        // SAFETY: reads the style of a text box of ours.
        let multi = unsafe { GetWindowLongW(m.hwnd, GWL_STYLE) } & ES_MULTILINE != 0;
        let vk = VIRTUAL_KEY(m.wParam.0 as u16);
        if m.message == WM_SYSCHAR {
            // Alt+Enter would only beep.
            return vk == VK_RETURN;
        }
        if m.message == WM_SYSKEYDOWN {
            return self.alt_key(m.wParam, m.lParam);
        }
        if m.message == WM_CHAR {
            // Their characters would only beep.
            return matches!(vk, VK_TAB | VK_ESCAPE) || (vk == VK_RETURN && !multi);
        }
        let own = b"ACVXYZ".map(u16::from);
        let shortcut = key_down(VK_CONTROL)
            && !key_down(VK_MENU)
            && (vk.0 >= b'A' as u16 && vk.0 <= b'Z' as u16)
            && !own.contains(&vk.0);
        // Up, Down, Page Up and Page Down do nothing in a box with one line.
        let passed = matches!(vk, VK_TAB | VK_ESCAPE)
            || is_f_key(vk)
            || (matches!(vk, VK_RETURN | VK_UP | VK_DOWN | VK_PRIOR | VK_NEXT) && !multi);
        if !passed && !shortcut {
            return false;
        }
        self.key(vk, m.lParam.0, true);
        true
    }

    /// Alt+Enter and the like, only when the app wants them. True when used.
    fn alt_key(&'static self, wp: WPARAM, lp: LPARAM) -> bool {
        let (vk, repeat) = (wp.0 as u16, lp.0 & (1 << 30) != 0);
        let (ctrl, shift) = (key_down(VK_CONTROL), key_down(VK_SHIFT));
        self.raw(Raw::Key { vk, repeat, ctrl, shift, alt: lp.0 & (1 << 29) != 0 })
    }

    fn key(&'static self, vk: VIRTUAL_KEY, lp: isize, edit: bool) {
        let repeat = lp & (1 << 30) != 0;
        let (ctrl, shift) = (key_down(VK_CONTROL), key_down(VK_SHIFT));
        let not_text = matches!(vk, VK_UP | VK_DOWN | VK_PRIOR | VK_NEXT) || is_f_key(vk);
        if (!edit || not_text) && self.raw(Raw::Key { vk: vk.0, repeat, ctrl, shift, alt: false }) {
            return;
        }
        let letter = (b'A' as u16..=b'Z' as u16).contains(&vk.0);
        let unused = ctrl && letter || self.act(|ui| ui.key(vk, repeat, edit)).is_some_and(|t| t.unused);
        if unused && vk == VK_ESCAPE {
            self.event(Event::Escape);
        } else if unused {
            self.event(Event::Key { vk: vk.0, ctrl, shift });
        }
    }

    /// Offers an input to the app first. True when it was used.
    fn raw(&'static self, raw: Raw) -> bool {
        let used = self.with(|app, ui| app.input(ui, raw)).unwrap_or(false);
        if used {
            self.host.repaint();
        }
        self.settle();
        used
    }

    /// Hands an input to the controls and does what they answer.
    fn act(&'static self, f: impl FnOnce(&mut Ui) -> Todo) -> Option<Todo> {
        let todo = self.with(|app, ui| {
            let mut todo = f(ui);
            if let Some((id, input)) = todo.activate.take() {
                ui.activate(id, input, |ui| app.frame(ui));
            }
            todo
        });
        if let Some(t) = &todo {
            if t.repaint {
                self.host.repaint();
            }
            if t.tip_timer
                && let Some(h) = self.host.main_window()
            {
                // SAFETY: a timer on our own window.
                unsafe { SetTimer(Some(h), TIMER_TIP, TIP_DELAY_MS, None) };
            }
        }
        self.settle();
        todo
    }

    fn show(&'static self) {
        let host = &self.host;
        if let Some(h) = host.main_window() {
            // It opens at its default size every time.
            // SAFETY: our own window.
            if !unsafe { IsWindowVisible(h) }.as_bool() && !host.is_full_screen() {
                // SAFETY: our own window.
                if unsafe { IsIconic(h) }.as_bool() {
                    // SAFETY: as above.
                    unsafe { _ = ShowWindow(h, SW_SHOWNORMAL) };
                }
                // Not maximized any more.
                host.set_style(h, host.style());
                host.place(h, true);
                host.sized_for.set(theme::text_size());
                self.render(h, None);
            }
        } else {
            let (class, title) = (Wide::new(host.info.main_class()), Wide::new(host.info.title()));
            // SAFETY: a window of our own class; `self` lives as long as the program.
            let made = unsafe {
                CreateWindowExW(
                    WINDOW_EX_STYLE(0),
                    class.p(),
                    title.p(),
                    host.style(),
                    CW_USEDEFAULT,
                    CW_USEDEFAULT,
                    400,
                    400,
                    None,
                    None,
                    Some(instance()),
                    Some((&raw const *self).cast()),
                )
            };
            let Ok(h) = made else { return };
            host.main.set(h);
            theme::apply_to_frame(h);
            host.place(h, true);
            host.sized_for.set(theme::text_size());
            // The first frame is ready before the window shows: no white flash.
            self.render(h, None);
        }
        let Some(h) = host.main_window() else { return };
        // SAFETY: our own window.
        unsafe {
            _ = ShowWindow(h, if IsIconic(h).as_bool() { SW_RESTORE } else { SW_SHOW });
            _ = SetForegroundWindow(h);
        }
        host.repaint();
    }

    fn apply_look(&self) {
        let host = &self.host;
        theme::refresh();
        theme::apply_to_menus();
        let Some(h) = host.main_window() else { return };
        theme::apply_to_frame(h);
        // A new text size opens at its default size; a theme change keeps the size. A maximized window stays.
        // SAFETY: reads the state of our own window.
        let full = unsafe { IsZoomed(h).as_bool() } || host.is_full_screen();
        if host.sized_for.replace(theme::text_size()) != theme::text_size() && !full {
            host.place(h, false);
        }
        theme::redraw_frame(h);
        // Text boxes are windows of their own.
        // SAFETY: our own window.
        unsafe { _ = RedrawWindow(Some(h), None, None, RDW_INVALIDATE | RDW_ERASE | RDW_ALLCHILDREN) };
    }

    /// Draws the page, or only `part` of it, into the back buffer. False when the app is busy.
    fn render(&self, h: HWND, part: Option<RECT>) -> bool {
        let mut r = RECT::default();
        // SAFETY: our own window; r is ours.
        unsafe { _ = GetClientRect(h, &mut r) };
        let (w, t) = (r.right, r.bottom);
        if w <= 0 || t <= 0 {
            return true;
        }
        let host = &self.host;
        self.with(|app, ui| {
            let s = if host.opts.fluid {
                dpi_of(h) as f32 / 96.0 * theme::text_size() as f32 / 100.0
            } else {
                host.fit(w, t)
            };
            ui.c.set_scale(s);
            let s = ui.c.scale();
            host.scale.set(s);
            (ui.w, ui.h) = (w as f32 / s, t as f32 / s);
            // SAFETY: the window's DC, released below; only used as a model for the bitmap.
            let dc = unsafe { GetDC(Some(h)) };
            ui.paint(|ui| app.frame(ui), dc, (w, t), part);
            // SAFETY: from GetDC above.
            unsafe { ReleaseDC(Some(h), dc) };
            host.back.set((ui.c.dc(), w, t));
        })
        .is_some()
    }

    fn query(&self, what: usize) -> isize {
        let v = self.with(|app, ui| match what {
            query::CLIPPED => ui.stats().clipped as isize,
            query::OUTSIDE => ui.stats().outside as isize,
            query::DUPLICATE_IDS => ui.stats().duplicate as isize,
            query::CONTENT_H => ui.content_h().round() as isize,
            query::VIEW_H => ui.h.round() as isize,
            query::DARK => theme::is_dark() as isize,
            query::TEXT_SIZE => theme::text_size() as isize,
            query::SCROLL => ui.main_scroll().round() as isize,
            query::TIP => ui.tip_id() as isize,
            query::APP => self.host.test_value.get(),
            _ if what >= query::OWN => app.query(ui, what - query::OWN).unwrap_or(-1),
            _ if what >= query::DRAWN => ui.drawn((what - query::DRAWN) as Id) as isize,
            _ => -1,
        });
        v.unwrap_or(-1)
    }

    /// Messages of both windows. None: Windows' default.
    fn message(&'static self, h: HWND, msg: u32, wp: WPARAM, lp: LPARAM) -> Option<isize> {
        let host = &self.host;
        if host.opts.forward.contains(&msg) {
            self.event(Event::Message { msg, wp: wp.0, lp: lp.0 });
        }
        if h == host.tray.get() { self.tray_message(msg, wp, lp) } else { self.main_message(h, msg, wp, lp) }
    }

    fn tray_message(&'static self, msg: u32, wp: WPARAM, lp: LPARAM) -> Option<isize> {
        if msg == self.taskbar_created && msg != 0 {
            self.host.put_icon();
            return Some(0);
        }
        if msg == WM_TIMER && wp.0 == TIMER_ICON {
            self.host.put_icon();
            return Some(0);
        }
        // While a dialog is open events wait, and one of each timer is enough.
        if msg == WM_TIMER && self.host.events.borrow().contains(&Event::Timer(wp.0 as u32)) {
            return Some(0);
        }
        self.event(match msg {
            WM_COMMAND => Event::Command((wp.0 & 0xFFFF) as u32),
            WM_POSTED => Event::Posted(lp.0 as u32, wp.0),
            WM_TIMER => Event::Timer(wp.0 as u32),
            WM_SECOND => Event::SecondStart,
            WM_TRAY => match (lp.0 & 0xFFFF) as u32 {
                WM_LBUTTONUP => Event::TrayClick,
                WM_RBUTTONUP => Event::TrayMenu,
                _ => return Some(0),
            },
            WM_POWERBROADCAST => match wp.0 as u32 {
                PBT_APMSUSPEND => Event::Suspend,
                PBT_APMRESUMEAUTOMATIC => Event::Resume,
                _ => return Some(1),
            },
            WM_SETTINGCHANGE => {
                if theme::mode() == theme::Mode::Windows && theme::refresh() {
                    self.host.ask(|a| a.look = true);
                    Event::ThemeChanged
                } else {
                    return Some(0);
                }
            }
            WM_ENDSESSION if wp.0 != 0 => {
                // Windows may end the program as soon as this returns.
                self.host.events.borrow_mut().clear();
                self.with(|app, _| app.event(&self.host, Event::Exit));
                return Some(0);
            }
            _ => return None,
        });
        Some(if msg == WM_POWERBROADCAST { 1 } else { 0 })
    }

    fn main_message(&'static self, h: HWND, msg: u32, wp: WPARAM, lp: LPARAM) -> Option<isize> {
        let host = &self.host;
        let at = || {
            let s = host.scale.get();
            ((lp.0 as i16) as f32 / s, ((lp.0 >> 16) as i16) as f32 / s)
        };
        match msg {
            WM_PAINT => {
                let mut ps = PAINTSTRUCT::default();
                // SAFETY: the standard paint pair around one copy; only what changed is drawn and copied.
                unsafe {
                    let dc = BeginPaint(h, &mut ps);
                    // Busy: the last frame is shown again.
                    self.render(h, Some(ps.rcPaint));
                    let (back, w, t) = host.back.get();
                    Gdi::show(dc, back, w, t);
                    _ = EndPaint(h, &ps);
                }
            }
            WM_ERASEBKGND => return Some(1),
            WM_SIZE => host.repaint(),
            WM_GETMINMAXINFO => {
                // SAFETY: Windows passes a MINMAXINFO that may be changed.
                host.limits(h, unsafe { &mut *(lp.0 as *mut MINMAXINFO) });
            }
            WM_NCHITTEST => {
                // SAFETY: asks Windows first, then reads our own client area.
                unsafe {
                    let hit = DefWindowProcW(h, msg, wp, lp);
                    let (mut p, mut r) =
                        (POINT { x: lp.0 as i16 as i32, y: (lp.0 >> 16) as i16 as i32 }, RECT::default());
                    _ = ScreenToClient(h, &mut p);
                    _ = GetClientRect(h, &mut r);
                    let g = (GRIP * host.scale.get()) as i32;
                    let corner = p.x >= r.right - g && p.y >= r.bottom - g;
                    let free = host.opts.resizable && !IsZoomed(h).as_bool() && !host.is_full_screen();
                    let grip = hit.0 as u32 == HTCLIENT && free && corner;
                    return Some(if grip { HTBOTTOMRIGHT as isize } else { hit.0 });
                }
            }
            WM_DISPLAYCHANGE if host.is_full_screen() => host.cover_screen(h),
            WM_DPICHANGED if host.is_full_screen() => host.cover_screen(h),
            WM_DPICHANGED => {
                // SAFETY: Windows passes the suggested place.
                unsafe {
                    let r = &*(lp.0 as *const RECT);
                    let (w, t) = (r.right - r.left, r.bottom - r.top);
                    _ = SetWindowPos(h, None, r.left, r.top, w, t, SWP_NOZORDER | SWP_NOACTIVATE);
                }
                host.repaint();
            }
            WM_MOUSEMOVE => {
                let (x, y) = at();
                self.act(|ui| ui.pointer(x, y));
                self.show_cursor();
                let mut t = TRACKMOUSEEVENT {
                    cbSize: size_of::<TRACKMOUSEEVENT>() as u32,
                    dwFlags: TME_LEAVE,
                    hwndTrack: h,
                    dwHoverTime: 0,
                };
                // SAFETY: a filled-in structure of our own.
                unsafe { _ = TrackMouseEvent(&mut t) };
            }
            WM_MOUSELEAVE => _ = self.act(Ui::pointer_left),
            WM_SETCURSOR if (lp.0 & 0xFFFF) as u32 == HTCLIENT && wp.0 == h.0 as usize => {
                self.show_cursor();
                return Some(1);
            }
            WM_LBUTTONDOWN | WM_LBUTTONDBLCLK => {
                let (x, y) = at();
                // SAFETY: mouse input stays with this window until the button is released.
                unsafe { SetCapture(h) };
                self.act(|ui| {
                    ui.pointer(x, y);
                    ui.button_down(msg == WM_LBUTTONDBLCLK)
                });
            }
            WM_LBUTTONUP => {
                let (x, y) = at();
                self.act(|ui| {
                    ui.pointer(x, y);
                    ui.button_up()
                });
                self.with(|_, ui| ui.released());
                // SAFETY: ends the capture taken above.
                unsafe { _ = ReleaseCapture() };
                self.act(|ui| ui.pointer(x, y));
            }
            WM_CAPTURECHANGED => {
                self.with(|_, ui| ui.released());
            }
            WM_RBUTTONUP => {
                let (x, y) = at();
                self.act(|ui| ui.pointer(x, y));
                if !self.raw(Raw::Menu { keyboard: false }) {
                    self.act(Ui::right_click);
                }
            }
            WM_MOUSEWHEEL => {
                let turn = (wp.0 >> 16) as i16 as f32 / WHEEL_DELTA as f32;
                if self.raw(Raw::Wheel(-turn)) {
                    return Some(0);
                }
                self.act(|ui| ui.wheel(-turn * 64.0));
            }
            WM_CHAR => {
                if let Some(c) = char::from_u32(wp.0 as u32) {
                    self.raw(Raw::Char(c));
                }
            }
            WM_SYSKEYDOWN => {
                if !self.alt_key(wp, lp) {
                    return None;
                }
            }
            // Its default is a beep.
            WM_SYSCHAR if wp.0 == 13 => {}
            // Alt with a key belongs to Windows: Alt+Space opens the window menu and presses nothing here.
            WM_KEYDOWN => self.key(VIRTUAL_KEY(wp.0 as u16), lp.0, false),
            WM_TIMER => {
                // SAFETY: timers of our own window.
                unsafe {
                    _ = KillTimer(Some(h), wp.0);
                    if wp.0 == TIMER_TIP {
                        SetTimer(Some(h), TIMER_TIP_HIDE, TIP_SHOW_MS, None);
                    }
                }
                self.act(|ui| {
                    ui.show_tip(wp.0 == TIMER_TIP);
                    Todo::REPAINT
                });
            }
            // From text boxes: something was typed, or the focus came or went.
            WM_COMMAND if lp.0 != 0 => {
                let from = HWND(lp.0 as *mut _);
                let code = (wp.0 >> 16) as u32;
                self.act(|ui| {
                    let Some(id) = ui.edit_id(from) else {
                        return Todo::default();
                    };
                    match code {
                        EN_CHANGE => Todo { activate: Some((id, Input::Text)), ..Todo::REPAINT },
                        EN_SETFOCUS => {
                            ui.edit_focused(id);
                            Todo::REPAINT
                        }
                        EN_KILLFOCUS => Todo::REPAINT,
                        _ => Todo::default(),
                    }
                });
            }
            WM_CTLCOLOREDIT | WM_CTLCOLORSTATIC => {
                return Some(host.edit_brush(HDC(wp.0 as *mut _)).0 as isize);
            }
            WM_ACTIVATE if wp.0 & 0xFFFF != 0 => {
                self.event(Event::Activated);
                return None;
            }
            // Windows gives the window the keyboard when it comes back to the front; the text box had it.
            WM_SETFOCUS => {
                self.with(|_, ui| ui.focus_text_box());
                return None;
            }
            WM_ACTIVATE => {
                self.act(|ui| Todo { repaint: ui.close_popup(), ..Todo::default() });
                self.event(Event::Deactivated);
                return None;
            }
            WM_SHOWWINDOW if wp.0 == 0 => {
                self.act(Ui::pointer_left);
                self.event(Event::Hidden);
                return None;
            }
            WM_CLOSE => self.event(Event::Close),
            WM_DESTROY => {
                host.main.set(HWND::default());
                self.with(|_, ui| ui.window_gone());
            }
            WM_TEST_PRESS => {
                self.render(h, None);
                let to = self.with(|_, ui| ui.press(wp.0 as Id)).flatten();
                let found = to.is_some();
                self.act(|_| Todo { activate: to, ..Todo::REPAINT });
                return Some(found as isize);
            }
            WM_TEST_QUERY => return Some(self.query(wp.0)),
            _ => return None,
        }
        Some(0)
    }

    fn show_cursor(&self) {
        if let Some(hot) = self.with(|_, ui| ui.hot()) {
            self.host.hot.set(hot);
        }
        // SAFETY: a standard Windows cursor.
        unsafe { SetCursor(LoadCursorW(None, if self.host.hot.get() { IDC_HAND } else { IDC_ARROW }).ok()) };
    }
}

extern "system" fn proc<A: App>(h: HWND, msg: u32, wp: WPARAM, lp: LPARAM) -> LRESULT {
    // SAFETY: the user data is null until WM_NCCREATE puts the `Shell` there, which is never freed.
    let shell: Option<&'static Shell<A>> = unsafe {
        if msg == WM_NCCREATE {
            let c = &*(lp.0 as *const CREATESTRUCTW);
            SetWindowLongPtrW(h, GWLP_USERDATA, c.lpCreateParams as isize);
            let shell = &*(c.lpCreateParams as *const Shell<A>);
            if shell.host.tray.get().is_invalid() {
                shell.host.tray.set(h);
            }
        }
        (GetWindowLongPtrW(h, GWLP_USERDATA) as *const Shell<A>).as_ref()
    };
    match shell.and_then(|s| s.message(h, msg, wp, lp)) {
        Some(r) => LRESULT(r),
        // SAFETY: passes on what we were given.
        None => unsafe { DefWindowProcW(h, msg, wp, lp) },
    }
}
