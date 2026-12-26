//! The controls. The app's [`crate::window::App::frame`] lays out and draws the whole page each time with [`Ui`].
//!
//! The same code also runs when something is pressed: then nothing is drawn, and the control that was pressed
//! returns its answer, so `if ui.button(..) { .. }` is all an app writes. Layout and hit areas can't drift apart.
//!
//! Every control has a number that must be unique on the page (tests check it). Controls with parts use a run of
//! numbers from the one given: `id`, `id + 1`, ...

use windows::Win32::Foundation::*;
use windows::Win32::UI::Controls::*;
use windows::Win32::UI::Input::KeyboardAndMouse::*;
use windows::Win32::UI::WindowsAndMessaging::*;
use windows::core::w;

use crate::canvas::*;
use crate::geom::{Rect, rect};
use crate::sys::{Wide, from_wide, instance};
use crate::theme::{self, Color, Mode, Palette, TEXT_STOPS, palette};
use crate::window::Host;

pub type Id = u32;

/// Height of buttons and other controls people click.
pub const CONTROL_H: f32 = 32.0;
/// Default height of a row with a label and a description.
pub const ROW_H: f32 = 52.0;
/// Default height of a row with a label and a choice.
pub const CHOICE_H: f32 = 44.0;
/// Ids below this are free for apps; the rest belongs to the shared parts.
pub const RESERVED_IDS: Id = 0x7000_0000;

/// Answer of [`Ui::drag`].
#[derive(Clone, Copy, Debug, PartialEq)]
pub enum Drag {
    Start,
    Move,
    End,
}

#[derive(Clone, Copy, PartialEq, Eq, Debug, Default)]
pub enum Kind {
    #[default]
    Normal,
    /// The one main action of a page or dialog.
    Primary,
    /// Deletes or can't be undone.
    Danger,
}

/// What reached a control.
#[derive(Clone, Copy, Debug, PartialEq)]
pub enum Input {
    Click,
    DoubleClick,
    RightClick,
    /// A key the control asked for.
    Key(VIRTUAL_KEY),
    /// The pointer moved with the button down (sliders).
    Drag,
    /// The button was let go after a drag.
    Drop,
    /// A line of the control's drop-down list.
    Pick(usize),
    /// The text of a text box changed.
    Text,
}

/// Which input besides a click a control wants.
#[derive(Clone, Copy, Default)]
struct Wants {
    /// Arrow keys, Home, End, Page Up and Page Down go to the control instead of moving the focus or the page.
    keys: bool,
    drag: bool,
    /// The pointer may be anywhere when the button is released.
    release: bool,
    right: bool,
    /// Stops or lines, numbered from the control's own id. 0: none.
    parts: Id,
}

struct Hit {
    id: Id,
    /// On the screen, cut to what is visible.
    r: Rect,
    wants: Wants,
}

struct Area {
    id: Id,
    view: Rect,
    content: f32,
}

struct Edit {
    id: Id,
    hwnd: HWND,
    /// Text both sides agreed on last.
    text: String,
    at: RECT,
    seen: bool,
    font: isize,
}

struct Popup {
    id: Id,
    anchor: Rect,
    items: Vec<String>,
    hot: usize,
    first: usize,
}

const POPUP_ROW: f32 = 32.0;

#[derive(Clone, Copy, PartialEq)]
enum Pass {
    Paint,
    Activate(Id, Input),
}

#[derive(Default, Clone, Copy)]
pub struct TextBox<'a> {
    /// Shown while the box is empty.
    pub hint: &'a str,
    pub multiline: bool,
    pub password: bool,
    pub read_only: bool,
    /// Digits only.
    pub number: bool,
    /// Longest text, in UTF-16 units. 0: 32,000.
    pub max: usize,
}

#[derive(Clone, Copy, PartialEq, Debug)]
pub enum TextEvent {
    Changed,
    /// Enter in a box with one line.
    Enter,
}

#[derive(Clone, Copy, PartialEq, Debug)]
pub enum ListEvent {
    Select(usize),
    /// The check box was clicked, or Space was pressed on the row.
    Toggle(usize),
    /// Double click or Enter.
    Open(usize),
    /// Right click: show a menu for this row.
    Menu(usize),
}

pub struct List {
    pub count: usize,
    pub row_h: f32,
    pub selected: Option<usize>,
    /// The first 32 units of a row are its check box.
    pub checks: bool,
}

/// Numbers about the last frame, for tests.
#[derive(Clone, Copy, Default, Debug)]
pub struct Stats {
    /// Texts that were cut off.
    pub clipped: u32,
    /// Controls that stick out of the window sideways.
    pub outside: u32,
    /// Controls that share a number with another one.
    pub duplicate: u32,
}

pub struct Ui {
    /// For drawing something of your own. In layout units, like everything here.
    pub c: Gdi,
    /// Size of the window in layout units.
    pub w: f32,
    pub h: f32,
    host: &'static Host,
    pass: Pass,
    stats: Stats,

    offset: f32,
    clip: Rect,
    stack: Vec<Id>,
    blocked: bool,
    disabled: bool,

    hits: Vec<Hit>,
    /// Controls that can't be used now, only for their tips.
    asleep: Vec<(Id, Rect)>,
    order: Vec<Id>,
    areas: Vec<Area>,
    scrolls: Vec<(Id, f32)>,
    tracks: Vec<Rect>,
    /// The tabs on the page: first id, how many, which one is open.
    tab_bar: Option<(Id, usize, usize)>,
    edits: Vec<Edit>,
    popup: Option<Popup>,

    hover: Id,
    /// The one of `asleep` under the pointer.
    hover_asleep: Id,
    active: Id,
    focus: Id,
    focus_visible: bool,
    focus_at: Rect,
    focus_stack: Vec<Id>,
    bring_focus: bool,
    /// Pointer on the screen, in units.
    ptr: (f32, f32),
    drag_bar: Option<(Id, f32)>,
    tip_on: bool,
    tip_text: String,
    last: (Id, Rect),
}

impl Ui {
    pub(crate) fn new(host: &'static Host) -> Ui {
        Ui {
            c: Gdi::new(),
            w: 0.0,
            h: 0.0,
            host,
            pass: Pass::Activate(0, Input::Click),
            stats: Stats::default(),
            offset: 0.0,
            clip: Rect::default(),
            stack: Vec::new(),
            blocked: false,
            disabled: false,
            hits: Vec::new(),
            asleep: Vec::new(),
            order: Vec::new(),
            areas: Vec::new(),
            scrolls: Vec::new(),
            tracks: Vec::new(),
            tab_bar: None,
            edits: Vec::new(),
            popup: None,
            hover: 0,
            hover_asleep: 0,
            active: 0,
            focus: 0,
            focus_visible: false,
            focus_at: Rect::default(),
            focus_stack: Vec::new(),
            bring_focus: false,
            ptr: (-1.0, -1.0),
            drag_bar: None,
            tip_on: false,
            tip_text: String::new(),
            last: (0, Rect::default()),
        }
    }

    // ---- for apps ----

    pub fn host(&self) -> &'static Host {
        self.host
    }
    pub fn colors(&self) -> &'static Palette {
        palette()
    }
    /// The whole window.
    pub fn bounds(&self) -> Rect {
        rect(0.0, 0.0, self.w, self.h)
    }
    /// True while drawing; false when the page runs to answer a click. Skip slow work then.
    pub fn painting(&self) -> bool {
        self.pass == Pass::Paint
    }
    /// Part of the page that is on the screen. Rows outside it can be skipped.
    pub fn is_visible(&self, r: Rect) -> bool {
        r.bottom() - self.offset > self.clip.y && r.y - self.offset < self.clip.bottom()
    }
    pub fn hovered(&self, id: Id) -> bool {
        !self.blocked && self.popup.is_none() && self.hover == id && id != 0
    }
    pub fn pressed(&self, id: Id) -> bool {
        self.hovered(id) && self.active == id
    }
    /// Has the keyboard focus and should show it.
    pub fn focused(&self, id: Id) -> bool {
        !self.blocked && self.focus_visible && self.focus == id && id != 0
    }
    /// Moves the keyboard focus, for example into a panel that just opened.
    pub fn set_focus(&mut self, id: Id) {
        self.focus = id;
        self.bring_focus = true;
    }
    /// Like [`Ui::set_focus`], and shows the focus ring as after a key.
    pub fn show_focus(&mut self, id: Id) {
        self.set_focus(id);
        self.focus_visible = true;
    }
    /// The control that has the keyboard focus, shown or not. 0: none.
    pub fn focus(&self) -> Id {
        self.focus
    }
    /// The control under the pointer. 0: none.
    pub fn hover(&self) -> Id {
        self.hover
    }
    /// The control the mouse button is held on. 0: none.
    pub fn active(&self) -> Id {
        self.active
    }
    /// Where the pointer is, in units on the screen; less than 0 outside the window.
    pub fn at(&self) -> (f32, f32) {
        self.ptr
    }
    pub fn ctrl(&self) -> bool {
        key_down(VK_CONTROL)
    }
    pub fn shift(&self) -> bool {
        key_down(VK_SHIFT)
    }

    /// Controls inside are gray and can't be used.
    pub fn enabled<T>(&mut self, on: bool, f: impl FnOnce(&mut Ui) -> T) -> T {
        let was = self.disabled;
        self.disabled |= !on;
        let r = f(self);
        self.disabled = was;
        r
    }

    /// Call before the page when a panel is open over it: the page is drawn but can't be used.
    pub fn block_page(&mut self, on: bool) {
        self.blocked = on;
    }

    /// Text; counted when it doesn't fit, so tests find it.
    pub fn text(&mut self, s: &str, r: Rect, font: Font, color: Color, style: Style) {
        if self.painting() && self.is_visible(r) && !self.c.text(s, r, font, color, style) {
            self.stats.clipped += 1;
        }
    }
    /// Text that may be cut off with "..." (a file path, a name from outside).
    pub fn text_cut(&mut self, s: &str, r: Rect, font: Font, color: Color, style: Style) {
        if self.painting() && self.is_visible(r) {
            self.c.text(s, r, font, color, style);
        }
    }
    /// Text in as many lines as it needs, from the top of `r`; returns its height.
    pub fn paragraph(&mut self, s: &str, r: Rect, font: Font, color: Color) -> f32 {
        let h = self.c.wrapped(s, font, r.w).1;
        self.text(s, rect(r.x, r.y, r.w, h + 1.0), font, color, WRAP);
        h
    }

    /// A scrolling part of the window. `f` gets the box to lay out in (as tall as the view) and returns the height
    /// it used. Can be nested.
    pub fn scroll(&mut self, id: Id, view: Rect, f: impl FnOnce(&mut Ui, Rect) -> f32) {
        let screen = view.moved(0.0, -self.offset).intersect(&self.clip);
        let (offset, clip) = (self.offset, self.clip);
        let at = self.scroll_pos(id);
        self.stack.push(id);
        self.offset += at;
        self.clip = screen;
        self.apply_view();
        let used = f(self, view);
        self.stack.pop();
        self.offset = offset;
        self.clip = clip;
        self.apply_view();
        if self.painting() && !self.blocked {
            self.areas.push(Area { id, view: rect(view.x, view.y - offset, view.w, view.h), content: used });
        }
        if self.painting() && used > view.h + 0.5 {
            let bar = self.bar(id, rect(view.x, view.y - offset, view.w, view.h), used);
            let on = self.drag_bar.is_some_and(|d| d.0 == id)
                || (!self.blocked && self.bar_zone(view.moved(0.0, -offset)).contains(self.ptr.0, self.ptr.1));
            let w = if on { 6.0 } else { 3.0 };
            let ink = if on { palette().control } else { palette().text3 };
            self.c.fill_round(rect(bar.right() - w, bar.y + offset, w, bar.h), w / 2.0, ink);
        }
    }

    pub fn scroll_pos(&self, id: Id) -> f32 {
        self.scrolls.iter().find(|s| s.0 == id).map_or(0.0, |s| s.1)
    }
    pub fn scroll_to(&mut self, id: Id, pos: f32) {
        match self.scrolls.iter_mut().find(|s| s.0 == id) {
            Some(s) => s.1 = pos.max(0.0),
            None => self.scrolls.push((id, pos.max(0.0))),
        }
    }

    /// A panel over the page, centered, that scrolls when it is taller than the window. Call after the page, with
    /// [`Ui::block_page`] on. `f` gets the panel's box.
    pub fn panel(&mut self, id: Id, w: f32, h: f32, f: impl FnOnce(&mut Ui, Rect)) {
        let p = palette();
        self.blocked = false;
        // Only when the page is drawn: until the next frame, keys and the mouse go by what is on the screen.
        if self.painting() {
            self.order.clear();
            self.hits.clear();
            self.asleep.clear();
            self.areas.clear();
            self.tracks.clear();
            self.tab_bar = None;
        }
        self.c.fill_rect(self.bounds(), p.scrim);
        let r = rect((self.w - w) / 2.0, ((self.h - h) / 2.0).max(8.0), w, h);
        self.scroll(id, self.bounds(), |ui, _| {
            ui.c.fill_round(r, 12.0, p.surface);
            ui.c.stroke_round(r, 12.0, p.control, 1.0);
            f(ui, r);
            h + 16.0
        });
    }

    // ---- controls ----

    /// A clickable area of your own. True when it was clicked.
    pub fn click(&mut self, id: Id, r: Rect) -> bool {
        self.input(id, r, Wants::default()).is_some()
    }

    /// An area of your own that can be dragged: answers when the button goes down on it, at every move, and when the
    /// button is let go. [`Ui::pointer_at`] says where.
    pub fn drag(&mut self, id: Id, r: Rect) -> Option<Drag> {
        match self.input(id, r, Wants { drag: true, ..Default::default() })? {
            Input::Click => Some(Drag::Start),
            Input::Drag => Some(Drag::Move),
            Input::Drop => Some(Drag::End),
            _ => None,
        }
    }
    /// Where the pointer is, in the units of the part of the page being laid out (scrolling included). None when it is
    /// outside the window. A page that shows this must be repainted when the pointer moves: use an area with
    /// [`Ui::drag`] or [`Ui::track`].
    pub fn pointer_at(&self) -> Option<(f32, f32)> {
        (self.ptr.0 >= 0.0 || self.active != 0).then_some((self.ptr.0, self.ptr.1 + self.offset))
    }
    /// An area that is painted again while the pointer moves over it, for example a chart that shows the value there.
    /// True while the pointer is on it. It takes no clicks and no keyboard focus.
    pub fn track(&mut self, r: Rect) -> bool {
        if self.painting() && !self.blocked {
            self.tracks.push(r.moved(0.0, -self.offset).intersect(&self.clip));
        }
        !self.blocked && self.pointer_at().is_some_and(|(x, y)| r.contains(x, y))
    }

    fn input(&mut self, id: Id, r: Rect, wants: Wants) -> Option<Input> {
        self.last = (id, r);
        if self.blocked || self.disabled {
            if self.painting() && !self.blocked {
                self.asleep.push((id, r.moved(0.0, -self.offset).intersect(&self.clip)));
            }
            return None;
        }
        match self.pass {
            Pass::Paint => {
                let on_screen = r.moved(0.0, -self.offset);
                if r.x < -0.5 || r.right() > self.w + 0.5 {
                    self.stats.outside += 1;
                }
                let end = |id: Id, parts: Id| id + parts.max(1);
                if self.hits.iter().any(|h| h.id < end(id, wants.parts) && id < end(h.id, h.wants.parts)) {
                    self.stats.duplicate += 1;
                }
                self.hits.push(Hit { id, r: on_screen.intersect(&self.clip), wants });
                self.order.push(id);
                if id == self.focus {
                    self.focus_at = on_screen;
                    self.focus_stack.clone_from(&self.stack);
                }
                None
            }
            Pass::Activate(target, input) => (target == id).then_some(input),
        }
    }

    pub fn card(&mut self, r: Rect) {
        self.c.fill_round(r, 12.0, palette().surface);
        self.c.stroke_round(r, 12.0, palette().border, 1.0);
    }

    pub fn divider(&mut self, x: f32, y: f32, w: f32) {
        self.c.fill_rect(rect(x, y, w, 1.0), palette().border);
    }

    /// The keyboard focus ring for an area of your own ([`Ui::click`]).
    pub fn ring(&mut self, id: Id, r: Rect, radius: f32) {
        if self.focused(id) {
            focus_ring(&mut self.c, r, radius, palette().accent_hi);
        }
    }

    /// Width a button needs for its label.
    pub fn button_w(&self, label: &str) -> f32 {
        (self.c.text_width(label, Font::Bold) + 32.0).ceil()
    }

    pub fn button(&mut self, id: Id, r: Rect, label: &str, kind: Kind) -> bool {
        let hit = self.click(id, r);
        if self.painting() {
            let look = self.look(id);
            draw_button(&mut self.c, r, label, kind, look);
            self.check_fit(label, r.w - 16.0, Font::Bold);
        }
        hit
    }

    /// A button with round ends that shows a state, for the top of a page. `dot`: a colored point before the text.
    pub fn pill(&mut self, id: Id, x: f32, y: f32, label: &str, dot: Option<Color>, kind: Kind) -> (bool, Rect) {
        let p = palette();
        let lead = if dot.is_some() { 14.0 } else { 0.0 };
        let r = rect(x, y, (self.c.text_width(label, Font::Bold) + 32.0 + lead).ceil(), CONTROL_H);
        let hit = self.click(id, r);
        if self.painting() {
            let hot = self.hovered(id);
            let (fill, ink) = match kind {
                _ if self.disabled => (p.surface2, p.text3),
                Kind::Primary => (if hot { p.accent_hi } else { p.accent }, p.on_accent),
                _ => (if hot { p.surface3 } else { p.surface2 }, p.text),
            };
            self.c.fill_round(r, 16.0, fill);
            if kind != Kind::Primary {
                self.c.stroke_round(r, 16.0, p.control, 1.0);
            }
            if let Some(c) = dot {
                self.c.fill_circle(r.x + 18.0, r.y + 16.0, 5.0, c);
            }
            self.text(label, rect(r.x + 16.0 + lead, r.y, r.w - 31.0 - lead, r.h), Font::Bold, ink, LEFT);
            self.ring(id, r, 16.0);
        }
        (hit, r)
    }

    fn look(&self, id: Id) -> Look {
        Look { hot: self.hovered(id), down: self.pressed(id), focus: self.focused(id), off: self.disabled }
    }

    fn check_fit(&mut self, s: &str, w: f32, font: Font) {
        if self.c.text_width(s, font) > w + 1.0 {
            self.stats.clipped += 1;
        }
    }

    /// Label and one-line description at the left of a row; `right` units stay free for the control.
    pub fn row_text(&mut self, r: Rect, label: &str, desc: &str, right: f32) {
        let p = palette();
        let t = rect(r.x + 16.0, 0.0, r.w - 16.0 - right, 20.0);
        let ink = if self.disabled { p.text3 } else { p.text };
        if desc.is_empty() {
            self.text(label, Rect { y: r.y, h: r.h, ..t }, Font::Bold, ink, LEFT);
        } else {
            let y = r.y + (r.h - 40.0) / 2.0;
            self.text(label, Rect { y, ..t }, Font::Bold, ink, LEFT);
            self.text(desc, Rect { y: y + 20.0, ..t }, Font::Small, p.text2, LEFT);
        }
    }

    /// Width of a column that fits these labels (semibold) and descriptions.
    pub fn label_w(&self, labels: &[&str], descs: &[&str]) -> f32 {
        let l = labels.iter().map(|s| self.c.text_width(s, Font::Bold));
        l.chain(descs.iter().map(|s| self.c.text_width(s, Font::Small))).fold(0.0, f32::max).ceil() + 1.0
    }

    /// Only the switch, 44 x 24, with On or Off beside it (80 units together).
    fn switch(&mut self, x: f32, y: f32, on: bool) {
        let p = palette();
        let r = rect(x, y, 44.0, 24.0);
        let (fill, knob) = match (on, self.disabled) {
            (true, false) => (p.accent, p.on_accent),
            (true, true) => (p.control, p.surface),
            _ => (p.surface3, p.text2),
        };
        self.c.fill_round(r, 12.0, fill);
        if !on {
            self.c.stroke_round(r, 12.0, p.control, 1.0);
        }
        self.c.fill_circle(if on { r.right() - 12.0 } else { r.x + 12.0 }, r.y + 12.0, 8.0, knob);
        let ink = if on && !self.disabled { p.text } else { p.text2 };
        self.text(if on { "On" } else { "Off" }, rect(r.right() + 8.0, r.y, 28.0, 24.0), Font::Small, ink, LEFT);
    }

    /// A row with a switch, clickable as a whole. `label_w`: the switch follows this far after the label's start
    /// (see [`Ui::label_w`]); None puts it at the right edge. True when it was clicked.
    pub fn toggle_row(&mut self, id: Id, r: Rect, label: &str, desc: &str, on: bool, label_w: Option<f32>) -> bool {
        let hit = self.click(id, r);
        if self.painting() {
            if self.hovered(id) {
                self.c.fill_round(r, 8.0, palette().surface2);
            }
            let right = label_w.map_or(16.0 + 80.0 + 12.0, |w| r.w - 16.0 - w);
            self.row_text(r, label, desc, right);
            let x = label_w.map_or(r.right() - 16.0 - 80.0, |w| r.x + 16.0 + w + 12.0);
            self.switch(x, r.y + r.h / 2.0 - 12.0, on);
            self.ring(id, r.inset(2.0), 6.0);
        }
        hit
    }

    /// A check box with its label. `on`: None draws a dash (some of several).
    pub fn check(&mut self, id: Id, r: Rect, label: &str, on: Option<bool>) -> bool {
        let hit = self.click(id, r);
        if self.painting() {
            let b = r.v_center(18.0, 18.0);
            let hot = self.hovered(id);
            draw_check(&mut self.c, b, on, hot);
            let ink = if self.disabled { palette().text3 } else { palette().text };
            self.text(label, rect(r.x + 28.0, r.y, r.w - 28.0, r.h), Font::Body, ink, LEFT);
            self.ring(id, r, 6.0);
        }
        hit
    }

    /// One of several choices, as a box with a round mark.
    pub fn radio(&mut self, id: Id, r: Rect, label: &str, on: bool) -> bool {
        let p = palette();
        let hit = self.click(id, r);
        if self.painting() {
            let hot = self.hovered(id);
            self.c.fill_round(
                r,
                8.0,
                if on {
                    p.accent_dim
                } else if hot {
                    p.surface3
                } else {
                    p.surface2
                },
            );
            self.c.stroke_round(r, 8.0, if on { p.accent } else { p.control }, 1.0);
            let y = r.y + r.h / 2.0;
            self.c.stroke_circle(r.x + 18.0, y, 7.0, if on { p.accent } else { p.control }, 1.5);
            if on {
                self.c.fill_circle(r.x + 18.0, y, 3.5, p.accent);
            }
            self.text(label, rect(r.x + 34.0, r.y, r.w - 40.0, r.h), Font::Body, p.text, LEFT);
            self.ring(id, r, 8.0);
        }
        hit
    }

    /// A row of choices, one of them chosen. Uses `id` to `id + labels.len() - 1`. Returns a newly clicked one.
    pub fn segmented(&mut self, id: Id, r: Rect, labels: &[&str], sel: usize) -> Option<usize> {
        let p = palette();
        let widths: Vec<f32> = labels.iter().map(|l| self.c.text_width(l, Font::Bold) + 24.0).collect();
        let extra = (r.w - widths.iter().sum::<f32>()) / labels.len().max(1) as f32;
        self.c.fill_round(r, 8.0, p.surface2);
        self.c.stroke_round(r, 8.0, p.control, 1.0);
        let (mut left, mut hit) = (r, None);
        for (i, label) in labels.iter().enumerate() {
            let s = left.take_left(widths[i] + extra);
            let part = id + i as Id;
            if self.click(part, s) && i != sel {
                hit = Some(i);
            }
            if i == sel {
                self.c.fill_round(s.inset(3.0), 6.0, if self.disabled { p.surface3 } else { p.accent });
            } else if self.hovered(part) {
                self.c.fill_round(s.inset(3.0), 6.0, p.surface3);
            }
            let ink = match i == sel {
                _ if self.disabled => p.text3,
                true => p.on_accent,
                false => p.text,
            };
            self.text(label, s, Font::Bold, ink, CENTER);
            self.ring(part, s.inset(3.0), 6.0);
        }
        hit
    }

    /// The pages of a window. Uses `id` to `id + labels.len() - 1`. `dot`: a page with something new. Ctrl+Tab and
    /// Ctrl+Shift+Tab switch the first tabs on the page from anywhere, Left and Right when a tab has the focus.
    pub fn tabs(&mut self, id: Id, r: Rect, labels: &[&str], sel: usize, dot: Option<usize>) -> Option<usize> {
        let p = palette();
        let (mut left, mut hit) = (r, None);
        if self.painting() && !self.blocked && !self.disabled && self.tab_bar.is_none() && !labels.is_empty() {
            self.tab_bar = Some((id, labels.len(), sel));
        }
        for (i, label) in labels.iter().enumerate() {
            let part = id + i as Id;
            let extra = if dot == Some(i) { 12.0 } else { 0.0 };
            let t = left.take_left(self.c.text_width(label, Font::Bold).ceil() + 25.0 + extra);
            if self.click(part, t) && i != sel {
                hit = Some(i);
            }
            if self.painting() {
                if self.hovered(part) && i != sel {
                    self.c.fill_round(t.inset_xy(2.0, 2.0), 6.0, p.surface2);
                }
                let ink = if i == sel { p.text } else { p.text2 };
                self.text(label, rect(t.x + 12.0, t.y, t.w - 24.0 - extra, t.h), Font::Bold, ink, LEFT);
                if extra > 0.0 {
                    self.c.fill_circle(t.right() - 13.0, t.y + t.h / 2.0, 4.0, p.accent);
                }
                if i == sel {
                    self.c.fill_round(rect(t.x + 12.0, t.bottom() - 3.0, t.w - 24.0 - extra, 3.0), 1.5, p.accent);
                }
                self.ring(part, t.inset(4.0), 6.0);
            }
        }
        hit
    }

    /// A slider with fixed stops: drag or click, then release to choose; arrow keys, Home and End choose at once.
    /// The label of the stop stands at its right.
    pub fn stops(&mut self, id: Id, r: Rect, labels: &[&str], sel: usize) -> Option<usize> {
        let last = labels.len() - 1;
        let sel = sel.min(last);
        let track = slider_track(r);
        let near = |x: f32| (((x - track.x) / track.w * last as f32).round().max(0.0) as usize).min(last);
        let hit =
            self.input(id, r, Wants { keys: true, release: true, parts: labels.len() as Id, ..Default::default() });
        let mut shown = sel;
        if self.active == id && !self.blocked {
            shown = near(self.ptr.0);
        }
        if self.painting() {
            self.draw_slider(id, track, shown as f32 / last as f32);
            let v = rect(track.right() + 14.0, r.y, r.right() - track.right() - 14.0, r.h);
            self.text(labels[shown], v, Font::Bold, palette().text, LEFT);
        }
        let to = match hit? {
            Input::Key(VK_LEFT | VK_DOWN) => sel.saturating_sub(1),
            Input::Key(VK_RIGHT | VK_UP) => (sel + 1).min(last),
            Input::Key(VK_HOME) => 0,
            Input::Key(VK_END) => last,
            Input::Click => near(self.ptr.0),
            Input::Pick(i) => i.min(last),
            _ => return None,
        };
        (to != sel).then_some(to)
    }

    /// A slider over a range; answers all the time while it is dragged. `label` stands at its right.
    pub fn slider(&mut self, id: Id, r: Rect, range: (f32, f32), step: f32, value: f32, label: &str) -> Option<f32> {
        let (lo, hi) = range;
        let track = slider_track(r);
        let hit = self.input(id, r, Wants { keys: true, drag: true, ..Default::default() });
        if self.painting() {
            self.draw_slider(id, track, ((value - lo) / (hi - lo)).clamp(0.0, 1.0));
            let v = rect(track.right() + 14.0, r.y, r.right() - track.right() - 14.0, r.h);
            self.text(label, v, Font::Bold, palette().text, LEFT);
        }
        let to = match hit? {
            Input::Key(VK_LEFT | VK_DOWN) => value - step,
            Input::Key(VK_RIGHT | VK_UP) => value + step,
            Input::Key(VK_PRIOR) => value + step * 10.0,
            Input::Key(VK_NEXT) => value - step * 10.0,
            Input::Key(VK_HOME) => lo,
            Input::Key(VK_END) => hi,
            Input::Click | Input::Drag => lo + (self.ptr.0 - track.x) / track.w * (hi - lo),
            _ => return None,
        };
        let to = (((to - lo) / step).round() * step + lo).clamp(lo, hi);
        (to != value).then_some(to)
    }

    fn draw_slider(&mut self, id: Id, t: Rect, at: f32) {
        let p = palette();
        let (x, y) = (t.x + t.w * at, t.y + t.h / 2.0);
        let ink = if self.disabled { p.control } else { p.accent };
        self.c.fill_round(rect(t.x, y - 2.0, t.w, 4.0), 2.0, p.control);
        self.c.fill_round(rect(t.x, y - 2.0, x - t.x, 4.0), 2.0, ink);
        if self.focused(id) {
            self.c.stroke_circle(x, y, 13.0, p.accent_hi, 2.0);
        }
        self.c.fill_circle(x, y, 10.0, p.control);
        self.c.fill_circle(x, y, 9.0, p.surface);
        self.c.fill_circle(x, y, if self.hovered(id) { 7.0 } else { 6.0 }, ink);
    }

    /// A list to choose from that opens over the page.
    pub fn dropdown(&mut self, id: Id, r: Rect, items: &[&str], sel: usize) -> Option<usize> {
        let p = palette();
        let hit = self.input(id, r, Wants { keys: true, parts: items.len() as Id, ..Default::default() });
        if self.painting() {
            let open = self.popup.as_ref().is_some_and(|o| o.id == id);
            let hot = self.hovered(id) || open;
            self.c.fill_round(r, 8.0, if hot && !self.disabled { p.surface3 } else { p.surface2 });
            self.c.stroke_round(r, 8.0, if open { p.accent } else { p.control }, 1.0);
            let ink = if self.disabled { p.text3 } else { p.text };
            let t = rect(r.x + 12.0, r.y, r.w - 40.0, r.h);
            self.text(items.get(sel).unwrap_or(&""), t, Font::Body, ink, LEFT);
            let (x, y) = (r.right() - 18.0, r.y + r.h / 2.0);
            self.c.line((x - 4.0, y - 2.0), (x, y + 2.0), p.text2, 1.5);
            self.c.line((x, y + 2.0), (x + 4.0, y - 2.0), p.text2, 1.5);
            self.ring(id, r, 8.0);
        }
        let last = items.len().checked_sub(1)?;
        let to = match hit? {
            Input::Pick(i) => i,
            Input::Key(VK_UP | VK_LEFT) => sel.saturating_sub(1),
            Input::Key(VK_DOWN | VK_RIGHT) => (sel + 1).min(last),
            Input::Key(VK_HOME) => 0,
            Input::Key(VK_END) => last,
            Input::Click => {
                let mut p = Popup {
                    id,
                    anchor: r.moved(0.0, -self.offset),
                    items: items.iter().map(|s| s.to_string()).collect(),
                    hot: sel.min(last),
                    first: 0,
                };
                // It opens with the chosen line on the screen.
                p.first = (p.hot + 1).saturating_sub(self.popup_rows(&p));
                self.popup = Some(p);
                return None;
            }
            _ => return None,
        };
        (to != sel && to <= last).then_some(to)
    }

    /// Text people can click to open something. Returns whether it was clicked and its box.
    pub fn link(&mut self, id: Id, x: f32, y: f32, text: &str, font: Font) -> (bool, Rect) {
        let r = rect(x, y, self.c.text_width(text, font).ceil() + 1.0, 20.0);
        let hit = self.click(id, r);
        if self.painting() {
            let ink = palette().accent_hi;
            self.text(text, r, font, ink, LEFT);
            if self.hovered(id) || self.focused(id) {
                self.c.fill_rect(rect(r.x, r.y + 17.0, r.w - 1.0, 1.0), ink);
            }
            self.ring(id, r, 2.0);
        }
        (hit, r)
    }

    /// `part`: 0 to 1.
    pub fn progress(&mut self, r: Rect, part: f32) {
        let part = part.clamp(0.0, 1.0);
        self.c.fill_round(r, r.h / 2.0, palette().surface3);
        if part > 0.0 {
            self.c.fill_round(rect(r.x, r.y, (r.w * part).max(r.h), r.h), r.h / 2.0, palette().accent);
        }
    }

    /// Rows that scroll inside `r`; one Tab stop, with arrow keys, Home, End, Page Up and Page Down. Only the rows on
    /// the screen are drawn: `row` gets the row's number, its box and whether it is selected.
    pub fn list(
        &mut self,
        id: Id,
        r: Rect,
        l: List,
        mut row: impl FnMut(&mut Ui, usize, Rect, bool),
    ) -> Option<ListEvent> {
        let p = palette();
        let wants = Wants { keys: true, right: true, ..Default::default() };
        let hit = self.input(id, r, wants);
        let total = l.count as f32 * l.row_h;
        let max = (total - r.h).max(0.0);
        let pos = self.scroll_pos(id).min(max);
        let over = {
            let y = self.ptr.1 + self.offset - r.y + pos;
            (y >= 0.0).then_some((y / l.row_h) as usize).filter(|&i| i < l.count)
        };
        let hot = if self.hovered(id) { over } else { None };
        self.scroll(id, r, |ui, v| {
            let first = (pos / l.row_h) as usize;
            let last = (((pos + v.h) / l.row_h).ceil() as usize).min(l.count);
            for i in first..last {
                let b = rect(v.x, v.y + i as f32 * l.row_h, v.w, l.row_h);
                let sel = l.selected == Some(i);
                if sel || hot == Some(i) {
                    ui.c.fill_round(b.inset_xy(2.0, 1.0), 6.0, if sel { p.accent_dim } else { p.surface2 });
                }
                row(ui, i, b, sel);
            }
            total
        });
        self.ring(id, r.inset(4.0), 4.0);
        // The list itself is what tips and the focus belong to, not the last row drawn.
        self.last = (id, r);

        let hit = hit?;
        if l.count == 0 {
            return None;
        }
        let page = ((r.h / l.row_h) as usize).max(1);
        let at = l.selected.unwrap_or(0);
        let to = match hit {
            Input::Click if l.checks && self.ptr.0 < r.x + 32.0 => {
                return over.map(ListEvent::Toggle);
            }
            Input::Click => return over.map(ListEvent::Select),
            Input::DoubleClick => return over.map(ListEvent::Open),
            Input::RightClick => return over.map(ListEvent::Menu),
            Input::Key(VK_SPACE) => return l.selected.map(ListEvent::Toggle),
            Input::Key(VK_RETURN) => return l.selected.map(ListEvent::Open),
            Input::Key(_) if l.selected.is_none() => 0,
            Input::Key(VK_UP) => at.saturating_sub(1),
            Input::Key(VK_DOWN) => at + 1,
            Input::Key(VK_PRIOR) => at.saturating_sub(page),
            Input::Key(VK_NEXT) => at + page,
            Input::Key(VK_HOME) => 0,
            Input::Key(VK_END) => l.count - 1,
            _ => return None,
        }
        .min(l.count - 1);
        let (top, bottom) = (to as f32 * l.row_h, (to + 1) as f32 * l.row_h);
        self.scroll_to(id, pos.clamp((bottom - r.h).max(0.0), top.max(bottom - r.h)));
        Some(ListEvent::Select(to))
    }

    /// The check box of a list row (see [`List::checks`]).
    pub fn row_check(&mut self, row: Rect, on: Option<bool>) {
        let b = rect(row.x + 10.0, row.y + (row.h - 18.0) / 2.0, 18.0, 18.0);
        draw_check(&mut self.c, b, on, false);
    }

    /// Shown when the pointer rests on the control drawn just before. Wraps by itself.
    pub fn tip(&mut self, text: &str) {
        let id = self.last.0;
        let asleep = !self.blocked && self.popup.is_none() && self.hover_asleep == id && id != 0;
        if self.painting() && self.tip_on && (self.hovered(id) || asleep) {
            self.tip_text.clear();
            self.tip_text.push_str(text);
        }
    }

    /// Dark, Light, Match Windows. Uses `id` to `id + 2`. Returns a new choice; save it and call
    /// [`Ui::apply_look`].
    pub fn theme_choice(&mut self, id: Id, r: Rect) -> Option<Mode> {
        let hit = self.segmented(id, r, &Mode::LABELS, theme::mode() as usize);
        if self.hovered(id + 2) {
            self.last.0 = id + 2;
            self.tip("Follows the app mode in Windows Settings, Personalization, Colors.");
        }
        hit.map(|i| Mode::ALL[i])
    }

    /// The five text sizes. Returns a new one in percent; save it and call [`Ui::apply_look`].
    pub fn text_size_choice(&mut self, id: Id, r: Rect) -> Option<u32> {
        const LABELS: [&str; 5] = ["70%", "85%", "100%", "125%", "150%"];
        let at = TEXT_STOPS.iter().position(|&s| s == theme::text_size()).unwrap_or(2);
        self.stops(id, r, &LABELS, at).map(|i| TEXT_STOPS[i])
    }

    /// Switches the whole app to this look, now.
    pub fn apply_look(&mut self, mode: Mode, text_percent: u32) {
        theme::set(mode, text_percent);
        self.host.apply_look();
    }

    /// A box to type in: Windows' own edit control, so selection, clipboard, undo and input methods all work.
    pub fn text_box(&mut self, id: Id, r: Rect, text: &mut String, o: TextBox) -> Option<TextEvent> {
        let p = palette();
        let hit = self.input(id, r, Wants::default());
        if let Some(i) = hit {
            let e = self.edits.iter_mut().find(|e| e.id == id)?;
            return match i {
                Input::Text => {
                    e.text = window_text(e.hwnd);
                    let changed = *text != e.text;
                    text.clone_from(&e.text);
                    changed.then_some(TextEvent::Changed)
                }
                Input::Key(VK_RETURN) => Some(TextEvent::Enter),
                _ => {
                    focus_edit(e.hwnd, false);
                    None
                }
            };
        }
        if !self.painting() {
            return None;
        }
        let live = !self.blocked && !self.disabled;
        let has_focus = live && self.edits.iter().any(|e| e.id == id && has_focus(e.hwnd));
        self.c.fill_round(r, 8.0, p.surface2);
        self.c.stroke_round(r, 8.0, if has_focus { p.accent } else { p.control }, if has_focus { 2.0 } else { 1.0 });
        let line = self.c.wrapped("X", Font::Body, 100.0).1;
        let inner = if o.multiline { r.inset_xy(10.0, 8.0) } else { r.inset_xy(10.0, (r.h - line) / 2.0 - 0.5) };
        let on_screen = inner.moved(0.0, -self.offset);
        let whole = on_screen.y >= self.clip.y - 0.5 && on_screen.bottom() <= self.clip.bottom() + 0.5;
        if !live || !whole {
            // Under a panel, or partly scrolled away: only a picture of the box.
            let (s, ink) = if text.is_empty() { (o.hint, p.text3) } else { (text.as_str(), p.text) };
            let stars;
            let s = if o.password && !text.is_empty() {
                stars = "\u{25CF}".repeat(text.chars().count().min(64));
                &stars
            } else {
                s
            };
            self.text_cut(s, inner, Font::Body, ink, if o.multiline { WRAP } else { LEFT });
            return None;
        }
        self.place_edit(id, on_screen, text, o);
        None
    }

    fn place_edit(&mut self, id: Id, r: Rect, text: &str, o: TextBox) {
        let s = self.c.scale();
        let p = |v: f32| (v * s).round() as i32;
        let at = RECT { left: p(r.x), top: p(r.y), right: p(r.right()), bottom: p(r.bottom()) };
        let font = self.c.hfont(Font::Body);
        let parent = self.host.main_window().unwrap_or_default();
        let index = match self.edits.iter().position(|e| e.id == id) {
            Some(i) => i,
            None => {
                let mut style = WS_CHILD.0;
                style |= if o.multiline {
                    (ES_MULTILINE | ES_AUTOVSCROLL | ES_WANTRETURN) as u32 | WS_VSCROLL.0
                } else {
                    ES_AUTOHSCROLL as u32
                };
                for (on, bit) in [(o.password, ES_PASSWORD), (o.read_only, ES_READONLY), (o.number, ES_NUMBER)] {
                    if on {
                        style |= bit as u32;
                    }
                }
                // SAFETY: a standard control inside our own window, destroyed with it.
                let Ok(hwnd) = (unsafe {
                    CreateWindowExW(
                        WINDOW_EX_STYLE(0),
                        w!("EDIT"),
                        w!(""),
                        WINDOW_STYLE(style),
                        0,
                        0,
                        10,
                        10,
                        Some(parent),
                        Some(HMENU(id as usize as *mut _)),
                        Some(instance()),
                        None,
                    )
                }) else {
                    return;
                };
                let max = if o.max == 0 { 32_000 } else { o.max };
                send(hwnd, EM_SETLIMITTEXT, max, 0);
                if o.password {
                    send(hwnd, EM_SETPASSWORDCHAR, 0x25CF, 0);
                }
                let hint = Wide::new(o.hint);
                send(hwnd, EM_SETCUEBANNER, 1, hint.p().0 as isize);
                self.edits.push(Edit { id, hwnd, text: String::new(), at: RECT::default(), seen: true, font: 0 });
                self.edits.len() - 1
            }
        };
        let e = &mut self.edits[index];
        e.seen = true;
        if e.font != font.0 as isize {
            e.font = font.0 as isize;
            send(e.hwnd, WM_SETFONT, font.0 as usize, 1);
            send(e.hwnd, EM_SETMARGINS, (EC_LEFTMARGIN | EC_RIGHTMARGIN) as usize, 0);
        }
        if e.text != text {
            e.text = text.to_string();
            let w = Wide::new(text.replace("\r\n", "\n").replace('\n', "\r\n"));
            // SAFETY: the text outlives the call.
            unsafe { _ = SetWindowTextW(e.hwnd, w.p()) };
        }
        if e.at != at {
            e.at = at;
            let (w, h) = (at.right - at.left, at.bottom - at.top);
            // SAFETY: moves our own control.
            unsafe { _ = SetWindowPos(e.hwnd, None, at.left, at.top, w, h, SWP_NOZORDER | SWP_NOACTIVATE) };
        }
        // SAFETY: our own control. Doing nothing when it already shows avoids flicker.
        unsafe {
            if !IsWindowVisible(e.hwnd).as_bool() {
                _ = ShowWindow(e.hwnd, SW_SHOWNA);
            }
        }
    }

    // ---- for the window ----

    fn apply_view(&mut self) {
        if !self.painting() {
            return;
        }
        self.c.set_offset(self.offset);
        if self.clip == self.bounds() { self.c.unclip() } else { self.c.clip(self.clip) }
    }

    /// Draws a frame into the canvas. Runs again when the focus had to be scrolled into view.
    pub(crate) fn paint(
        &mut self,
        mut page: impl FnMut(&mut Ui),
        dc: windows::Win32::Graphics::Gdi::HDC,
        px: (i32, i32),
        mut part: Option<RECT>,
    ) {
        let partly = part.is_some();
        for turn in 0..3 {
            if partly && turn == 1 {
                // Something scrolled: Windows asked for one part only, but all of it changed.
                self.host.repaint();
            }
            self.c.begin(dc, px.0, px.1);
            if let Some(p) = part.take() {
                self.c.only(p);
            }
            self.start(Pass::Paint);
            self.hits.clear();
            self.asleep.clear();
            self.order.clear();
            self.areas.clear();
            self.tracks.clear();
            self.tab_bar = None;
            self.stats = Stats::default();
            self.focus_at = Rect::default();
            self.tip_text.clear();
            self.edits.iter_mut().for_each(|e| e.seen = false);
            self.c.fill_rect(self.bounds(), palette().bg);
            page(self);
            if !self.settle_scroll() {
                break;
            }
        }
        let moved = std::mem::take(&mut self.bring_focus);
        self.offset = 0.0;
        self.clip = self.bounds();
        self.blocked = false;
        self.apply_view();
        self.draw_popup();
        self.draw_tip();
        if self.host.resizable() && !self.host.is_full_screen() {
            for i in 0..3 {
                for j in 0..=i {
                    let (x, y) = (self.w - 5.0 - (i - j) as f32 * 4.0, self.h - 5.0 - j as f32 * 4.0);
                    self.c.fill_circle(x, y, 1.0, palette().text3);
                }
            }
        }
        self.c.end();
        self.pass = Pass::Activate(0, Input::Click);
        for e in self.edits.iter().filter(|e| !e.seen) {
            // SAFETY: our own controls.
            unsafe {
                if IsWindowVisible(e.hwnd).as_bool() {
                    if has_focus(e.hwnd) {
                        _ = SetFocus(self.host.main_window());
                    }
                    _ = ShowWindow(e.hwnd, SW_HIDE);
                }
            }
        }
        // A text box that was asked for before it was drawn for the first time.
        if moved && self.host.is_active() {
            self.focus_window();
        }
    }

    fn start(&mut self, pass: Pass) {
        self.pass = pass;
        self.offset = 0.0;
        self.clip = self.bounds();
        self.stack.clear();
        self.blocked = false;
        self.disabled = false;
    }

    /// Keeps scroll positions inside their content and the focus in view. True when something moved.
    fn settle_scroll(&mut self) -> bool {
        let mut moved = false;
        for i in 0..self.areas.len() {
            let a = &self.areas[i];
            let (id, view, max) = (a.id, a.view, (a.content - a.view.h).max(0.0));
            let at = self.scroll_pos(id);
            let mut to = at;
            if self.bring_focus && self.focus_at.w > 0.0 && self.focus_stack.contains(&id) {
                let (top, bottom) = (self.focus_at.y - 8.0, self.focus_at.bottom() + 8.0);
                if top < view.y {
                    to += top - view.y;
                } else if bottom > view.bottom() {
                    to += (bottom - view.bottom()).min(top - view.y);
                }
            }
            to = to.clamp(0.0, max);
            if (to - at).abs() > 0.01 {
                self.scroll_to(id, to);
                moved = true;
            }
        }
        moved
    }

    /// Runs the page so that control `id` answers.
    pub(crate) fn activate(&mut self, id: Id, input: Input, mut page: impl FnMut(&mut Ui)) {
        if id == 0 {
            return;
        }
        self.start(Pass::Activate(id, input));
        page(self);
        self.pass = Pass::Activate(0, Input::Click);
    }

    fn hit_at(&self, x: f32, y: f32) -> Option<&Hit> {
        self.hits.iter().rev().find(|h| h.r.contains(x, y))
    }
    fn wants(&self, id: Id) -> Wants {
        self.hits.iter().find(|h| h.id == id).map_or(Wants::default(), |h| h.wants)
    }

    /// The pointer moved. Returns what to do.
    pub(crate) fn pointer(&mut self, x: f32, y: f32) -> Todo {
        let was = std::mem::replace(&mut self.ptr, (x, y));
        if let Some((id, grab)) = self.drag_bar {
            if let Some(a) = self.areas.iter().find(|a| a.id == id) {
                let (view, content) = (a.view, a.content);
                let bar = self.bar(id, view, content);
                let room = (view.h - 8.0 - bar.h).max(1.0);
                self.scroll_to(id, (y - grab - view.y - 4.0) / room * (content - view.h));
            }
            return Todo::REPAINT;
        }
        if self.popup.is_some() {
            // The click that opened it may be over a line already: that chooses nothing.
            if was != self.ptr {
                self.point_popup();
            }
            return Todo::REPAINT;
        }
        let old = (self.hover, self.hover_asleep);
        let zone = self.areas.iter().any(|a| self.bar_zone(a.view).contains(x, y) && a.content > a.view.h);
        self.hover = if zone { 0 } else { self.hit_at(x, y).map_or(0, |h| h.id) };
        let asleep = self.asleep.iter().rev().find(|a| a.1.contains(x, y)).map_or(0, |a| a.0);
        self.hover_asleep = if zone || self.hover != 0 { 0 } else { asleep };
        let mut todo = Todo::default();
        if (self.hover, self.hover_asleep) != old {
            self.tip_on = false;
            todo.repaint = true;
            todo.tip_timer = true;
        }
        let w = self.wants(self.active);
        if self.active != 0 && w.drag {
            todo.activate = Some((self.active, Input::Drag));
        }
        let on = |x, y| self.tracks.iter().any(|r| r.contains(x, y));
        todo.repaint |= on(x, y) || on(was.0, was.1);
        // A list lights the row under the pointer, and a dragged thumb follows it.
        todo.repaint |= zone || (self.active != 0 && w.release) || self.wants(self.hover).right;
        todo
    }

    pub(crate) fn pointer_left(&mut self) -> Todo {
        self.ptr = (-1.0, -1.0);
        self.tip_on = false;
        self.hover_asleep = 0;
        if self.active == 0 {
            self.hover = 0;
        }
        Todo::REPAINT
    }

    pub(crate) fn button_down(&mut self, double: bool) -> Todo {
        self.tip_on = false;
        let (x, y) = self.ptr;
        if self.popup.is_some() {
            return self.pick_popup();
        }
        let bar = self.areas.iter().rev().find(|a| a.content > a.view.h && self.bar_zone(a.view).contains(x, y));
        if let Some(a) = bar {
            let (id, bar) = (a.id, self.bar(a.id, a.view, a.content));
            let grab = if y >= bar.y && y < bar.bottom() { y - bar.y } else { bar.h / 2.0 };
            self.drag_bar = Some((id, grab));
            return self.pointer(x, y);
        }
        self.active = self.hover;
        self.focus_visible = false;
        let mut todo = Todo::REPAINT;
        if self.hover != 0 {
            self.focus = self.hover;
            self.focus_window();
            if self.wants(self.active).drag {
                todo.activate = Some((self.active, Input::Click));
            } else if double {
                todo.activate = Some((self.active, Input::DoubleClick));
                self.active = 0;
            }
        }
        todo
    }

    pub(crate) fn button_up(&mut self) -> Todo {
        let mut todo = Todo::REPAINT;
        if self.drag_bar.take().is_some() {
            return todo;
        }
        let (id, w) = (self.active, self.wants(self.active));
        if id != 0 && w.drag {
            todo.activate = Some((id, Input::Drop));
        } else if id != 0 && !w.drag && (id == self.hover || w.release) {
            // `active` stays set while the control answers, so a slider still sees the drag; ended by `released`.
            todo.activate = Some((id, Input::Click));
        }
        todo
    }

    pub(crate) fn released(&mut self) {
        self.active = 0;
        self.drag_bar = None;
    }

    pub(crate) fn right_click(&mut self) -> Todo {
        self.popup = None;
        let id = self.hover;
        let mut todo = Todo::REPAINT;
        if self.wants(id).right {
            self.focus = id;
            todo.activate = Some((id, Input::RightClick));
        }
        todo
    }

    pub(crate) fn wheel(&mut self, units: f32) -> Todo {
        self.tip_on = false;
        if let Some(p) = &self.popup {
            let shown = self.popup_rows(p);
            let max = p.items.len().saturating_sub(shown);
            if let Some(p) = &mut self.popup {
                let to = p.first as f32 + (units / POPUP_ROW).round();
                p.first = (to.max(0.0) as usize).min(max);
                p.hot = p.hot.clamp(p.first, p.first + shown - 1);
            }
            self.point_popup();
            return Todo::REPAINT;
        }
        let (x, y) = self.ptr;
        // The innermost part under the pointer that can still move that way.
        for i in 0..self.areas.len() {
            let a = &self.areas[i];
            let (id, max) = (a.id, (a.content - a.view.h).max(0.0));
            let at = self.scroll_pos(id);
            let to = (at + units).clamp(0.0, max);
            if (a.view.contains(x, y) || self.areas.len() == 1) && to != at {
                self.scroll_to(id, to);
                return Todo::REPAINT;
            }
        }
        Todo::default()
    }

    /// A key reached the window. `edit`: it was typed in a text box.
    pub(crate) fn key(&mut self, vk: VIRTUAL_KEY, repeat: bool, edit: bool) -> Todo {
        self.tip_on = false;
        if self.popup.is_some() {
            return self.key_popup(vk);
        }
        let id = self.focus;
        let here = self.hits.iter().any(|h| h.id == id);
        // Controls with a few stops or lines leave Page Up and Page Down to the page.
        let moves = matches!(vk, VK_LEFT | VK_RIGHT | VK_UP | VK_DOWN | VK_HOME | VK_END)
            || (matches!(vk, VK_PRIOR | VK_NEXT) && self.wants(id).parts == 0);
        if here
            && !edit
            && self.wants(id).keys
            && (moves || (self.wants(id).right && matches!(vk, VK_SPACE | VK_RETURN)))
        {
            self.focus_visible = true;
            return Todo { activate: Some((id, Input::Key(vk))), ..Todo::REPAINT };
        }
        if let Some((first, n, sel)) = self.tab_bar {
            let on = (first..first + n as Id).contains(&id).then(|| (id - first) as usize);
            let to = match (vk, on) {
                (VK_TAB, _) if key_down(VK_CONTROL) => Some((sel + if key_down(VK_SHIFT) { n - 1 } else { 1 }) % n),
                (VK_LEFT, Some(at)) => Some(at.saturating_sub(1)),
                (VK_RIGHT, Some(at)) => Some((at + 1).min(n - 1)),
                _ => None,
            };
            if let Some(to) = to {
                self.show_focus(first + to as Id);
                self.focus_window();
                return Todo { activate: Some((self.focus, Input::Click)), ..Todo::REPAINT };
            }
        }
        // Up and Down scroll until the keyboard has moved the focus.
        let scrolls = !(here && self.focus_visible) && self.areas.iter().any(|a| a.content > a.view.h);
        match vk {
            VK_TAB => self.move_focus(if key_down(VK_SHIFT) { -1 } else { 1 }),
            VK_PRIOR | VK_NEXT | VK_HOME | VK_END | VK_UP | VK_DOWN if scrolls || !matches!(vk, VK_UP | VK_DOWN) => {
                let Some(i) = self
                    .areas
                    .iter()
                    .position(|a| self.focus_stack.contains(&a.id) && a.content > a.view.h)
                    .or_else(|| self.areas.iter().position(|a| a.content > a.view.h))
                else {
                    return Todo::default();
                };
                let (a, page) = (&self.areas[i], (self.areas[i].view.h - 40.0).max(40.0));
                let (id, max, at) = (a.id, a.content - a.view.h, self.scroll_pos(a.id));
                let to = match vk {
                    VK_PRIOR => at - page,
                    VK_NEXT => at + page,
                    VK_UP => at - 64.0,
                    VK_DOWN => at + 64.0,
                    VK_HOME => 0.0,
                    _ => max,
                };
                self.scroll_to(id, to.clamp(0.0, max));
                Todo::REPAINT
            }
            VK_LEFT | VK_UP => self.move_focus(-1),
            VK_RIGHT | VK_DOWN => self.move_focus(1),
            // A slider would jump to where the mouse pointer happens to be.
            VK_RETURN | VK_SPACE if here && !edit && (self.wants(id).drag || self.wants(id).release) => Todo::default(),
            VK_RETURN | VK_SPACE if here && !repeat => {
                self.focus_visible = true;
                let input = if edit { Input::Key(vk) } else { Input::Click };
                Todo { activate: Some((id, input)), ..Todo::REPAINT }
            }
            _ => Todo { unused: true, ..Todo::default() },
        }
    }

    fn move_focus(&mut self, dir: isize) -> Todo {
        let n = self.order.len() as isize;
        if n == 0 {
            return Todo::default();
        }
        let at = match self.order.iter().position(|&i| i == self.focus) {
            Some(i) => (i as isize + dir).rem_euclid(n),
            None if dir > 0 => 0,
            None => n - 1,
        };
        self.focus = self.order[at as usize];
        self.focus_visible = true;
        self.bring_focus = true;
        self.focus_window();
        Todo::REPAINT
    }

    /// Gives Windows' own focus to the text box that has ours, or back to the window.
    fn focus_window(&self) {
        match self.edits.iter().find(|e| e.id == self.focus && e.seen) {
            // One that has it keeps what is selected: a letter may just have been typed.
            Some(e) if has_focus(e.hwnd) => {}
            Some(e) => focus_edit(e.hwnd, true),
            // SAFETY: our own window.
            None => unsafe { _ = SetFocus(self.host.main_window()) },
        }
    }

    /// The window got Windows' focus: hands it on when a text box has ours.
    pub(crate) fn focus_text_box(&self) {
        if let Some(e) = self.edits.iter().find(|e| e.id == self.focus && e.seen) {
            focus_edit(e.hwnd, false);
        }
    }

    /// The id of a text box, from its window.
    pub(crate) fn edit_id(&self, hwnd: HWND) -> Option<Id> {
        self.edits.iter().find(|e| e.hwnd == hwnd).map(|e| e.id)
    }
    pub(crate) fn edit_focused(&mut self, id: Id) {
        self.focus = id;
        self.focus_visible = false;
    }
    /// The window is gone, and its text boxes with it.
    pub(crate) fn window_gone(&mut self) {
        self.edits.clear();
        self.popup = None;
        self.released();
        self.hover = 0;
        self.hover_asleep = 0;
    }
    pub(crate) fn show_tip(&mut self, on: bool) {
        self.tip_on = on && self.hover | self.hover_asleep != 0;
    }
    pub(crate) fn hot(&self) -> bool {
        self.hover != 0 || self.popup.is_some()
    }
    pub(crate) fn close_popup(&mut self) -> bool {
        self.popup.take().is_some()
    }

    // ---- tests ----

    /// What a click on `id` does: a control, or one stop of a slider or line of a drop-down list. None when it isn't
    /// on the page.
    fn hit(&self, id: Id) -> Option<&Hit> {
        self.hits.iter().find(|h| (h.id..h.id + h.wants.parts.max(1)).contains(&id))
    }
    /// A test presses a control: like a click it also takes the keyboard.
    pub(crate) fn press(&mut self, id: Id) -> Option<(Id, Input)> {
        let (to, parts) = self.hit(id).map(|h| (h.id, h.wants.parts))?;
        self.focus = to;
        Some((to, if parts > 0 { Input::Pick((id - to) as usize) } else { Input::Click }))
    }
    pub(crate) fn drawn(&self, id: Id) -> bool {
        self.hit(id).is_some()
    }
    pub fn stats(&self) -> Stats {
        self.stats
    }
    pub(crate) fn content_h(&self) -> f32 {
        self.areas.last().map_or(self.h, |a| a.content)
    }
    pub(crate) fn main_scroll(&self) -> f32 {
        self.areas.last().map_or(0.0, |a| self.scroll_pos(a.id))
    }
    pub(crate) fn tip_id(&self) -> Id {
        if self.tip_text.is_empty() { 0 } else { self.hover | self.hover_asleep }
    }

    // ---- scroll bar, list popup, tip ----

    /// Thumb on the screen.
    fn bar(&self, id: Id, view: Rect, content: f32) -> Rect {
        let track = view.h - 8.0;
        let h = (track * view.h / content).max(28.0).min(track);
        let at = self.scroll_pos(id).clamp(0.0, content - view.h) / (content - view.h).max(1.0);
        rect(view.right() - 9.0, view.y + 4.0 + (track - h) * at, 6.0, h)
    }
    fn bar_zone(&self, view: Rect) -> Rect {
        rect(view.right() - 12.0, view.y, 12.0, view.h)
    }

    fn popup_rows(&self, p: &Popup) -> usize {
        let room = (self.h - 32.0) / POPUP_ROW;
        p.items.len().min((room as usize).max(1)).min(12)
    }
    fn popup_box(&self, p: &Popup) -> Rect {
        let h = self.popup_rows(p) as f32 * POPUP_ROW + 8.0;
        let a = p.anchor;
        let y = if a.bottom() + 4.0 + h <= self.h - 4.0 { a.bottom() + 4.0 } else { a.y - 4.0 - h };
        rect(a.x, y.clamp(4.0, (self.h - h - 4.0).max(4.0)), a.w, h)
    }

    /// Lights the line under the pointer.
    fn point_popup(&mut self) {
        let Some(p) = &self.popup else { return };
        let r = self.popup_box(p);
        if r.contains(self.ptr.0, self.ptr.1) {
            let i = p.first + ((self.ptr.1 - r.y - 4.0) / POPUP_ROW).max(0.0) as usize;
            let last = p.items.len().min(p.first + self.popup_rows(p)) - 1;
            if let Some(p) = &mut self.popup {
                p.hot = i.min(last);
            }
        }
    }

    fn draw_popup(&mut self) {
        let Some(mut p) = self.popup.take() else {
            return;
        };
        let (c, rows, r) = (palette(), self.popup_rows(&p), self.popup_box(&p));
        p.first = p.first.clamp((p.hot + 1).saturating_sub(rows), p.hot);
        self.c.fill_round(r, 8.0, c.surface2);
        self.c.stroke_round(r, 8.0, c.control, 1.0);
        for (k, i) in (p.first..p.items.len()).take(rows).enumerate() {
            let b = rect(r.x + 4.0, r.y + 4.0 + k as f32 * POPUP_ROW, r.w - 8.0, POPUP_ROW);
            if i == p.hot {
                self.c.fill_round(b, 6.0, c.accent_dim);
            }
            self.c.text(&p.items[i], b.inset_xy(8.0, 0.0), Font::Body, c.text, LEFT);
        }
        if p.items.len() > rows {
            let track = r.h - 12.0;
            let h = track * rows as f32 / p.items.len() as f32;
            let y = r.y + 6.0 + track * p.first as f32 / p.items.len() as f32;
            self.c.fill_round(rect(r.right() - 6.0, y, 3.0, h), 1.5, c.text3);
        }
        self.popup = Some(p);
    }

    fn pick_popup(&mut self) -> Todo {
        let Some(p) = self.popup.take() else {
            return Todo::REPAINT;
        };
        let inside = self.popup_box(&p).contains(self.ptr.0, self.ptr.1);
        Todo { activate: inside.then_some((p.id, Input::Pick(p.hot))), ..Todo::REPAINT }
    }

    fn key_popup(&mut self, vk: VIRTUAL_KEY) -> Todo {
        let rows = self.popup.as_ref().map_or(1, |p| self.popup_rows(p));
        let Some(p) = &mut self.popup else {
            return Todo::default();
        };
        let last = p.items.len() - 1;
        match vk {
            VK_UP => p.hot = p.hot.saturating_sub(1),
            VK_DOWN => p.hot = (p.hot + 1).min(last),
            VK_PRIOR => p.hot = p.hot.saturating_sub(rows),
            VK_NEXT => p.hot = (p.hot + rows).min(last),
            VK_HOME => p.hot = 0,
            VK_END => p.hot = last,
            VK_RETURN | VK_SPACE => {
                let pick = Some((p.id, Input::Pick(p.hot)));
                self.popup = None;
                return Todo { activate: pick, ..Todo::REPAINT };
            }
            VK_ESCAPE | VK_TAB => self.popup = None,
            _ => {}
        }
        if let Some(p) = &mut self.popup {
            p.first = p.first.clamp((p.hot + 1).saturating_sub(rows), p.hot);
        }
        Todo::REPAINT
    }

    fn draw_tip(&mut self) {
        if self.tip_text.is_empty() {
            return;
        }
        let asleep = self.asleep.iter().find(|a| a.0 == self.hover_asleep && a.0 != 0).map(|a| a.1);
        let Some(at) = self.hits.iter().find(|h| h.id == self.hover).map(|h| h.r).or(asleep) else {
            return;
        };
        let text = std::mem::take(&mut self.tip_text);
        let (tw, th) = self.c.wrapped(&text, Font::Small, 296.0);
        let (w, h) = (tw + 24.0, th + 16.0);
        let x = at.x.min(self.w - 8.0 - w).max(8.0);
        // No room below: above, never over the control.
        let y = if at.bottom() + 6.0 + h <= self.h - 8.0 { at.bottom() + 6.0 } else { at.y - 6.0 - h };
        let r = rect(x, y, w, h);
        self.c.fill_round(r, 6.0, palette().surface3);
        self.c.stroke_round(r, 6.0, palette().border_hi, 1.0);
        self.text(&text, rect(x + 12.0, y + 8.0, tw + 1.0, th + 1.0), Font::Small, palette().text, WRAP);
        self.tip_text = text;
    }
}

/// What the window does after an input.
#[derive(Default)]
pub(crate) struct Todo {
    pub repaint: bool,
    pub tip_timer: bool,
    pub activate: Option<(Id, Input)>,
    /// The key means nothing here.
    pub unused: bool,
}

impl Todo {
    pub const REPAINT: Todo = Todo { repaint: true, tip_timer: false, activate: None, unused: false };
}

fn slider_track(r: Rect) -> Rect {
    rect(r.x + 10.0, r.y, r.w - 76.0, r.h)
}

pub(crate) fn key_down(vk: VIRTUAL_KEY) -> bool {
    // SAFETY: reads the keyboard state of this thread.
    unsafe { GetKeyState(vk.0 as i32) < 0 }
}

fn send(hwnd: HWND, msg: u32, wp: usize, lp: isize) {
    // SAFETY: messages to our own edit control; pointers in lp outlive the call.
    unsafe { SendMessageW(hwnd, msg, Some(WPARAM(wp)), Some(LPARAM(lp))) };
}

fn has_focus(hwnd: HWND) -> bool {
    // SAFETY: reads this thread's focus.
    unsafe { GetFocus() == hwnd }
}

fn focus_edit(hwnd: HWND, select: bool) {
    // SAFETY: our own control.
    unsafe { _ = SetFocus(Some(hwnd)) };
    if select {
        send(hwnd, EM_SETSEL, 0, -1);
    }
}

fn window_text(hwnd: HWND) -> String {
    // SAFETY: the buffer has room for the length asked for and its end mark.
    let b = unsafe {
        let mut b = vec![0u16; GetWindowTextLengthW(hwnd).max(0) as usize + 1];
        GetWindowTextW(hwnd, &mut b);
        b
    };
    from_wide(&b).replace("\r\n", "\n")
}

/// How a button looks now.
#[derive(Clone, Copy, Default)]
pub struct Look {
    pub hot: bool,
    pub down: bool,
    pub focus: bool,
    pub off: bool,
}

/// Shared by pages and dialogs.
pub fn draw_button(c: &mut dyn Canvas, r: Rect, label: &str, kind: Kind, l: Look) {
    let p = palette();
    let (fill, ink, line) = match kind {
        _ if l.off => (p.surface2, p.text3, Some(p.border)),
        Kind::Primary => (if l.hot && !l.down { p.accent_hi } else { p.accent }, p.on_accent, None),
        Kind::Danger => (if l.hot && !l.down { p.danger_dim } else { p.surface2 }, p.danger, Some(p.danger)),
        Kind::Normal => (if l.hot && !l.down { p.surface3 } else { p.surface2 }, p.text, Some(p.control)),
    };
    c.fill_round(r, 8.0, fill);
    if let Some(line) = line {
        c.stroke_round(r, 8.0, line, 1.0);
    }
    c.text(label, r, Font::Bold, ink, CENTER);
    if l.focus {
        focus_ring(c, r, 8.0, p.accent_hi);
    }
}

/// `on`: None draws a dash.
pub fn draw_check(c: &mut dyn Canvas, b: Rect, on: Option<bool>, hot: bool) {
    let p = palette();
    if on == Some(false) {
        c.fill_round(b, 4.0, if hot { p.surface3 } else { p.surface2 });
        c.stroke_round(b, 4.0, if hot { p.text2 } else { p.control }, 1.0);
        return;
    }
    c.fill_round(b, 4.0, if hot { p.accent_hi } else { p.accent });
    let at = |x: f32, y: f32| (b.x + b.w * x / 18.0, b.y + b.h * y / 18.0);
    if on.is_none() {
        c.line(at(5.0, 9.0), at(13.0, 9.0), p.on_accent, 2.0);
    } else {
        c.line(at(4.5, 9.5), at(7.5, 12.5), p.on_accent, 2.0);
        c.line(at(7.5, 12.5), at(13.5, 5.8), p.on_accent, 2.0);
    }
}
