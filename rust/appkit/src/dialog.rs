//! Messages and questions in the app's own look, never Windows' message boxes. Works before the main window exists.

use std::cell::RefCell;

use windows::Win32::Foundation::*;
use windows::Win32::Graphics::Gdi::*;
use windows::Win32::UI::Controls::WM_MOUSELEAVE;
use windows::Win32::UI::HiDpi::AdjustWindowRectExForDpi;
use windows::Win32::UI::Input::KeyboardAndMouse::*;
use windows::Win32::UI::WindowsAndMessaging::*;
use windows::core::w;

use crate::canvas::*;
use crate::geom::{Rect, rect};
use crate::sys::{Wide, copy_to_clipboard, dpi_of, instance, work_area};
use crate::theme::{self, palette};
use crate::ui::{Kind, Look, draw_button, draw_check, key_down};
use crate::window::{WM_TEST_QUERY, query};

pub const OK: i32 = 1;
pub const CANCEL: i32 = 2;

struct Button {
    id: i32,
    label: String,
    /// Some: a wide row with an explanation, for choices that need one.
    detail: Option<String>,
    kind: Kind,
}

/// Build one with [`Dialog::new`], add buttons, then [`Dialog::show`].
pub struct Dialog {
    title: String,
    heading: String,
    text: String,
    buttons: Vec<Button>,
    check: Option<(String, bool)>,
    default: i32,
    cancel: i32,
}

pub struct Answer {
    pub id: i32,
    /// The check box, when there is one.
    pub checked: bool,
}

impl Dialog {
    /// `title`: the title bar, usually the app's name. `heading`: the question or result in a few words.
    pub fn new(title: &str, heading: &str, text: &str) -> Dialog {
        Dialog {
            title: title.into(),
            heading: heading.into(),
            text: text.into(),
            buttons: Vec::new(),
            check: None,
            default: 0,
            cancel: CANCEL,
        }
    }
    /// Buttons stand at the bottom right in this order; a primary one is the default.
    pub fn button(mut self, id: i32, label: &str, kind: Kind) -> Dialog {
        if kind == Kind::Primary {
            self.default = id;
        }
        self.buttons.push(Button { id, label: label.into(), detail: None, kind });
        self
    }
    pub fn choice(mut self, id: i32, label: &str, detail: &str, kind: Kind) -> Dialog {
        self.buttons.push(Button { id, label: label.into(), detail: Some(detail.into()), kind });
        self
    }
    pub fn check(mut self, label: &str, on: bool) -> Dialog {
        self.check = Some((label.into(), on));
        self
    }
    /// What Enter presses at first. Never a button that deletes.
    pub fn default(mut self, id: i32) -> Dialog {
        self.default = id;
        self
    }
    /// What Esc and the X answer. Without this: [`CANCEL`].
    pub fn cancel(mut self, id: i32) -> Dialog {
        self.cancel = id;
        self
    }

    /// Shows it over `owner` and waits for the answer.
    pub fn show(mut self, owner: Option<HWND>) -> Answer {
        if self.buttons.is_empty() {
            self = self.button(OK, "OK", Kind::Primary).cancel(OK);
        }
        // Choice rows first, so Tab follows the reading order.
        self.buttons.sort_by_key(|b| b.detail.is_none());
        let focus = self.buttons.iter().position(|b| b.id == self.default).unwrap_or(0);
        let cancel = self.cancel;
        let state = RefCell::new(State {
            c: Gdi::new(),
            d: self,
            hwnd: HWND::default(),
            dpi: 96,
            size: (0.0, 0.0),
            footer: 0.0,
            head_h: 0.0,
            text_h: 0.0,
            boxes: Vec::new(),
            check: Rect::default(),
            body_h: 0.0,
            scroll: 0.0,
            hot: None,
            down: None,
            focus,
            focus_visible: true,
            ptr: (-1.0, -1.0),
            done: None,
            clipped: 0,
        });
        run(&state, owner);
        let s = state.into_inner();
        Answer { id: s.done.unwrap_or(cancel), checked: s.d.check.is_some_and(|c| c.1) }
    }
}

/// One message with OK.
pub fn info(owner: Option<HWND>, title: &str, heading: &str, text: &str) {
    Dialog::new(title, heading, text).show(owner);
}

/// A question with an action and Cancel. A dangerous action is never the default.
pub fn confirm(owner: Option<HWND>, title: &str, heading: &str, text: &str, action: &str, kind: Kind) -> bool {
    let d = Dialog::new(title, heading, text).button(OK, action, kind).button(CANCEL, "Cancel", Kind::Normal);
    d.default(if kind == Kind::Danger { CANCEL } else { OK }).show(owner).id == OK
}

struct State {
    c: Gdi,
    d: Dialog,
    hwnd: HWND,
    dpi: u32,
    /// Client size in units.
    size: (f32, f32),
    footer: f32,
    head_h: f32,
    text_h: f32,
    boxes: Vec<Rect>,
    check: Rect,
    /// Height of what is above the footer, all of it.
    body_h: f32,
    scroll: f32,
    hot: Option<usize>,
    down: Option<usize>,
    /// Button number, or one past the last for the check box.
    focus: usize,
    focus_visible: bool,
    ptr: (f32, f32),
    done: Option<i32>,
    clipped: u32,
}

const PAD: f32 = 24.0;
const FOOTER_H: f32 = 64.0;
const STYLE: WINDOW_STYLE = WINDOW_STYLE(WS_POPUP.0 | WS_CAPTION.0 | WS_SYSMENU.0);
const EX_STYLE: WINDOW_EX_STYLE = WINDOW_EX_STYLE(WS_EX_DLGMODALFRAME.0 | WS_EX_TOPMOST.0);

impl State {
    fn stops(&self) -> usize {
        self.d.buttons.len() + self.d.check.is_some() as usize
    }

    /// Lays out for a width; returns the height it wants.
    fn layout_at(&mut self, w: f32) -> f32 {
        let (cw, mut y) = (w - 2.0 * PAD, PAD);
        self.head_h = self.c.wrapped(&self.d.heading, Font::Heading, cw).1;
        if self.head_h > 0.0 {
            y += self.head_h + 8.0;
        }
        self.text_h = self.c.wrapped(&self.d.text, Font::Body, cw).1;
        if self.text_h > 0.0 {
            y += self.text_h + 8.0;
        }
        y += 12.0;
        self.boxes.clear();
        for b in self.d.buttons.iter().filter(|b| b.detail.is_some()) {
            let h = self.c.wrapped(&b.label, Font::Bold, cw - 32.0).1
                + self.c.wrapped(b.detail.as_deref().unwrap_or(""), Font::Small, cw - 32.0).1
                + 26.0;
            self.boxes.push(rect(PAD, y, cw, h.ceil()));
            y += h.ceil() + 8.0;
        }
        if let Some((label, _)) = &self.d.check {
            let h = self.c.wrapped(label, Font::Body, cw - 28.0).1.max(CHECK_H);
            self.check = rect(PAD, y, cw, h);
            y += h + 12.0;
        }
        self.body_h = y + 4.0;
        if self.d.buttons.iter().all(|b| b.detail.is_some()) { self.body_h + 8.0 } else { self.body_h + FOOTER_H }
    }

    /// Sizes the dialog for its screen: wider for long text, and scrolling when that isn't enough.
    fn layout(&mut self, area: RECT) {
        let s = self.dpi as f32 / 96.0 * theme::text_size() as f32 / 100.0;
        self.c.set_scale(s);
        let room = |px: i32| px as f32 / s * 0.88;
        let (max_w, max_h) = (room(area.right - area.left), room(area.bottom - area.top));
        let mut w = 440.0f32.min(max_w);
        let mut h = self.layout_at(w);
        while h > max_h && w < 900.0f32.min(max_w) {
            w = (w + 120.0).min(max_w);
            h = self.layout_at(w);
        }
        self.size = (w, h.min(max_h));
        let has_footer = self.d.buttons.iter().any(|b| b.detail.is_none());
        self.footer = if has_footer { self.size.1 - FOOTER_H } else { self.size.1 };
        let mut x = w - PAD;
        let mut row: Vec<Rect> = Vec::new();
        for b in self.d.buttons.iter().rev().filter(|b| b.detail.is_none()) {
            let bw = (self.c.text_width(&b.label, Font::Bold) + 32.0).ceil().max(96.0);
            row.push(rect(x - bw, self.footer + 16.0, bw, 32.0));
            x -= bw + 8.0;
        }
        self.boxes.extend(row.into_iter().rev());
        self.scroll = 0.0;
    }

    fn max_scroll(&self) -> f32 {
        (self.body_h - self.footer).max(0.0)
    }

    fn hit(&self) -> Option<usize> {
        let (x, y) = self.ptr;
        let above = y < self.footer;
        let body = |r: &Rect| above && r.contains(x, y + self.scroll);
        let n = self.d.buttons.len();
        let on = |(r, b): (&Rect, &Button)| {
            if b.detail.is_some() { body(r) } else { r.contains(x, y) }
        };
        self.boxes
            .iter()
            .zip(&self.d.buttons)
            .position(on)
            .or_else(|| (self.d.check.is_some() && body(&self.check)).then_some(n))
    }

    fn look(&self, i: usize) -> Look {
        Look {
            hot: self.hot == Some(i),
            down: self.hot == Some(i) && self.down == Some(i),
            focus: self.focus_visible && self.focus == i,
            off: false,
        }
    }

    fn paint(&mut self, dc: HDC, px: (i32, i32)) {
        let p = palette();
        let (w, h) = self.size;
        let looks: Vec<Look> = (0..=self.d.buttons.len()).map(|i| self.look(i)).collect();
        let c = &mut self.c;
        let mut fits = Vec::new();
        c.begin(dc, px.0, px.1);
        c.fill_rect(rect(0.0, 0.0, w + 1.0, h + 1.0), p.surface);
        c.clip(rect(0.0, 0.0, w + 1.0, self.footer));
        c.set_offset(self.scroll);
        let (cw, mut y) = (w - 2.0 * PAD, PAD);
        if self.head_h > 0.0 {
            fits.push(c.text(&self.d.heading, rect(PAD, y, cw, self.head_h + 1.0), Font::Heading, p.text, WRAP));
            y += self.head_h + 8.0;
        }
        if self.text_h > 0.0 {
            fits.push(c.text(&self.d.text, rect(PAD, y, cw, self.text_h + 1.0), Font::Body, p.text, WRAP));
        }
        for (i, (b, &r)) in self.d.buttons.iter().zip(&self.boxes).enumerate() {
            let Some(detail) = &b.detail else { continue };
            let l = looks[i];
            let danger = b.kind == Kind::Danger;
            c.fill_round(
                r,
                8.0,
                if l.down {
                    p.surface2
                } else if l.hot {
                    p.surface3
                } else {
                    p.surface2
                },
            );
            c.stroke_round(r, 8.0, if danger { p.danger } else { p.control }, 1.0);
            let t = r.inset_xy(16.0, 12.0);
            let lh = c.wrapped(&b.label, Font::Bold, t.w).1;
            let ink = if danger { p.danger } else { p.text };
            fits.push(c.text(&b.label, rect(t.x, t.y, t.w, lh + 1.0), Font::Bold, ink, WRAP));
            let d = rect(t.x, t.y + lh + 2.0, t.w, t.h - lh);
            fits.push(c.text(detail, d, Font::Small, p.text2, WRAP));
            if l.focus {
                focus_ring(c, r, 8.0, p.accent_hi);
            }
        }
        if let Some((label, on)) = &self.d.check {
            let (r, l) = (self.check, looks[self.d.buttons.len()]);
            draw_check(c, rect(r.x, r.y + 1.0, 18.0, 18.0), Some(*on), l.hot);
            fits.push(c.text(label, rect(r.x + 28.0, r.y, r.w - 28.0, r.h + 1.0), Font::Body, p.text, WRAP));
            if l.focus {
                focus_ring(c, rect(r.x, r.y + 1.0, 18.0, 18.0), 4.0, p.accent_hi);
            }
        }
        c.set_offset(0.0);
        c.unclip();
        if self.body_h > self.footer + 0.5 {
            let track = self.footer - 8.0;
            let th = (track * self.footer / self.body_h).max(24.0);
            let ty = 4.0 + (track - th) * self.scroll / (self.body_h - self.footer);
            c.fill_round(rect(w - 6.0, ty, 3.0, th), 1.5, p.text3);
        }
        if self.footer < h {
            c.fill_rect(rect(0.0, self.footer, w + 1.0, h - self.footer + 1.0), p.bg);
            for (i, (b, &r)) in self.d.buttons.iter().zip(&self.boxes).enumerate() {
                if b.detail.is_none() {
                    draw_button(c, r, &b.label, b.kind, looks[i]);
                }
            }
        }
        c.end();
        self.clipped = fits.iter().filter(|&&f| !f).count() as u32;
        self.clipped += self.boxes.iter().any(|r| r.x < PAD - 1.0) as u32;
    }

    fn move_focus(&mut self, dir: isize) {
        let n = self.stops() as isize;
        self.focus = (self.focus as isize + dir).rem_euclid(n) as usize;
        self.focus_visible = true;
        let r = if self.focus == self.d.buttons.len() { self.check } else { self.boxes[self.focus] };
        if self.d.buttons.get(self.focus).is_none_or(|b| b.detail.is_some()) {
            let lo = (r.bottom() + 8.0 - self.footer).max(0.0);
            self.scroll = self.scroll.clamp(lo.min(r.y - 8.0), (r.y - 8.0).max(0.0)).clamp(0.0, self.max_scroll());
        }
    }

    fn press(&mut self, i: usize) {
        match (self.d.buttons.get(i), &mut self.d.check) {
            (Some(b), _) => self.done = Some(b.id),
            (None, Some((_, on))) => *on = !*on,
            _ => {}
        }
    }

    /// Everything in it as text, for Ctrl+C.
    fn as_text(&self) -> String {
        let mut out: Vec<String> =
            [&self.d.title, &self.d.heading, &self.d.text].into_iter().filter(|s| !s.is_empty()).cloned().collect();
        out.push(self.d.buttons.iter().map(|b| format!("[{}]", b.label)).collect::<Vec<_>>().join(" "));
        out.join("\r\n\r\n").replace("\r\n", "\n").replace('\n', "\r\n")
    }
}

const CHECK_H: f32 = 20.0;

fn outer(size: (f32, f32), scale: f32, dpi: u32) -> (i32, i32) {
    let mut r =
        RECT { left: 0, top: 0, right: (size.0 * scale).round() as i32, bottom: (size.1 * scale).round() as i32 };
    // SAFETY: changes only r.
    unsafe { _ = AdjustWindowRectExForDpi(&mut r, STYLE, false, EX_STYLE, dpi) };
    (r.right - r.left, r.bottom - r.top)
}

fn run(state: &RefCell<State>, owner: Option<HWND>) {
    // SAFETY: reads the state of the app's own window.
    let shown = owner.filter(|&h| unsafe { IsWindowVisible(h).as_bool() && !IsIconic(h).as_bool() });
    let area = work_area(shown);
    let mut over = area;
    let (size, title) = {
        let mut s = state.borrow_mut();
        s.dpi = dpi_of(shown.unwrap_or_default());
        s.layout(area);
        (outer(s.size, s.c.scale(), s.dpi), Wide::new(&s.d.title))
    };
    // SAFETY: `state` outlives the window, which is destroyed below, and the class's function lives as long as the
    // program. Registering the class a second time only fails.
    let hwnd = unsafe {
        if let Some(h) = shown {
            _ = GetWindowRect(h, &mut over);
        }
        RegisterClassExW(&WNDCLASSEXW {
            cbSize: size_of::<WNDCLASSEXW>() as u32,
            lpfnWndProc: Some(proc),
            hInstance: instance(),
            lpszClassName: w!("TDialog"),
            ..Default::default()
        });
        let x = ((over.left + over.right - size.0) / 2).min(area.right - size.0).max(area.left);
        let y = ((over.top + over.bottom - size.1) / 2).min(area.bottom - size.1).max(area.top);
        CreateWindowExW(
            EX_STYLE,
            w!("TDialog"),
            title.p(),
            STYLE,
            x,
            y,
            size.0,
            size.1,
            owner,
            None,
            Some(instance()),
            Some((&raw const *state).cast()),
        )
    };
    let Ok(hwnd) = hwnd else { return };
    // Without an owner the size is only known now: every screen can have a scale of its own.
    let dpi = dpi_of(hwnd);
    if dpi != state.borrow().dpi {
        let (w, t) = {
            let mut s = state.borrow_mut();
            s.dpi = dpi;
            s.layout(area);
            outer(s.size, s.c.scale(), dpi)
        };
        let (x, y) = ((area.left + area.right - w) / 2, (area.top + area.bottom - t) / 2);
        // SAFETY: our own window.
        unsafe { _ = SetWindowPos(hwnd, None, x, y, w, t, SWP_NOZORDER | SWP_NOACTIVATE) };
    }
    theme::apply_to_frame(hwnd);
    // SAFETY: our own windows. The owner is back on before the dialog goes, so Windows returns to it.
    unsafe {
        // One that is off already belongs to another question.
        let owner = owner.filter(|&o| !EnableWindow(o, false).as_bool());
        _ = ShowWindow(hwnd, SW_SHOW);
        _ = SetForegroundWindow(hwnd);
        _ = SetFocus(Some(hwnd));
        let mut m = MSG::default();
        while state.borrow().done.is_none() {
            if GetMessageW(&mut m, None, 0, 0).0 <= 0 {
                PostQuitMessage(m.wParam.0 as i32);
                break;
            }
            _ = TranslateMessage(&m);
            DispatchMessageW(&m);
        }
        if let Some(o) = owner {
            _ = EnableWindow(o, true);
        }
        _ = DestroyWindow(hwnd);
        if let Some(o) = shown {
            _ = SetActiveWindow(o);
        }
    }
}

extern "system" fn proc(h: HWND, msg: u32, wp: WPARAM, lp: LPARAM) -> LRESULT {
    // SAFETY: the user data is null until WM_NCCREATE puts the RefCell there, which outlives the window.
    let state = unsafe {
        if msg == WM_NCCREATE {
            let c = &*(lp.0 as *const CREATESTRUCTW);
            SetWindowLongPtrW(h, GWLP_USERDATA, c.lpCreateParams as isize);
        }
        (GetWindowLongPtrW(h, GWLP_USERDATA) as *const RefCell<State>).as_ref()
    };
    // Windows sometimes calls again while a message is being handled; that one gets the default.
    if let Some(mut s) = state.and_then(|s| s.try_borrow_mut().ok()) {
        s.hwnd = h;
        if let Some(r) = message(&mut s, h, msg, wp, lp) {
            return LRESULT(r);
        }
    }
    // SAFETY: passes on what we were given.
    unsafe { DefWindowProcW(h, msg, wp, lp) }
}

fn message(s: &mut State, h: HWND, msg: u32, wp: WPARAM, lp: LPARAM) -> Option<isize> {
    let scale = s.c.scale();
    let mut repaint = true;
    match msg {
        WM_PAINT => {
            let (mut ps, mut r) = (PAINTSTRUCT::default(), RECT::default());
            // SAFETY: the standard paint pair around one copy.
            unsafe {
                _ = GetClientRect(h, &mut r);
                let dc = BeginPaint(h, &mut ps);
                s.paint(dc, (r.right, r.bottom));
                Gdi::show(dc, s.c.dc(), r.right, r.bottom);
                _ = EndPaint(h, &ps);
            }
            repaint = false;
        }
        WM_ERASEBKGND => return Some(1),
        WM_MOUSEMOVE | WM_LBUTTONDOWN | WM_LBUTTONUP => {
            s.ptr = ((lp.0 as i16) as f32 / scale, ((lp.0 >> 16) as i16) as f32 / scale);
            let old = s.hot;
            s.hot = s.hit();
            repaint = s.hot != old || msg != WM_MOUSEMOVE;
            let mut t = TRACKMOUSEEVENT {
                cbSize: size_of::<TRACKMOUSEEVENT>() as u32,
                dwFlags: TME_LEAVE,
                hwndTrack: h,
                dwHoverTime: 0,
            };
            // SAFETY: a filled-in structure of our own and a standard cursor.
            unsafe {
                _ = TrackMouseEvent(&mut t);
                SetCursor(LoadCursorW(None, if s.hot.is_some() { IDC_HAND } else { IDC_ARROW }).ok());
            }
            if msg == WM_LBUTTONDOWN {
                s.down = s.hot;
                s.focus_visible = false;
                if let Some(i) = s.hot {
                    s.focus = i;
                }
                // SAFETY: ends when the button is released.
                unsafe { SetCapture(h) };
            } else if msg == WM_LBUTTONUP {
                // SAFETY: ends the capture taken above; the call that follows from it is skipped by try_borrow.
                unsafe { _ = ReleaseCapture() };
                if let (Some(d), Some(i)) = (s.down.take(), s.hot)
                    && d == i
                {
                    s.press(i);
                }
            }
        }
        WM_MOUSELEAVE => s.hot = None,
        WM_SETCURSOR if (lp.0 & 0xFFFF) as u32 == HTCLIENT => return Some(1),
        WM_MOUSEWHEEL => {
            let turn = (wp.0 >> 16) as i16 as f32 / WHEEL_DELTA as f32;
            s.scroll = (s.scroll - turn * 64.0).clamp(0.0, s.max_scroll());
        }
        WM_KEYDOWN => match VIRTUAL_KEY(wp.0 as u16) {
            VK_TAB => s.move_focus(if key_down(VK_SHIFT) { -1 } else { 1 }),
            VK_LEFT | VK_UP => s.move_focus(-1),
            VK_RIGHT | VK_DOWN => s.move_focus(1),
            VK_PRIOR => s.scroll = (s.scroll - s.footer * 0.9).max(0.0),
            VK_NEXT => s.scroll = (s.scroll + s.footer * 0.9).min(s.max_scroll()),
            // A key still held from the page behind must not answer the question.
            VK_RETURN | VK_SPACE if lp.0 & (1 << 30) == 0 => s.press(s.focus),
            VK_ESCAPE => s.done = Some(s.d.cancel),
            VIRTUAL_KEY(0x43) if key_down(VK_CONTROL) => copy_to_clipboard(h, &s.as_text()),
            _ => repaint = false,
        },
        WM_COPY => copy_to_clipboard(h, &s.as_text()),
        WM_COMMAND => {
            let id = (wp.0 & 0xFFFF) as i32;
            if s.d.buttons.iter().any(|b| b.id == id) {
                s.done = Some(id);
            } else if id == CANCEL {
                s.done = Some(s.d.cancel);
            }
        }
        WM_CLOSE => s.done = Some(s.d.cancel),
        WM_DPICHANGED => {
            s.dpi = (wp.0 >> 16) as u32;
            s.layout(work_area(Some(h)));
            let (w, t) = outer(s.size, s.c.scale(), s.dpi);
            // SAFETY: Windows passes the suggested place.
            unsafe {
                let r = &*(lp.0 as *const RECT);
                _ = SetWindowPos(h, None, r.left, r.top, w, t, SWP_NOZORDER | SWP_NOACTIVATE);
            }
        }
        WM_TEST_QUERY if wp.0 == query::CLIPPED => return Some(s.clipped as isize),
        _ => return None,
    }
    if repaint {
        // SAFETY: our own window.
        unsafe { _ = InvalidateRect(Some(h), None, false) };
    }
    Some(0)
}
