//! Drawing in layout units. [`Canvas`] is what the controls draw on; [`Gdi`] is the standard one (GDI+ for shapes,
//! GDI for text, the least memory). An app with its own renderer implements [`Canvas`] on top of it.

use std::cell::RefCell;
use std::ptr::null_mut;

use windows::Win32::Foundation::*;
use windows::Win32::Graphics::Gdi::*;
use windows::Win32::Graphics::GdiPlus::*;

use crate::geom::{Rect, rect};
use crate::sys::{Wide, dpi_of};
use crate::theme::Color;

/// The text styles, in px at 100%: at most three per screen.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
#[repr(usize)]
pub enum Font {
    /// 12 Regular: captions and descriptions.
    Small,
    /// 14 Regular.
    Body,
    /// 14 Semibold: labels and buttons.
    Bold,
    /// 16 Semibold: card headings.
    Heading,
    /// 20 Semibold: page titles.
    Title,
    /// 28 Semibold: one large number or status.
    Big,
}

const FONTS: [(f32, i32); 6] = [(12.0, 400), (14.0, 400), (14.0, 600), (16.0, 600), (20.0, 600), (28.0, 600)];

#[derive(Clone, Copy, Debug, Default, PartialEq, Eq)]
pub enum Align {
    #[default]
    Left,
    Center,
    Right,
}

/// How text sits in its box. Default: one line, left, centered from top to bottom, "..." when too long.
#[derive(Clone, Copy, Debug, Default)]
pub struct Style {
    pub align: Align,
    pub wrap: bool,
    pub top: bool,
}

pub const LEFT: Style = Style { align: Align::Left, wrap: false, top: false };
pub const CENTER: Style = Style { align: Align::Center, ..LEFT };
pub const RIGHT: Style = Style { align: Align::Right, ..LEFT };
/// Several lines from the top of the box.
pub const WRAP: Style = Style { wrap: true, top: true, ..LEFT };

/// A shape made of lines and curves, in its own units. Read from the path text of an SVG file.
#[derive(Clone, Debug, Default)]
pub struct Path(pub Vec<Seg>);

#[derive(Clone, Copy, Debug, PartialEq)]
pub enum Seg {
    Move(f32, f32),
    Line(f32, f32),
    Curve([f32; 6]),
    Close,
}

impl Path {
    /// Understands absolute M, L, C and Z. Stops at the first thing it can't read.
    pub fn parse(d: &str) -> Path {
        let mut out = Vec::new();
        let mut words = d.split([' ', ',', '\n']).filter(|w| !w.is_empty());
        while let Some(cmd) = words.next() {
            let n = match cmd {
                "M" | "L" => 2,
                "C" => 6,
                "Z" => 0,
                _ => break,
            };
            let mut v = [0.0f32; 6];
            for slot in v.iter_mut().take(n) {
                let Some(x) = words.next().and_then(|w| w.parse().ok()) else {
                    return Path(out);
                };
                *slot = x;
            }
            out.push(match cmd {
                "M" => Seg::Move(v[0], v[1]),
                "L" => Seg::Line(v[0], v[1]),
                "C" => Seg::Curve(v),
                _ => Seg::Close,
            });
        }
        Path(out)
    }
}

/// Where a path lands: `x + px * scale`.
#[derive(Clone, Copy, Debug)]
pub struct Place {
    pub x: f32,
    pub y: f32,
    pub scale: f32,
}

/// A picture: 32-bit pixels, blue green red alpha, not multiplied by alpha, top row first.
pub struct Image {
    pub w: u32,
    pub h: u32,
    pub pixels: Vec<u8>,
}

/// A picture that is drawn often and fast: pixel for pixel, without scaling. Make it once at the size it has on the
/// screen (units times [`Canvas::scale`]) and again when the scale changes.
pub struct Picture {
    dc: HDC,
    bmp: HBITMAP,
    size: (i32, i32),
}

impl Picture {
    /// `pixels`: blue green red alpha, colors already multiplied by alpha, top row first. None when the length is
    /// wrong or memory is short.
    pub fn new(w: u32, h: u32, pixels: &[u8]) -> Option<Picture> {
        if w == 0 || h == 0 || w > 16384 || h > 16384 || pixels.len() != (w * h * 4) as usize {
            return None;
        }
        let info = BITMAPINFO {
            bmiHeader: BITMAPINFOHEADER {
                biSize: size_of::<BITMAPINFOHEADER>() as u32,
                biWidth: w as i32,
                biHeight: -(h as i32),
                biPlanes: 1,
                biBitCount: 32,
                ..Default::default()
            },
            ..Default::default()
        };
        // SAFETY: Windows gives a buffer of w * h * 4 bytes, the length checked above; the picture owns bitmap and DC.
        unsafe {
            let mut bits = null_mut();
            let bmp = CreateDIBSection(None, &info, DIB_RGB_COLORS, &mut bits, None, 0).ok()?;
            std::ptr::copy_nonoverlapping(pixels.as_ptr(), bits.cast(), pixels.len());
            let dc = CreateCompatibleDC(None);
            SelectObject(dc, bmp.into());
            Some(Picture { dc, bmp, size: (w as i32, h as i32) })
        }
    }
}

impl Drop for Picture {
    fn drop(&mut self) {
        // SAFETY: made in new; the DC goes first, so the bitmap is in use nowhere.
        unsafe {
            _ = DeleteDC(self.dc);
            _ = DeleteObject(self.bmp.into());
        }
    }
}

pub trait Canvas {
    /// Physical pixels per layout unit.
    fn scale(&self) -> f32;
    /// Everything drawn next moves up by `dy` units.
    fn set_offset(&mut self, dy: f32);
    /// Draws only inside `r` (in units on the screen, not moved by the offset) until [`Canvas::unclip`].
    fn clip(&mut self, r: Rect);
    fn unclip(&mut self);

    fn fill_rect(&mut self, r: Rect, c: Color);
    fn fill_round(&mut self, r: Rect, radius: f32, c: Color);
    /// The line lies inside the box.
    fn stroke_round(&mut self, r: Rect, radius: f32, c: Color, width: f32);
    fn fill_circle(&mut self, x: f32, y: f32, radius: f32, c: Color);
    fn stroke_circle(&mut self, x: f32, y: f32, radius: f32, c: Color, width: f32);
    fn line(&mut self, from: (f32, f32), to: (f32, f32), c: Color, width: f32);
    fn fill_path(&mut self, p: &Path, at: Place, c: Color);
    /// `width` in units on the screen, whatever the path's scale.
    fn stroke_path(&mut self, p: &Path, at: Place, c: Color, width: f32);
    fn image(&mut self, img: &Image, r: Rect);

    /// Returns false when the text was cut off.
    fn text(&mut self, s: &str, r: Rect, font: Font, c: Color, style: Style) -> bool;
    fn text_width(&self, s: &str, font: Font) -> f32;
    /// Width and height of wrapped text.
    fn wrapped(&self, s: &str, font: Font, width: f32) -> (f32, f32);
    /// The font as a GDI object, for native edit boxes.
    fn hfont(&self, font: Font) -> HFONT;
}

// ---- GDI ----

/// Picks the face for a weight: Segoe UI Variable Text on Windows 11, else Segoe UI. GDI lists a variable font's
/// named weights as faces of their own, so Semibold asks for that face at normal weight; the base face would
/// give Bold.
pub fn pick_face(weight: i32, variable: bool, variable_semibold: bool) -> (&'static str, i32) {
    match (variable, variable_semibold) {
        (false, _) => ("Segoe UI", weight),
        (true, true) if weight == 600 => ("Segoe UI Variable Text Semibold", 400),
        _ => ("Segoe UI Variable Text", weight),
    }
}

fn make_font(px: i32, weight: i32, face: &str) -> HFONT {
    let face = Wide::new(face);
    // SAFETY: only numbers and a text that outlives the call.
    unsafe {
        CreateFontW(
            -px,
            0,
            0,
            0,
            weight,
            0,
            0,
            0,
            DEFAULT_CHARSET,
            OUT_DEFAULT_PRECIS,
            CLIP_DEFAULT_PRECIS,
            CLEARTYPE_QUALITY,
            0,
            face.p(),
        )
    }
}

/// (Segoe UI Variable Text, its Semibold): whether Windows has them.
fn installed_faces() -> (bool, bool) {
    static FOUND: std::sync::OnceLock<(bool, bool)> = std::sync::OnceLock::new();
    let has = |face: &str| {
        let f = make_font(14, 400, face);
        let mut got = [0u16; 64];
        // SAFETY: a memory DC and font made and deleted here.
        unsafe {
            let dc = CreateCompatibleDC(None);
            let old = SelectObject(dc, f.into());
            GetTextFaceW(dc, Some(&mut got));
            SelectObject(dc, old);
            _ = DeleteObject(f.into());
            _ = DeleteDC(dc);
        }
        crate::sys::from_wide(&got).eq_ignore_ascii_case(face)
    };
    *FOUND.get_or_init(|| {
        let v = has("Segoe UI Variable Text");
        (v, v && has("Segoe UI Variable Text Semibold"))
    })
}

fn start_gdiplus() {
    static ONCE: std::sync::Once = std::sync::Once::new();
    ONCE.call_once(|| {
        let input = GdiplusStartupInput { GdiplusVersion: 1, ..Default::default() };
        let mut token = 0;
        // SAFETY: runs once for the life of the program.
        unsafe { GdiplusStartup(&mut token, &input, null_mut()) };
    });
}

/// Draws into a bitmap in memory, which [`Gdi::show`] copies to the window: no flicker, and the window can be
/// repainted at any time without asking the app.
pub struct Gdi {
    dc: HDC,
    bmp: HBITMAP,
    size: (i32, i32),
    /// The bitmap was made for this frame.
    fresh: bool,
    g: *mut GpGraphics,
    scale: f32,
    offset: f32,
    /// The part of the window being drawn, in pixels. None: all of it.
    part: Option<RECT>,
    /// Made on first use: an app that never shows a title doesn't pay for its font.
    fonts: [std::cell::Cell<HFONT>; FONTS.len()],
    wide: RefCell<Vec<u16>>,
}

impl Gdi {
    pub fn new() -> Gdi {
        start_gdiplus();
        // SAFETY: a memory DC, deleted in drop.
        let dc = unsafe { CreateCompatibleDC(None) };
        // SAFETY: sets a mode on our own DC.
        unsafe { SetBkMode(dc, TRANSPARENT) };
        Gdi {
            dc,
            bmp: HBITMAP::default(),
            size: (0, 0),
            fresh: true,
            g: null_mut(),
            scale: 1.0,
            offset: 0.0,
            part: None,
            fonts: Default::default(),
            wide: RefCell::default(),
        }
    }

    pub fn set_scale(&mut self, s: f32) {
        let s = s.clamp(0.25, 16.0);
        if s != self.scale {
            self.scale = s;
            self.drop_fonts();
        }
    }

    /// For drawing with GDI yourself; call [`Gdi::flush`] first.
    pub fn dc(&self) -> HDC {
        self.dc
    }

    /// Finishes the shapes drawn so far, so that what GDI draws next lands on top of them.
    pub fn flush(&self) {
        if !self.g.is_null() {
            // SAFETY: g is alive between begin and end.
            unsafe { GdipFlush(self.g, FlushIntentionSync) };
        }
    }

    /// Draws a [`Picture`] with its top left corner at (x, y) in units, on whole pixels.
    pub fn picture(&mut self, p: &Picture, x: f32, y: f32) {
        if self.g.is_null() {
            return;
        }
        self.flush();
        let at = self.pixels(rect(x, y, 0.0, 0.0));
        let (w, h) = p.size;
        let blend = BLENDFUNCTION { SourceConstantAlpha: 255, AlphaFormat: AC_SRC_ALPHA as u8, ..Default::default() };
        // SAFETY: both DCs are alive and hold bitmaps; GDI clips what lies outside.
        unsafe { _ = GdiAlphaBlend(self.dc, at.left, at.top, w, h, p.dc, 0, 0, w, h, blend) };
    }

    /// For drawing with GDI or GDI+ calls of your own: waits until the shapes so far are in the bitmap, then hands
    /// out both. The clip, the scale and the offset of the page are set on the second. Null outside a frame.
    pub fn raw(&mut self) -> (HDC, *mut GpGraphics) {
        // SAFETY: g is null or alive.
        unsafe { GdipFlush(self.g, FlushIntentionSync) };
        (self.dc, self.g)
    }

    /// Draws only this part of the window from now on; the rest of the bitmap stays as it was in the last frame.
    /// Not when the size just changed: then there is no last frame.
    pub(crate) fn only(&mut self, part: RECT) {
        let whole = part.left <= 0 && part.top <= 0 && part.right >= self.size.0 && part.bottom >= self.size.1;
        if !whole && !self.fresh {
            self.part = Some(part);
            self.unclip();
        }
    }

    /// Starts a frame of this size in pixels. `like` is the window's DC.
    pub fn begin(&mut self, like: HDC, w: i32, h: i32) {
        self.end();
        self.fresh = (w, h) != self.size || self.bmp.is_invalid();
        self.part = None;
        // SAFETY: the old bitmap is out of the DC (replaced by the new one) before it is deleted.
        unsafe {
            SelectClipRgn(self.dc, None);
            if self.fresh {
                let bmp = CreateCompatibleBitmap(like, w.max(1), h.max(1));
                SelectObject(self.dc, bmp.into());
                if !self.bmp.is_invalid() {
                    _ = DeleteObject(self.bmp.into());
                }
                self.bmp = bmp;
                self.size = (w, h);
            }
            GdipCreateFromHDC(self.dc, &mut self.g);
            GdipSetSmoothingMode(self.g, SmoothingModeAntiAlias);
            GdipSetPixelOffsetMode(self.g, PixelOffsetModeHalf);
            GdipSetInterpolationMode(self.g, InterpolationModeHighQualityBicubic);
        }
        self.offset = 0.0;
        self.transform();
    }

    pub fn end(&mut self) {
        if !self.g.is_null() {
            // SAFETY: made in begin, deleted once.
            unsafe { GdipDeleteGraphics(self.g) };
            self.g = null_mut();
        }
    }

    /// Copies the last frame to a window. Works while the app is busy.
    pub fn show(dc: HDC, from: HDC, w: i32, h: i32) {
        // SAFETY: both DCs are alive; GDI clips what lies outside.
        unsafe { _ = BitBlt(dc, 0, 0, w, h, Some(from), 0, 0, SRCCOPY) };
    }

    fn transform(&mut self) {
        // SAFETY: g is null or alive; GDI+ answers with an error for null.
        unsafe {
            GdipResetWorldTransform(self.g);
            GdipScaleWorldTransform(self.g, self.scale, self.scale, MatrixOrderPrepend);
            GdipTranslateWorldTransform(self.g, 0.0, -self.offset, MatrixOrderPrepend);
        }
    }

    fn drop_fonts(&mut self) {
        for f in &self.fonts {
            let f = f.take();
            if !f.is_invalid() {
                // SAFETY: made by hfont, never left selected in a DC.
                unsafe { _ = DeleteObject(f.into()) };
            }
        }
    }

    fn clip_pixels(&mut self, p: RECT) {
        let s = self.scale;
        let (x, y) = (p.left as f32 / s, p.top as f32 / s + self.offset);
        let (w, h) = ((p.right - p.left) as f32 / s, (p.bottom - p.top) as f32 / s);
        // SAFETY: g and dc are ours. GDI+ takes the clip in world units, so it gets the box with the offset added.
        unsafe {
            GdipFlush(self.g, FlushIntentionSync);
            GdipSetClipRect(self.g, x, y, w, h, CombineModeReplace);
            SelectClipRgn(self.dc, None);
            IntersectClipRect(self.dc, p.left, p.top, p.right, p.bottom);
        }
    }

    fn pixels(&self, r: Rect) -> RECT {
        let p = |v: f32| (v * self.scale).round() as i32;
        RECT { left: p(r.x), top: p(r.y - self.offset), right: p(r.right()), bottom: p(r.bottom() - self.offset) }
    }

    /// Outside [`Gdi::begin`] and [`Gdi::end`] nothing is drawn: the app's layout code also runs to find what was
    /// clicked.
    fn with_brush(&self, c: Color, f: impl FnOnce(*mut GpBrush)) {
        if self.g.is_null() {
            return;
        }
        let mut b: *mut GpSolidFill = null_mut();
        // SAFETY: the brush lives until f returns.
        unsafe { GdipCreateSolidFill(c.0, &mut b) };
        f(b.cast());
        // SAFETY: made above, deleted once.
        unsafe { GdipDeleteBrush(b.cast()) };
    }

    fn with_pen(&self, c: Color, width: f32, f: impl FnOnce(*mut GpPen)) {
        if self.g.is_null() {
            return;
        }
        let mut p: *mut GpPen = null_mut();
        // SAFETY: the pen lives until f returns.
        unsafe {
            GdipCreatePen1(c.0, width, UnitWorld, &mut p);
            GdipSetPenLineJoin(p, LineJoinRound);
            GdipSetPenStartCap(p, LineCapRound);
            GdipSetPenEndCap(p, LineCapRound);
        }
        f(p);
        // SAFETY: made above, deleted once.
        unsafe { GdipDeletePen(p) };
    }

    fn with_round(r: Rect, radius: f32, f: impl FnOnce(*mut GpPath)) {
        let mut p: *mut GpPath = null_mut();
        let radius = radius.min(r.w / 2.0).min(r.h / 2.0);
        // SAFETY: the path lives until f returns.
        unsafe {
            GdipCreatePath(FillModeWinding, &mut p);
            if radius <= 0.5 {
                GdipAddPathRectangle(p, r.x, r.y, r.w, r.h);
            } else {
                let d = radius * 2.0;
                GdipAddPathArc(p, r.x, r.y, d, d, 180.0, 90.0);
                GdipAddPathArc(p, r.right() - d, r.y, d, d, 270.0, 90.0);
                GdipAddPathArc(p, r.right() - d, r.bottom() - d, d, d, 0.0, 90.0);
                GdipAddPathArc(p, r.x, r.bottom() - d, d, d, 90.0, 90.0);
                GdipClosePathFigure(p);
            }
        }
        f(p);
        // SAFETY: made above, deleted once.
        unsafe { GdipDeletePath(p) };
    }

    fn with_path(path: &Path, at: Place, f: impl FnOnce(*mut GpPath)) {
        let t = |x: f32, y: f32| (at.x + x * at.scale, at.y + y * at.scale);
        let mut p: *mut GpPath = null_mut();
        // SAFETY: the path lives until f returns.
        unsafe { GdipCreatePath(FillModeWinding, &mut p) };
        let (mut here, mut start) = ((0.0, 0.0), (0.0, 0.0));
        for s in &path.0 {
            // SAFETY: only numbers go in.
            unsafe {
                match *s {
                    Seg::Move(x, y) => {
                        GdipStartPathFigure(p);
                        here = t(x, y);
                        start = here;
                    }
                    Seg::Line(x, y) => {
                        let to = t(x, y);
                        GdipAddPathLine(p, here.0, here.1, to.0, to.1);
                        here = to;
                    }
                    Seg::Curve([a, b, c, d, x, y]) => {
                        let (p1, p2, to) = (t(a, b), t(c, d), t(x, y));
                        GdipAddPathBezier(p, here.0, here.1, p1.0, p1.1, p2.0, p2.1, to.0, to.1);
                        here = to;
                    }
                    Seg::Close => {
                        GdipClosePathFigure(p);
                        here = start;
                    }
                }
            }
        }
        f(p);
        // SAFETY: made above, deleted once.
        unsafe { GdipDeletePath(p) };
    }

    /// Runs `f` with the text as UTF-16 (one spare unit at the end) and the font selected.
    fn with_text<T>(&self, s: &str, font: Font, f: impl FnOnce(&mut [u16]) -> T) -> T {
        let mut wide = self.wide.borrow_mut();
        wide.clear();
        wide.extend(s.encode_utf16());
        // SAFETY: the font is taken out of the DC again before anyone can delete it.
        let old = unsafe { SelectObject(self.dc, self.hfont(font).into()) };
        let r = f(&mut wide);
        // SAFETY: puts back what was there.
        unsafe { SelectObject(self.dc, old) };
        r
    }

    /// The room wrapped text takes, and how to break it. A long path or address that is wider than a line breaks at a
    /// letter. A shorter word doesn't: that is a layout that needs more room, and `text` says so.
    fn lines(&self, w: &mut [u16], r: RECT) -> (RECT, DRAW_TEXT_FORMAT) {
        let long = w.split(|&c| c <= 32).any(|word| word.len() > 24);
        let mut measure = |how| {
            let mut m = r;
            // SAFETY: DT_CALCRECT only changes m.
            unsafe { DrawTextW(self.dc, w, &mut m, DT_NOPREFIX | how | DT_CALCRECT) };
            (m, how)
        };
        let m = measure(DT_WORDBREAK);
        if long && m.0.right > r.right { measure(DT_WORDBREAK | DT_EDITCONTROL) } else { m }
    }

    fn extent(&self, w: &[u16]) -> i32 {
        let mut sz = SIZE::default();
        // SAFETY: measures a slice with its length.
        unsafe { _ = GetTextExtentPoint32W(self.dc, w, &mut sz) };
        sz.cx
    }
}

impl Default for Gdi {
    fn default() -> Self {
        Self::new()
    }
}

impl Drop for Gdi {
    fn drop(&mut self) {
        self.end();
        self.drop_fonts();
        // SAFETY: the DC goes first, so the bitmap is no longer selected anywhere.
        unsafe {
            _ = DeleteDC(self.dc);
            if !self.bmp.is_invalid() {
                _ = DeleteObject(self.bmp.into());
            }
        }
    }
}

impl Canvas for Gdi {
    fn scale(&self) -> f32 {
        self.scale
    }

    fn set_offset(&mut self, dy: f32) {
        self.offset = dy;
        self.transform();
    }

    fn clip(&mut self, r: Rect) {
        let saved = self.offset;
        self.offset = 0.0;
        let mut p = self.pixels(r);
        self.offset = saved;
        if let Some(o) = self.part {
            p.left = p.left.max(o.left);
            p.top = p.top.max(o.top);
            p.right = p.right.min(o.right).max(p.left);
            p.bottom = p.bottom.min(o.bottom).max(p.top);
        }
        self.clip_pixels(p);
    }

    fn unclip(&mut self) {
        if let Some(p) = self.part {
            return self.clip_pixels(p);
        }
        // SAFETY: g and dc are ours.
        unsafe {
            GdipFlush(self.g, FlushIntentionSync);
            GdipResetClip(self.g);
            SelectClipRgn(self.dc, None);
        }
    }

    fn fill_rect(&mut self, r: Rect, c: Color) {
        // SAFETY: g is ours, the brush lives inside the closure.
        self.with_brush(c, |b| unsafe { _ = GdipFillRectangle(self.g, b, r.x, r.y, r.w, r.h) });
    }

    fn fill_round(&mut self, r: Rect, radius: f32, c: Color) {
        // SAFETY: g is ours, brush and path live inside the closures.
        self.with_brush(c, |b| Self::with_round(r, radius, |p| unsafe { _ = GdipFillPath(self.g, b, p) }));
    }

    fn stroke_round(&mut self, r: Rect, radius: f32, c: Color, width: f32) {
        let r = r.inset(width / 2.0);
        let radius = radius - width / 2.0;
        // SAFETY: g is ours, pen and path live inside the closures.
        self.with_pen(c, width, |pen| Self::with_round(r, radius, |p| unsafe { _ = GdipDrawPath(self.g, pen, p) }));
    }

    fn fill_circle(&mut self, x: f32, y: f32, radius: f32, c: Color) {
        let d = radius * 2.0;
        // SAFETY: g is ours, the brush lives inside the closure.
        self.with_brush(c, |b| unsafe { _ = GdipFillEllipse(self.g, b, x - radius, y - radius, d, d) });
    }

    fn stroke_circle(&mut self, x: f32, y: f32, radius: f32, c: Color, width: f32) {
        let d = radius * 2.0;
        // SAFETY: g is ours, the pen lives inside the closure.
        self.with_pen(c, width, |p| unsafe { _ = GdipDrawEllipse(self.g, p, x - radius, y - radius, d, d) });
    }

    fn line(&mut self, from: (f32, f32), to: (f32, f32), c: Color, width: f32) {
        // SAFETY: g is ours, the pen lives inside the closure.
        self.with_pen(c, width, |p| unsafe { _ = GdipDrawLine(self.g, p, from.0, from.1, to.0, to.1) });
    }

    fn fill_path(&mut self, path: &Path, at: Place, c: Color) {
        // SAFETY: g is ours, brush and path live inside the closures.
        self.with_brush(c, |b| Self::with_path(path, at, |p| unsafe { _ = GdipFillPath(self.g, b, p) }));
    }

    fn stroke_path(&mut self, path: &Path, at: Place, c: Color, width: f32) {
        // SAFETY: g is ours, pen and path live inside the closures.
        self.with_pen(c, width, |pen| Self::with_path(path, at, |p| unsafe { _ = GdipDrawPath(self.g, pen, p) }));
    }

    fn image(&mut self, img: &Image, r: Rect) {
        const ARGB_32: i32 = 0x0026_200A;
        if self.g.is_null() || img.w == 0 || img.h == 0 || img.pixels.len() < img.w as usize * img.h as usize * 4 {
            return;
        }
        let mut b: *mut GpBitmap = null_mut();
        // SAFETY: GDI+ reads the pixels only while the bitmap exists, and img outlives this call.
        unsafe {
            let stride = img.w as i32 * 4;
            GdipCreateBitmapFromScan0(img.w as i32, img.h as i32, stride, ARGB_32, Some(img.pixels.as_ptr()), &mut b);
            GdipDrawImageRect(self.g, b.cast(), r.x, r.y, r.w, r.h);
            GdipDisposeImage(b.cast());
        }
    }

    fn text(&mut self, s: &str, r: Rect, font: Font, c: Color, style: Style) -> bool {
        if s.is_empty() || self.g.is_null() {
            return true;
        }
        let mut b = self.pixels(r);
        let mut f = DT_NOPREFIX
            | match style.align {
                Align::Left => DT_LEFT,
                Align::Center => DT_CENTER,
                Align::Right => DT_RIGHT,
            };
        // SAFETY: finishes GDI+ shapes before GDI draws on the same bitmap.
        unsafe {
            GdipFlush(self.g, FlushIntentionSync);
            SetTextColor(self.dc, c.cref());
        }
        self.with_text(s, font, |w| {
            if !style.wrap {
                f |= DT_SINGLELINE | DT_END_ELLIPSIS | if style.top { DT_TOP } else { DT_VCENTER };
                let fits = self.extent(w) <= b.right - b.left + 1;
                // SAFETY: without DT_MODIFYSTRING the text is only read.
                unsafe { DrawTextW(self.dc, w, &mut b, f) };
                return fits;
            }
            let (m, breaks) = self.lines(w, b);
            f |= breaks;
            let fits = m.bottom - m.top <= b.bottom - b.top + 1 && m.right - m.left <= b.right - b.left + 1;
            if !style.top {
                b.top += ((b.bottom - b.top) - (m.bottom - m.top)).max(0) / 2;
            }
            if fits {
                // With DT_EDITCONTROL a last line that misses one pixel isn't drawn at all.
                b.bottom = b.bottom.max(b.top + m.bottom - m.top);
            }
            // SAFETY: as above.
            unsafe { DrawTextW(self.dc, w, &mut b, f) };
            fits
        })
    }

    fn text_width(&self, s: &str, font: Font) -> f32 {
        self.with_text(s, font, |w| self.extent(w) as f32 / self.scale)
    }

    fn wrapped(&self, s: &str, font: Font, width: f32) -> (f32, f32) {
        if s.is_empty() {
            return (0.0, 0.0);
        }
        self.with_text(s, font, |w| {
            let m = self.lines(w, RECT { right: (width * self.scale) as i32, ..Default::default() }).0;
            (m.right as f32 / self.scale, m.bottom as f32 / self.scale)
        })
    }

    fn hfont(&self, font: Font) -> HFONT {
        let slot = &self.fonts[font as usize];
        if slot.get().is_invalid() {
            let (size, weight) = FONTS[font as usize];
            // Captions stay readable at the smallest text size: never below 10 px at Windows' own scale.
            let floor = 10.0 * dpi_of(HWND::default()) as f32 / 96.0;
            let px = (size * self.scale).max(floor);
            let (v, vs) = installed_faces();
            let (face, weight) = pick_face(weight, v, vs);
            slot.set(make_font(px.round() as i32, weight, face));
        }
        slot.get()
    }
}

/// The focus outline every control shares: 2 px, 2 px away from the control.
pub fn focus_ring(c: &mut dyn Canvas, r: Rect, radius: f32, color: Color) {
    c.stroke_round(rect(r.x - 4.0, r.y - 4.0, r.w + 8.0, r.h + 8.0), radius + 4.0, color, 2.0);
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::theme::rgb;

    #[test]
    fn pictures() {
        assert!(Picture::new(2, 2, &[0; 15]).is_none());
        assert!(Picture::new(0, 2, &[]).is_none());
        assert!(Picture::new(70_000, 70_000, &[]).is_none());
        // Left pixel solid red, right pixel half clear blue, on white.
        let p = Picture::new(2, 1, &[0, 0, 255, 255, 128, 0, 0, 128]).unwrap();
        let mut c = Gdi::new();
        c.set_scale(2.0);
        // SAFETY: the screen's DC, given back below.
        let screen = unsafe { GetDC(None) };
        c.begin(screen, 8, 8);
        c.fill_rect(rect(0.0, 0.0, 8.0, 8.0), rgb(0xFFFFFF));
        c.picture(&p, 1.0, 1.0);
        // SAFETY: reads pixels of our own bitmap.
        let at = |x, y| unsafe { GetPixel(c.dc(), x, y) }.0;
        assert_eq!((at(1, 2), at(2, 2), at(4, 2), at(2, 3)), (0xFFFFFF, 0x0000FF, 0xFFFFFF, 0xFFFFFF));
        let half = at(3, 2);
        assert!((half >> 16) >= 0xFE && (126..=129).contains(&(half & 0xFF)), "{half:x}");
        c.end();
        // SAFETY: from GetDC above.
        unsafe { ReleaseDC(None, screen) };
    }

    #[test]
    fn faces() {
        assert_eq!(pick_face(600, true, true), ("Segoe UI Variable Text Semibold", 400));
        assert_eq!(pick_face(600, true, false), ("Segoe UI Variable Text", 600));
        assert_eq!(pick_face(400, true, true), ("Segoe UI Variable Text", 400));
        assert_eq!(pick_face(600, false, false), ("Segoe UI", 600));
    }

    #[test]
    fn paths() {
        let p = Path::parse("M 1 2 L 3 4 C 1 2 3 4 5 6 Z");
        assert_eq!(
            p.0,
            [Seg::Move(1.0, 2.0), Seg::Line(3.0, 4.0), Seg::Curve([1.0, 2.0, 3.0, 4.0, 5.0, 6.0]), Seg::Close]
        );
        assert_eq!(Path::parse("M 1 2 L 3").0.len(), 1);
        assert_eq!(Path::parse("M 1 2 Q 3 4").0.len(), 1);
    }

    #[test]
    fn draws_and_measures() {
        let mut g = Gdi::new();
        g.set_scale(2.0);
        // SAFETY: the screen's DC, only used as a model for the bitmap.
        let screen = unsafe { GetDC(None) };
        g.begin(screen, 200, 100);
        g.fill_rect(rect(0.0, 0.0, 100.0, 50.0), crate::theme::rgb(0x102030));
        g.fill_round(rect(10.0, 10.0, 30.0, 30.0), 4.0, crate::theme::rgb(0xFF0000));
        assert!(g.text("ok", rect(0.0, 0.0, 100.0, 20.0), Font::Body, crate::theme::rgb(0xFFFFFF), LEFT));
        assert!(!g.text(
            "far too long for this",
            rect(0.0, 0.0, 20.0, 20.0),
            Font::Body,
            crate::theme::rgb(0xFFFFFF),
            LEFT
        ));
        g.end();
        // SAFETY: reads two pixels of our own bitmap.
        let (a, b) = unsafe { (GetPixel(g.dc(), 190, 90), GetPixel(g.dc(), 50, 60)) };
        assert_eq!((a.0, b.0), (0x302010, 0x0000FF));
        // A long path breaks, a normal word that is too wide is reported.
        g.begin(screen, 200, 100);
        let mut wraps = |t: &str| {
            let (tw, th) = g.wrapped(t, Font::Small, 90.0);
            (tw <= 90.0, th, g.text(t, rect(0.0, 0.0, 90.0, th), Font::Small, crate::theme::rgb(0xFFFFFF), WRAP))
        };
        let path = wraps(r"See C:\Users\name\AppData\Local\Game\Saved\Config\Engine.ini");
        assert!(path.0 && path.1 > 30.0 && path.2, "{path:?}");
        assert!(!wraps("Uncopyrightableness").2);
        g.end();
        // Only a part: the rest keeps the last frame, inside and outside a clip of the page.
        g.begin(screen, 200, 100);
        g.only(RECT { left: 180, top: 80, right: 200, bottom: 100 });
        g.fill_rect(rect(0.0, 0.0, 100.0, 50.0), crate::theme::rgb(0xFFFFFF));
        g.clip(rect(0.0, 0.0, 50.0, 50.0));
        g.fill_rect(rect(0.0, 0.0, 100.0, 50.0), crate::theme::rgb(0xFFFF00));
        g.unclip();
        g.end();
        // SAFETY: as above.
        let (a, b) = unsafe { (GetPixel(g.dc(), 190, 90), GetPixel(g.dc(), 50, 60)) };
        assert_eq!((a.0, b.0), (0xFFFFFF, 0x0000FF));
        g.begin(screen, 200, 100);
        let one = g.wrapped("word", Font::Body, 500.0).1;
        assert!(g.wrapped("word word word", Font::Body, 40.0).1 > one * 2.0);
        // SAFETY: gives the screen's DC back.
        unsafe { ReleaseDC(None, screen) };
    }
}
