//! Rows of a page, one under the other: a label at the left and its control at the right.

use appkit::canvas::{Canvas as _, Font, LEFT};
use appkit::geom::{Rect, rect};
use appkit::theme::Color;
use appkit::ui::{Id, Kind, Ui};

const ROW: f32 = 32.0;
const GAP: f32 = 8.0;

pub struct Form {
    pub x: f32,
    pub y: f32,
    pub w: f32,
    label_w: f32,
    top: f32,
}

impl Form {
    /// `labels`: every label of the page, so the controls line up.
    pub fn new(ui: &Ui, area: Rect, labels: &[&str]) -> Form {
        let label_w = labels.iter().map(|s| ui.c.text_width(s, Font::Body)).fold(0.0, f32::max).ceil() + 16.0;
        Form { x: area.x, y: area.y, w: area.w, label_w, top: area.y }
    }

    /// Height used so far, with a margin under it.
    pub fn height(&self) -> f32 {
        self.y - self.top + 8.0
    }

    /// A row over the whole width.
    pub fn row(&mut self, h: f32) -> Rect {
        let r = rect(self.x, self.y, self.w, h);
        self.y += h + GAP;
        r
    }

    pub fn space(&mut self, h: f32) {
        self.y += h;
    }

    /// The rows in `f` start further right.
    pub fn indented(&mut self, by: f32, f: impl FnOnce(&mut Self)) {
        (self.x, self.w, self.label_w) = (self.x + by, self.w - by, self.label_w - by);
        f(self);
        (self.x, self.w, self.label_w) = (self.x - by, self.w + by, self.label_w + by);
    }

    /// A label; returns the place of its control.
    pub fn label(&mut self, ui: &mut Ui, label: &str) -> Rect {
        let mut r = self.row(ROW);
        let left = r.take_left(self.label_w);
        let p = ui.colors();
        ui.text(label, left, Font::Body, p.text, LEFT);
        r
    }

    pub fn heading(&mut self, ui: &mut Ui, text: &str) {
        let p = ui.colors();
        let r = self.row(24.0);
        ui.text(text, r, Font::Heading, p.text, LEFT);
    }

    pub fn note(&mut self, ui: &mut Ui, text: &str) {
        let color = ui.colors().text2;
        self.colored(ui, text, color);
    }

    pub fn colored(&mut self, ui: &mut Ui, text: &str, color: Color) {
        if !text.is_empty() {
            let h = ui.paragraph(text, rect(self.x, self.y, self.w, 0.0), Font::Body, color);
            self.y += h + GAP;
        }
    }

    pub fn choice(&mut self, ui: &mut Ui, id: Id, label: &str, names: &[&str], sel: usize) -> Option<usize> {
        let r = self.label(ui, label);
        ui.segmented(id, r, names, sel)
    }

    pub fn list(&mut self, ui: &mut Ui, id: Id, label: &str, names: &[&str], sel: usize) -> Option<usize> {
        let mut r = self.label(ui, label);
        let widest = names.iter().map(|s| ui.c.text_width(s, Font::Body)).fold(0.0, f32::max);
        r.w = r.w.min((widest + 56.0).ceil());
        ui.dropdown(id, r, names, sel)
    }

    /// Whole numbers from `lo` to `hi`.
    pub fn slider(&mut self, ui: &mut Ui, id: Id, label: &str, range: (i32, i32), step: i32, v: Shown) -> Option<i32> {
        let r = self.label(ui, label);
        let to = ui.slider(id, r, (range.0 as f32, range.1 as f32), step as f32, v.0 as f32, v.1);
        to.map(|v| v.round() as i32)
    }

    pub fn check(&mut self, ui: &mut Ui, id: Id, label: &str, on: bool) -> bool {
        let w = (ui.c.text_width(label, Font::Body) + 36.0).min(self.w);
        let r = self.row(24.0);
        ui.check(id, Rect { w, ..r }, label, Some(on))
    }

    /// The header of a part that folds away; true while it is open. `news`: a dot after the title.
    pub fn section(&mut self, ui: &mut Ui, id: Id, title: &str, open: &mut bool, news: bool) -> bool {
        let r = self.row(36.0);
        *open ^= ui.click(id, r);
        let p = ui.colors();
        ui.c.fill_round(r, 8.0, if ui.hovered(id) { p.surface3 } else { p.surface });
        let (x, y) = (r.x + 18.0, r.y + 18.0);
        let points = if *open {
            [(x - 4.0, y - 2.0), (x, y + 2.0), (x + 4.0, y - 2.0)]
        } else {
            [(x - 2.0, y - 4.0), (x + 2.0, y), (x - 2.0, y + 4.0)]
        };
        ui.c.line(points[0], points[1], p.text2, 1.5);
        ui.c.line(points[1], points[2], p.text2, 1.5);
        ui.text(title, rect(r.x + 36.0, r.y, r.w - 48.0, r.h), Font::Bold, p.text, LEFT);
        if news {
            let x = r.x + 36.0 + ui.c.text_width(title, Font::Bold) + 14.0;
            ui.c.fill_circle(x, y, 4.0, p.accent);
        }
        ui.ring(id, r, 8.0);
        *open
    }

    /// Buttons as wide as their text, on as many rows as they need. Returns the pressed one.
    pub fn buttons(&mut self, ui: &mut Ui, buttons: &[Button]) -> Option<Id> {
        let (mut x, mut pressed) = (self.x, None);
        for b in buttons {
            let w = ui.button_w(b.label).min(self.w);
            if x > self.x && x + w > self.x + self.w {
                x = self.x;
                self.y += ROW + GAP;
            }
            if ui.enabled(b.on, |ui| ui.button(b.id, rect(x, self.y, w, ROW), b.label, b.kind)) {
                pressed = Some(b.id);
            }
            if !b.tip.is_empty() {
                ui.tip(b.tip);
            }
            x += w + GAP;
        }
        self.y += ROW + GAP;
        pressed
    }
}

/// A slider's value and how it reads.
pub struct Shown<'a>(pub i32, pub &'a str);

pub struct Button<'a> {
    pub id: Id,
    pub label: &'a str,
    pub tip: &'a str,
    pub kind: Kind,
    pub on: bool,
}

pub const fn button<'a>(id: Id, label: &'a str, tip: &'a str) -> Button<'a> {
    Button { id, label, tip, kind: Kind::Normal, on: true }
}
