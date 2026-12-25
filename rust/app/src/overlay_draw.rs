//! Draws the overlay's layout into a picture with per-pixel opacity: only the background is see-through.
//!
//! Text and graph are drawn twice, in color and in white, both on black. The white one's brightness is how much each
//! pixel is covered, so edges blend cleanly over anything.

use crate::overlay_layout::{Draw, Look, shown_color};
use crate::overlay_rows::{LABEL, WARNING};
use appkit::sys::Wide;
use flatline_core::frames::Frame;
use flatline_core::osd::{GraphSample, STUTTER_RATIO, max_per_column};
use std::ffi::c_void;
use std::ptr::null_mut;
use std::rc::Rc;
use windows::Win32::Foundation::{COLORREF, RECT, SIZE};
use windows::Win32::Graphics::Gdi::*;

pub fn mul_div(a: i32, b: i32, c: i32) -> i32 {
    ((i64::from(a) * i64::from(b) + i64::from(c / 2)) / i64::from(c)) as i32
}

fn colorref(rgb: u32) -> COLORREF {
    COLORREF(rgb.swap_bytes() >> 8)
}

/// A drawing surface of its own, to measure text and to draw on pictures.
pub struct Dc(HDC);

impl Dc {
    pub fn new() -> Self {
        // SAFETY: a DC like the screen's; it needs nothing.
        Self(unsafe { CreateCompatibleDC(None) })
    }
}

impl Drop for Dc {
    fn drop(&mut self) {
        // SAFETY: made in `new`, ended only here.
        unsafe { _ = DeleteDC(self.0) }
    }
}

/// A font, bitmap or region.
struct Tool(HGDIOBJ);

impl Drop for Tool {
    fn drop(&mut self) {
        // SAFETY: made by us, deleted only here. `Selected` has taken it out of the DC again.
        unsafe { _ = DeleteObject(self.0) }
    }
}

/// Puts a tool into a DC, and the one before it back at the end.
struct Selected(HDC, HGDIOBJ);

impl Selected {
    fn new(dc: &Dc, tool: &Tool) -> Self {
        // SAFETY: both exist.
        Self(dc.0, unsafe { SelectObject(dc.0, tool.0) })
    }
}

impl Drop for Selected {
    fn drop(&mut self) {
        // SAFETY: puts back what was there.
        unsafe { SelectObject(self.0, self.1) };
    }
}

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum Face {
    Value,
    /// Labels, units and separators.
    Label,
    Small,
    /// Group titles, letter-spaced.
    Title,
    /// FPS over two rows, in two columns.
    Big,
    /// FPS in one column.
    Large,
    /// Letter-spaced.
    TileLabel,
    /// FPS over two tiles.
    Hero,
}

struct Font {
    tool: Tool,
    height: i32,
    ascent: i32,
}

impl Font {
    /// Antialiased, not ClearType: that needs a background that isn't see-through.
    fn new(dc: &Dc, px: i32, weight: FONT_WEIGHT) -> Self {
        let name = Wide::new("Segoe UI");
        let mut tm = TEXTMETRICW::default();
        // SAFETY: the name lives through the call; an unknown font gets Windows' nearest.
        let tool = Tool(unsafe {
            CreateFontW(
                -px.max(1),
                0,
                0,
                0,
                weight.0 as i32,
                0,
                0,
                0,
                DEFAULT_CHARSET,
                OUT_DEFAULT_PRECIS,
                CLIP_DEFAULT_PRECIS,
                ANTIALIASED_QUALITY,
                0,
                name.p(),
            )
            .into()
        });
        let _in = Selected::new(dc, &tool);
        // SAFETY: writes one structure.
        unsafe { _ = GetTextMetricsW(dc.0, &mut tm) };
        Self { tool, height: tm.tmHeight, ascent: tm.tmAscent }
    }

    /// The drawn height of a letter; about 0.7 of the font's without an outline.
    fn letter_height(&self, dc: &Dc, letter: char, px: i32) -> i32 {
        let one = FIXED { fract: 0, value: 1 };
        let same = MAT2 { eM11: one, eM22: one, ..Default::default() };
        let mut glyph = GLYPHMETRICS::default();
        let _in = Selected::new(dc, &self.tool);
        // SAFETY: asks for the measurements only, so there is no buffer.
        let found = unsafe { GetGlyphOutlineW(dc.0, letter as u32, GGO_METRICS, &mut glyph, 0, None, &same) };
        if found != GDI_ERROR as u32 && glyph.gmBlackBoxY > 0 { glyph.gmBlackBoxY as i32 } else { px * 7 / 10 }
    }
}

/// The fonts and distances for one text size.
pub struct Sizes {
    dc: Rc<Dc>,
    fonts: [Font; 8],
    letter_space: i32,
    pub em: i32,
    pub line_h: i32,
    pub ascent: i32,
    /// A capital letter's height.
    pub cap_h: i32,
    pub row_gap: i32,
    /// Label to value.
    pub gap: i32,
    pub title_h: i32,
    pub title_ascent: i32,
    pub title_above: i32,
    pub title_below: i32,
    /// Before a unit, and around a separator.
    pub thin: i32,
    pub sep_gap: i32,
    pub graph_h: i32,
    pub graph_above: i32,
    pub tile_pad_x: i32,
    pub tile_pad_y: i32,
    pub tile_gap: i32,
    pub tile_label_h: i32,
    pub tile_label_ascent: i32,
    pub tile_label_gap: i32,
    /// The hero font's digits.
    pub hero_cap: i32,
}

impl Sizes {
    /// `tenths` of a point. The size follows the display's scaling, so 12 pt looks the same at 100% and 300%.
    pub fn new(dc: &Rc<Dc>, dpi: i32, tenths: i32) -> Self {
        let px = |tenths: i32| mul_div(tenths, dpi, 720);
        let em = px(tenths).max(1);
        let font = |px, weight| Font::new(dc, px, weight);
        let value = font(em, FW_SEMIBOLD);
        let cap_h = value.letter_height(dc, 'H', em);
        let row_gap = (em * 12 / 100).max(1);
        // Its capitals reach from the first row's top to the second row's line.
        let big = em + mul_div(value.height + row_gap, em, cap_h);
        let hero_px = value.height.max(em * 28 / 10);
        let hero = font(hero_px, FW_SEMIBOLD);
        let hero_cap = hero.letter_height(dc, '0', hero_px);
        let title = font(px(tenths * 75 / 100), FW_BOLD);
        let tile_label = font(px(tenths * 62 / 100), FW_SEMIBOLD);
        Self {
            dc: dc.clone(),
            letter_space: (em * 75 / 1000).max(1),
            em,
            line_h: value.height,
            ascent: value.ascent,
            cap_h,
            row_gap,
            gap: mul_div(6, dpi, 96).max(em * 6 / 10),
            title_h: title.height,
            title_ascent: title.ascent,
            title_above: em / 2,
            title_below: em * 35 / 100,
            thin: (em * 18 / 100).max(1),
            sep_gap: (em * 3 / 10).max(1),
            graph_h: em * 5 / 2,
            graph_above: em * 35 / 100,
            tile_pad_x: em * 55 / 100,
            tile_pad_y: em * 30 / 100,
            tile_gap: (em * 25 / 100).max(2),
            tile_label_h: tile_label.height,
            tile_label_ascent: tile_label.ascent,
            tile_label_gap: em * 6 / 100,
            hero_cap,
            fonts: [
                value,
                font(px(tenths * 8 / 10), FW_SEMIBOLD),
                font(px(tenths * 7 / 10), FW_NORMAL),
                title,
                font(big, FW_SEMIBOLD),
                font(px(tenths * 16 / 10), FW_SEMIBOLD),
                tile_label,
                hero,
            ],
        }
    }

    pub fn tile_h(&self) -> i32 {
        self.tile_pad_y * 2 + self.tile_label_h + self.tile_label_gap + self.line_h
    }

    fn font(&self, face: Face) -> &Font {
        &self.fonts[face as usize]
    }

    fn spacing(&self, face: Face) -> i32 {
        if matches!(face, Face::Title | Face::TileLabel) { self.letter_space } else { 0 }
    }

    pub fn width(&self, face: Face, text: &str) -> i32 {
        if text.is_empty() {
            return 0;
        }
        let wide: Vec<u16> = text.encode_utf16().collect();
        let _in = Selected::new(&self.dc, &self.font(face).tool);
        let mut size = SIZE::default();
        // SAFETY: measures the letters given.
        unsafe { _ = GetTextExtentPoint32W(self.dc.0, &wide, &mut size) };
        // No space after the last letter.
        size.cx + self.spacing(face) * (wide.len() as i32 - 1)
    }
}

/// What the frame time graph shows.
pub struct Graph<'a> {
    pub frames: &'a [Frame],
    /// Ticks a second of the frames' times.
    pub frequency: u64,
    pub span: f64,
    pub target_ms: f64,
}

struct Bitmap {
    tool: Tool,
    bits: *mut u32,
    len: usize,
}

impl Bitmap {
    fn new(w: i32, h: i32) -> Option<Self> {
        let info = BITMAPINFO {
            bmiHeader: BITMAPINFOHEADER {
                biSize: size_of::<BITMAPINFOHEADER>() as u32,
                biWidth: w,
                biHeight: -h,
                biPlanes: 1,
                biBitCount: 32,
                ..Default::default()
            },
            ..Default::default()
        };
        let mut bits: *mut c_void = null_mut();
        // SAFETY: Windows gives w * h pixels of 4 bytes, all zero, and keeps them as long as the bitmap.
        let bitmap = unsafe { CreateDIBSection(None, &info, DIB_RGB_COLORS, &mut bits, None, 0).ok()? };
        let tool = Tool(bitmap.into());
        (!bits.is_null()).then_some(Self { tool, bits: bits.cast(), len: w as usize * h as usize })
    }

    fn pixels(&mut self) -> &mut [u32] {
        // SAFETY: GDI has finished with them, after which nothing else touches them while this borrow lasts.
        unsafe {
            _ = GdiFlush();
            std::slice::from_raw_parts_mut(self.bits, self.len)
        }
    }
}

/// Larger than any display.
const MOST: i32 = 16384;

/// The overlay's picture. It stays between draws, so only what changed is drawn again.
pub struct Canvas {
    dc: Rc<Dc>,
    pub w: i32,
    pub h: i32,
    result: Bitmap,
    color: Bitmap,
    mask: Bitmap,
    background: Vec<u32>,
    drawn: Vec<Draw>,
}

fn is_background(d: &Draw) -> bool {
    matches!(d, Draw::Card { .. })
}

/// A premultiplied pixel with this much of it left, 0 to 256.
fn scale(p: u32, amount: u32) -> u32 {
    let rb = (((p & 0x00FF_00FF) * amount) >> 8) & 0x00FF_00FF;
    let ag = ((p >> 8 & 0x00FF_00FF) * amount) & 0xFF00_FF00;
    rb | ag
}

fn premultiplied(rgb: u32, alpha: u32) -> u32 {
    let part = |shift: u32| ((rgb >> shift & 0xFF) * alpha / 255) << shift;
    alpha << 24 | part(16) | part(8) | part(0)
}

/// How much of a pixel a rounded rectangle covers, 0 to 256.
fn coverage(x: i32, y: i32, r: &RECT, radius: i32) -> u32 {
    // How far into the corner's circle, from its center; 0 outside the corners.
    let into = |at: i32, low: i32, high: i32| {
        if at < low + radius {
            f64::from(low + radius - at) - 0.5
        } else if at >= high - radius {
            f64::from(at - (high - radius)) + 0.5
        } else {
            0.0
        }
    };
    let (dx, dy) = (into(x, r.left, r.right), into(y, r.top, r.bottom));
    if radius <= 0 || dx == 0.0 || dy == 0.0 {
        return 256;
    }
    ((f64::from(radius) - dx.hypot(dy) + 0.5).clamp(0.0, 1.0) * 256.0) as u32
}

fn overlap(a: &RECT, b: &RECT) -> Option<RECT> {
    let r = RECT {
        left: a.left.max(b.left),
        top: a.top.max(b.top),
        right: a.right.min(b.right),
        bottom: a.bottom.min(b.bottom),
    };
    (r.left < r.right && r.top < r.bottom).then_some(r)
}

fn union(a: RECT, b: RECT) -> RECT {
    RECT {
        left: a.left.min(b.left),
        top: a.top.min(b.top),
        right: a.right.max(b.right),
        bottom: a.bottom.max(b.bottom),
    }
}

/// The same areas, the ones that touch each other as one.
fn separate(all: impl Iterator<Item = RECT>) -> Vec<RECT> {
    let mut out: Vec<RECT> = Vec::new();
    for mut r in all {
        while let Some(at) = out.iter().position(|o| overlap(o, &r).is_some()) {
            r = union(out.swap_remove(at), r);
        }
        out.push(r);
    }
    out
}

fn grown(r: RECT, by: i32) -> RECT {
    RECT { left: r.left - by, top: r.top - by, right: r.right + by, bottom: r.bottom + by }
}

impl Canvas {
    pub fn new(dc: &Rc<Dc>, w: i32, h: i32) -> Option<Self> {
        if !(1..=MOST).contains(&w) || !(1..=MOST).contains(&h) {
            return None;
        }
        let (result, color, mask) = (Bitmap::new(w, h)?, Bitmap::new(w, h)?, Bitmap::new(w, h)?);
        Some(Self { dc: dc.clone(), w, h, result, color, mask, background: Vec::new(), drawn: Vec::new() })
    }

    fn all(&self) -> RECT {
        RECT { left: 0, top: 0, right: self.w, bottom: self.h }
    }

    /// Makes every pixel see-through. False: it was already.
    pub fn clear(&mut self) -> bool {
        self.background.clear();
        self.result.pixels().fill(0);
        !std::mem::take(&mut self.drawn).is_empty()
    }

    /// Hands over the picture, in a DC that holds it.
    pub fn with_picture<T>(&self, f: impl FnOnce(HDC) -> T) -> T {
        let _in = Selected::new(&self.dc, &self.result.tool);
        f(self.dc.0)
    }

    #[cfg(test)]
    pub fn picture(&mut self) -> &[u32] {
        self.result.pixels()
    }

    /// Draws what changed. `fresh`: the look or the sizes are others than before. Returns the part that changed.
    pub fn paint(
        &mut self,
        look: &Look,
        sizes: &[Rc<Sizes>; 6],
        draws: Vec<Draw>,
        graph: &Graph,
        dpi: i32,
        fresh: bool,
    ) -> Option<RECT> {
        let em = sizes[0].em;
        let cards = |all: &[Draw]| all.iter().filter(|d| is_background(d)).cloned().collect::<Vec<_>>();
        let whole = fresh || self.background.is_empty() || cards(&draws) != cards(&self.drawn);
        if whole {
            self.paint_background(look, em, &draws);
        }
        // Without a background there is a soft shadow under text and graph instead.
        let (soft, drop) = ((em * 18 / 100).max(1), em * 4 / 100);
        let reach = if look.opacity == 0 { soft * 2 + drop } else { 0 };
        let parts = if whole || draws.len() != self.drawn.len() {
            vec![self.all()]
        } else {
            let changed = self.drawn.iter().zip(&draws).filter(|(a, b)| a != b || matches!(b, Draw::Graph { .. }));
            let around = |d: &Draw| overlap(&grown(bounds(d, sizes), reach + (em / 8).max(2)), &self.all());
            separate(changed.flat_map(|(a, b)| [around(a), around(b)]).flatten())
        };
        self.drawn = draws;
        let graphs = self.drawn.iter().filter(|d| matches!(d, Draw::Graph { .. }));
        let bars: Vec<_> = graphs.flat_map(|d| graph.bars(bounds(d, sizes), dpi, look)).collect();
        for part in &parts {
            self.paint_layer(false, look, sizes, graph, &bars, part);
            self.paint_layer(true, look, sizes, graph, &bars, part);
            self.join(part, if look.opacity == 0 { Some((soft, drop)) } else { None });
        }
        parts.into_iter().reduce(union)
    }

    /// The panel, the cards on it, then the solid marks.
    fn paint_background(&mut self, look: &Look, em: i32, draws: &[Draw]) {
        let panel = look.opacity as u32 * 255 / 100;
        let card = (panel + panel / 3).min(255);
        let any_card = draws.iter().any(is_background);
        let panel = match any_card {
            // One group: the panel is as dark as a card.
            false => card,
            true if look.tiles || look.cards_only => 0,
            true => panel,
        };
        self.background.clear();
        self.background.resize(self.w as usize * self.h as usize, 0);
        let all = self.all();
        self.round_rect(&all, em / 2, premultiplied(look.panel, panel));
        for marks in [false, true] {
            for d in draws {
                if let &Draw::Card { x, y, w, h, fill, solid } = d
                    && solid == marks
                {
                    let r = RECT { left: x, top: y, right: x + w, bottom: y + h };
                    let (radius, alpha) = if solid { (0, 255) } else { (em * 35 / 100, card) };
                    self.round_rect(&r, radius, premultiplied(fill, alpha));
                }
            }
        }
    }

    fn round_rect(&mut self, r: &RECT, radius: i32, color: u32) {
        let Some(part) = overlap(r, &self.all()).filter(|_| color != 0) else { return };
        let radius = radius.min((r.right - r.left) / 2).min((r.bottom - r.top) / 2);
        for y in part.top..part.bottom {
            let row = &mut self.background[(y * self.w) as usize..][..self.w as usize];
            let corner = if y < r.top + radius || y >= r.bottom - radius { radius } else { 0 };
            let (left, right) = ((r.left + corner).max(part.left), (r.right - corner).min(part.right));
            for x in (part.left..left).chain(right..part.right) {
                let c = coverage(x, y, r, radius);
                let p = &mut row[x as usize];
                *p = scale(color, c) + scale(*p, 256 - c);
            }
            if left < right {
                row[left as usize..right as usize].fill(color);
            }
        }
    }

    /// Text and graph on black, inside `dirty`. `mask`: all in white.
    fn paint_layer(
        &mut self,
        mask: bool,
        look: &Look,
        sizes: &[Rc<Sizes>; 6],
        graph: &Graph,
        bars: &[(RECT, u32)],
        dirty: &RECT,
    ) {
        let w = self.w as usize;
        let layer = if mask { &mut self.mask } else { &mut self.color };
        for row in layer.pixels().chunks_mut(w).take(dirty.bottom as usize).skip(dirty.top as usize) {
            row[dirty.left as usize..dirty.right as usize].fill(0);
        }
        let dc = &self.dc;
        let _in = Selected::new(dc, &layer.tool);
        let ink = |color: u32| if mask { 0xFF_FFFF } else { color };
        // SAFETY: a region of our own; the DC keeps a copy.
        let clip = Tool(unsafe { CreateRectRgnIndirect(dirty).into() });
        // SAFETY: settings of our own DC.
        unsafe {
            SelectClipRgn(dc.0, Some(HRGN(clip.0.0)));
            SetBkMode(dc.0, TRANSPARENT);
            SetTextAlign(dc.0, TA_BASELINE | TA_LEFT);
        }
        for d in &self.drawn {
            if overlap(&grown(bounds(d, sizes), 2), dirty).is_none() {
                continue;
            }
            match d {
                Draw::Card { .. } => {}
                Draw::Text { size, face, x, baseline, color, text, .. } => {
                    let s = &sizes[*size];
                    let _font = Selected::new(dc, &s.font(*face).tool);
                    draw_text(dc, *x, *baseline, ink(shown_color(look, *color)), s.spacing(*face), text);
                }
                &Draw::Graph { x, y, w, h } => {
                    if graph.is_waiting() {
                        let (text, s) = ("Waiting for frames", &sizes[0]);
                        let font = s.font(Face::Small);
                        let _font = Selected::new(dc, &font.tool);
                        let left = x + (w - s.width(Face::Small, text)) / 2;
                        draw_text(dc, left, y + (h - font.height) / 2 + font.ascent, ink(0xA6AEBB), 0, text);
                    }
                }
            }
        }
        // SAFETY: as above.
        unsafe { SelectClipRgn(dc.0, None) };
        let pixels = layer.pixels();
        for (r, color) in bars.iter().filter_map(|(r, color)| Some((overlap(r, dirty)?, ink(*color)))) {
            for y in r.top as usize..r.bottom as usize {
                pixels[y * w + r.left as usize..y * w + r.right as usize].fill(color);
            }
        }
    }

    /// Background, shadow (its blur and how far it drops), then text and graph: the finished pixels.
    fn join(&mut self, dirty: &RECT, shadow: Option<(i32, i32)>) {
        let (w, all) = (self.w as usize, self.all());
        let (result, color, mask) = (self.result.pixels(), self.color.pixels(), self.mask.pixels());
        let shadow = shadow.and_then(|(soft, drop)| {
            let around = overlap(&grown(*dirty, soft * 2 + drop), &all)?;
            Some((blurred(mask, w, &around, soft), around, drop))
        });
        for y in dirty.top..dirty.bottom {
            let line = y as usize * w;
            for x in dirty.left..dirty.right {
                let i = line + x as usize;
                let mut p = self.background[i];
                if mask[i] == 0 && shadow.is_none() {
                    result[i] = p;
                    continue;
                }
                if let Some((shade, around, drop)) = &shadow {
                    let row = y - drop - around.top;
                    if row >= 0 {
                        let at = row as usize * (around.right - around.left) as usize + (x - around.left) as usize;
                        // Twice the blur, at 60%. Under any solid mark of the background.
                        let dark = (shade[at] * 2).min(255) * 155 / 255;
                        p += scale(dark << 24, 256 - (p >> 24));
                    }
                }
                let [_, r, g, b] = mask[i].to_be_bytes();
                let covered = u32::from(r.max(g).max(b));
                if covered > 0 {
                    let part = |shift: u32| (color[i] >> shift & 0xFF).min(covered) << shift;
                    let under = scale(p, 256 - covered - u32::from(covered > 127));
                    p = under + (covered << 24 | part(16) | part(8) | part(0));
                }
                result[i] = p;
            }
        }
    }
}

/// The coverage in `r`, blurred twice by `soft` pixels to each side.
fn blurred(mask: &[u32], w: usize, r: &RECT, soft: i32) -> Vec<u32> {
    let (rw, rh) = ((r.right - r.left) as usize, (r.bottom - r.top) as usize);
    let mut a: Vec<u32> = Vec::with_capacity(rw * rh);
    for y in r.top as usize..r.bottom as usize {
        a.extend(mask[y * w + r.left as usize..][..rw].iter().map(|p| p & 0xFF));
    }
    let mut b = vec![0; a.len()];
    let soft = soft as usize;
    let wide = soft as u32 * 2 + 1;
    // Sliding sums; past an edge its last pixel counts on.
    let line = |from: &[u32], to: &mut [u32], start: usize, step: usize, count: usize| {
        let at = |i: usize| from[start + i.min(count - 1) * step];
        let mut sum = at(0) * soft as u32 + (0..=soft).map(at).sum::<u32>();
        for i in 0..count {
            to[start + i * step] = sum / wide;
            sum = sum + at(i + soft + 1) - at(i.saturating_sub(soft));
        }
    };
    for _ in 0..2 {
        (0..rh).for_each(|y| line(&a, &mut b, y * rw, 1, rw));
        (0..rw).for_each(|x| line(&b, &mut a, x, rw, rh));
    }
    a
}

/// The pixels something may touch.
fn bounds(d: &Draw, sizes: &[Rc<Sizes>; 6]) -> RECT {
    match *d {
        Draw::Card { x, y, w, h, .. } | Draw::Graph { x, y, w, h } => {
            RECT { left: x, top: y, right: x + w, bottom: y + h }
        }
        Draw::Text { size, face, x, baseline, w, .. } => {
            let font = sizes[size].font(face);
            let over = (font.ascent / 6).max(1); // Soft edges and letters that lean out.
            let top = baseline - font.ascent;
            RECT { left: x - over, top, right: x + w + over, bottom: top + font.height }
        }
    }
}

fn draw_text(dc: &Dc, x: i32, baseline: i32, color: u32, spacing: i32, text: &str) {
    let wide: Vec<u16> = text.encode_utf16().collect();
    // SAFETY: draws the letters given on our own bitmap.
    unsafe {
        SetTextCharacterExtra(dc.0, spacing);
        SetTextColor(dc.0, colorref(color));
        _ = TextOutW(dc.0, x, baseline, &wide);
        SetTextCharacterExtra(dc.0, 0);
    }
}

/// Marks at the top for frames that don't fit under it.
const CLIPPED: u32 = 0xFF5A5A;
/// Frame times sit near the target, so the graph starts at this share of it.
const FLOOR: f64 = 0.75;

impl Graph<'_> {
    fn is_waiting(&self) -> bool {
        self.frames.len() < 2 || self.frequency == 0
    }

    /// The bars that make up the graph in `r`, in the order they are drawn: the dashed target, on tiles the stutter
    /// line, then the longest frame in each pixel column, newest at the right, up to twice the target.
    fn bars(&self, r: RECT, dpi: i32, look: &Look) -> Vec<(RECT, u32)> {
        let (w, h) = (r.right - r.left, r.bottom - r.top);
        let mut out = Vec::new();
        if w <= 2 || h <= 4 {
            return out;
        }
        let px = |dip| mul_div(dip, dpi, 96);
        let (target, top) = (self.target_ms, self.target_ms * 2.0);
        let low = target * FLOOR;
        let share = |ms: f64| ((ms - low) / (top - low)).clamp(0.0, 1.0);
        let y_of = |ms: f64| r.bottom - 1 - (share(ms) * f64::from(h - 2)).round() as i32;
        let thin = px(1).max(1);
        let across = |left, right, ms| {
            let top = y_of(ms) - thin / 2;
            RECT { left, top, right, bottom: top + thin }
        };
        let dash = px(4).max(2);
        for x in (r.left..r.right).step_by((dash + px(3).max(2)) as usize) {
            out.push((across(x, (x + dash).min(r.right), target), LABEL));
        }
        if look.tiles {
            out.push((across(r.left, r.right, target * STUTTER_RATIO), WARNING));
        }
        if self.is_waiting() {
            return out;
        }
        let newest = self.frames.iter().map(|f| f.qpc).max().unwrap_or(0);
        let samples = self.frames.iter().map(|f| GraphSample {
            age_seconds: (newest - f.qpc) as f64 / self.frequency as f64,
            ms: f64::from(if f.present_ms > 0.0 { f.present_ms } else { f.display_ms }),
        });
        let columns = max_per_column(&samples.collect::<Vec<_>>(), self.span, w as usize);
        let thick = (1.5 * f64::from(dpi) / 96.0).round().max(1.0) as i32;
        // From the column before to this one, level and then up or down.
        let mut last: Option<(i32, i32)> = None;
        for (x, ms) in (r.left..).zip(columns) {
            let Some(ms) = ms else { continue };
            let y = y_of(ms);
            let color = if ms > target * STUTTER_RATIO { WARNING } else { look.accent };
            let mut bar = |x: i32, a: i32, b: i32, right: i32| {
                let (left, top) = (x - thick / 2, a.min(b) - thick / 2);
                out.push((RECT { left, top, right, bottom: a.max(b) - thick / 2 + thick }, color));
            };
            if let Some((x0, y0)) = last {
                bar(x0, y0, y0, x - thick / 2 + thick);
                bar(x, y0, y, x - thick / 2 + thick);
            }
            if ms > top {
                let left = x - thick / 2;
                let mark = RECT { left, top: r.top, right: left + thick, bottom: r.top + px(5).max(3) };
                out.push((mark, CLIPPED));
            }
            last = Some((x, y));
        }
        out
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn corners_are_round_and_sides_full() {
        let r = RECT { left: 10, top: 10, right: 30, bottom: 30 };
        assert_eq!((coverage(20, 10, &r, 6), coverage(10, 20, &r, 6), coverage(29, 29, &r, 0)), (256, 256, 256));
        assert_eq!(coverage(10, 10, &r, 6), 0);
        let edge = coverage(12, 11, &r, 6);
        assert!(edge > 0 && edge < 256);
        // The same at all four corners.
        assert_eq!([coverage(27, 11, &r, 6), coverage(12, 28, &r, 6), coverage(27, 28, &r, 6)], [edge; 3]);
    }

    #[test]
    fn areas_that_touch_become_one() {
        let r = |left, right| RECT { left, top: 0, right, bottom: 10 };
        assert_eq!(separate([r(0, 10), r(20, 30), r(40, 50)].into_iter()).len(), 3);
        assert_eq!(separate([r(0, 10), r(20, 30), r(5, 25)].into_iter()), [r(0, 30)]);
    }

    #[test]
    fn the_graph_shows_the_longest_frame_and_marks_what_does_not_fit() {
        let look = Look::new(&flatline_core::settings::Settings::default(), "", "");
        let frame = |at: u64, ms| Frame { qpc: at, present_ms: ms, ..Frame::default() };
        let mut frames: Vec<_> = (0..1000).map(|i| frame(i * 10, 10.0)).collect();
        frames[500].present_ms = 25.0;
        let graph = Graph { frames: &frames, frequency: 1000, span: 10.0, target_ms: 10.0 };
        let r = RECT { left: 0, top: 0, right: 100, bottom: 42 };
        let bars = graph.bars(r, 96, &look);
        let of = |color| bars.iter().filter(|b| b.1 == color).map(|b| b.0).collect::<Vec<_>>();
        assert!(of(WARNING).iter().any(|b| b.top <= 1 && (48..=52).contains(&b.left)));
        assert_eq!(of(CLIPPED).len(), 1);
        // The level part sits on the target's line.
        assert!(of(look.accent).iter().any(|b| b.top == of(LABEL)[0].top - 1));
        let none = Graph { frames: &[], ..graph };
        assert!(none.is_waiting() && none.bars(r, 96, &look).iter().all(|b| b.1 == LABEL));
    }

    #[test]
    fn blending_keeps_full_and_empty_pixels() {
        assert_eq!(scale(0xFF12_3456, 256), 0xFF12_3456);
        assert_eq!(scale(0xFF12_3456, 0), 0);
        assert_eq!(premultiplied(0xFF8000, 255), 0xFFFF_8000);
        assert_eq!(premultiplied(0xFFFFFF, 0), 0);
    }

    #[test]
    fn a_blur_spreads_a_dot_evenly() {
        let mut mask = vec![0; 15 * 15];
        mask[7 * 15 + 7] = 0xFF_FFFF;
        let all = RECT { left: 0, top: 0, right: 15, bottom: 15 };
        let out = blurred(&mask, 15, &all, 1);
        assert!(out[7 * 15 + 7] > 0 && out[7 * 15 + 7] < 255);
        assert_eq!(out[7 * 15 + 6], out[6 * 15 + 7]);
        assert_eq!((out[0], out[7 * 15 + 11]), (0, 0));
        assert_eq!(blurred(&vec![0xFF; 225], 15, &all, 3), vec![255; 225]);
    }
}
