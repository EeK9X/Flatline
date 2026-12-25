//! Where everything on the overlay goes: rows in one or two columns (Classic) or a tile for each reading (Tiles).

use crate::overlay_draw::{Face, Sizes};
use crate::overlay_rows::{Block, Kind, LABEL, NONE, Part, Place, Row, Run, TITLE, WARNING, runs, wrap};
use flatline_core::osd::{self, Design, Group, Item, Preset, Theme, blend};
use flatline_core::settings::{Corner, Settings};
use std::rc::Rc;

const PANEL: u32 = 0x0C0E12;
const CARD: u32 = 0x1E222A;

/// The widest value each kind of row usually has.
const WIDE_SIZE: &str = "3840×2160";
const WIDE_READING: &str = "14001 MHz";
const WIDE_FRAME: &str = "00.0 ms";
const WIDE_FPS: &str = "000";

#[derive(Clone, Debug, PartialEq)]
pub enum Draw {
    Text {
        /// Which of the sizes, and which font of it.
        size: usize,
        face: Face,
        x: i32,
        baseline: i32,
        w: i32,
        color: u32,
        text: String,
    },
    /// `solid`: a mark with hard edges at full opacity, instead of a background card.
    Card {
        x: i32,
        y: i32,
        w: i32,
        h: i32,
        fill: u32,
        solid: bool,
    },
    Graph {
        x: i32,
        y: i32,
        w: i32,
        h: i32,
    },
}

/// The colors and the choices that change how things are placed.
#[derive(Clone, Debug, PartialEq)]
pub struct Look {
    pub tiles: bool,
    pub opacity: i32,
    pub cards_only: bool,
    /// Only warnings keep their color.
    pub mono: bool,
    right: bool,
    large_fps: bool,
    /// FPS only: the number without its label.
    bare_fps: bool,
    pub accent: u32,
    pub panel: u32,
    pub card: u32,
    hero: u32,
    tile_label: u32,
    title: u32,
    /// In the maker's colors: GPU, CPU.
    pub brands: [Option<u32>; 2],
}

/// Mono: every color as gray as it is bright, but amber and red keep their meaning.
pub fn mono(color: u32) -> u32 {
    let [_, r, g, b] = color.to_be_bytes().map(u32::from);
    if r >= g && r > b + 40 {
        return color;
    }
    let luma = (r * 2126 + g * 7152 + b * 722) / 10000;
    luma << 16 | luma << 8 | luma
}

impl Look {
    pub fn new(set: &Settings, gpu: &str, cpu: &str) -> Self {
        let tiles = set.design == Design::Tiles;
        let bare_fps = set.preset() == Preset::FpsOnly;
        let mut look = Self {
            tiles,
            opacity: set.style().opacity_pct.clamp(0, 100),
            cards_only: set.cards_only,
            mono: false,
            right: matches!(set.corner, Corner::TopRight | Corner::BottomRight),
            large_fps: if bare_fps { set.fps_only_large } else { set.fps_large },
            bare_fps,
            accent: Theme::Flatline.accent(),
            panel: PANEL,
            card: CARD,
            hero: CARD,
            tile_label: LABEL,
            title: TITLE,
            brands: [None; 2],
        };
        if let Some(theme) = if tiles { Some(set.tile_theme) } else { set.classic_theme } {
            let accent = theme.accent();
            let (gray, black) = (theme == Theme::Mono, theme == Theme::OledBlack);
            look.accent = accent;
            look.mono = gray;
            look.tile_label = blend(LABEL, accent, if gray || black { 0 } else { 45 });
            look.title = if gray || black { TITLE } else { blend(TITLE, accent, 55) };
            (look.card, look.hero, look.panel) = match () {
                _ if black => (0, 0, 0),
                _ if gray => (mono(CARD), mono(blend(CARD, accent, 6)), mono(PANEL)),
                _ => (blend(CARD, accent, 8), blend(CARD, accent, 20), PANEL),
            };
        }
        if set.brand_colors {
            look.brands = [osd::brand_color(gpu), osd::brand_color(cpu)];
        }
        look
    }

    fn title_of(&self, place: Place, other: u32) -> u32 {
        match place {
            Place::Gpu => self.brands[0].unwrap_or(other),
            Place::Cpu => self.brands[1].unwrap_or(other),
            _ => other,
        }
    }
}

/// The overlay's own text size, then each group's by its number.
pub type AllSizes = [Rc<Sizes>; 6];
const BASE: usize = 0;

pub struct Layout {
    pub draws: Vec<Draw>,
    pub w: i32,
    pub h: i32,
}

/// Places the groups. `min_width`: at least this wide. `target_ms`: what the graph's dashed line stands for.
pub fn layout(
    look: &Look,
    sizes: &AllSizes,
    blocks: &[Block],
    two_columns: bool,
    min_width: i32,
    target_ms: f64,
) -> Layout {
    let mut l = Placing { look, sizes, target_ms, out: Vec::new() };
    let (w, h) = if look.tiles {
        l.tiles(blocks, min_width)
    } else {
        let of = |place| blocks.iter().position(|b| b.place == place);
        match (of(Place::Gpu), of(Place::Cpu)) {
            (Some(gpu), Some(cpu)) if two_columns => l.two_columns(blocks, gpu.min(cpu), gpu.max(cpu), min_width),
            _ => l.one_column(blocks, min_width),
        }
    };
    Layout { draws: l.out, w, h }
}

/// A message alone is as wide as its text, up to a point.
pub fn notice_width(sizes: &AllSizes, text: &str) -> i32 {
    let base = &sizes[BASE];
    base.width(Face::Value, text).min(28 * base.em) + 4 * base.em
}

/// Keeps the overlay's width steady while values change, so one at the right edge doesn't jump: it shrinks only after
/// five seconds without needing the width.
#[derive(Default)]
pub struct Steady {
    width: i32,
    until: u64,
}

impl Steady {
    /// `fresh`: something else is shown now, or in another way.
    pub fn width(&mut self, needed: i32, fresh: bool, now: u64) -> i32 {
        if fresh || needed >= self.width {
            self.until = now + 5000;
            self.width = needed;
        } else if now > self.until {
            self.width = needed;
        }
        self.width
    }

    /// It would shrink now.
    pub fn is_over(&self, now: u64) -> bool {
        now > self.until
    }
}

struct Placing<'a> {
    look: &'a Look,
    sizes: &'a AllSizes,
    target_ms: f64,
    out: Vec<Draw>,
}

/// Rows count as they are sized: a joined pair as its two rows, so joining never widens a column.
fn sized_rows<'a>(blocks: &[&'a Block]) -> impl Iterator<Item = (Place, &'a Row)> {
    let rows = blocks.iter().flat_map(|b| b.rows.iter().map(|r| (b.place, r)));
    rows.flat_map(|(place, row)| {
        let whole = if row.parts.is_empty() { std::slice::from_ref(row) } else { &row.parts };
        whole.iter().filter(|r| r.is_reading()).map(move |r| (place, r))
    })
}

const fn size_of(place: Place) -> usize {
    place.group() as usize + 1
}

impl<'a> Placing<'a> {
    fn size(&self, place: Place) -> (usize, &'a Sizes) {
        let at = size_of(place);
        (at, &self.sizes[at])
    }

    /// Returns the text's width.
    fn text(&mut self, size: usize, face: Face, x: i32, baseline: i32, color: u32, text: &str) -> i32 {
        let w = self.sizes[size].width(face, text);
        self.out.push(Draw::Text { size, face, x, baseline, w, color, text: text.into() });
        w
    }

    fn text_right(&mut self, size: usize, face: Face, right: i32, baseline: i32, color: u32, text: &str) {
        let w = self.sizes[size].width(face, text);
        self.out.push(Draw::Text { size, face, x: right - w, baseline, w, color, text: text.into() });
    }

    fn card(&mut self, x: i32, y: i32, w: i32, h: i32, fill: u32) {
        self.out.push(Draw::Card { x, y, w, h, fill, solid: false });
    }

    /// A value flush right at `right`, its units and separators in the label font.
    fn value(&mut self, size: usize, right: i32, baseline: i32, row: &Row, face: Face) {
        let s = &self.sizes[size];
        let mut x = right;
        for (run, face, gap) in placed_runs(s, &row.value, face).into_iter().rev() {
            let color = match run.part {
                Part::Value => row.color,
                Part::Second => row.color2.unwrap_or(row.color),
                _ => LABEL,
            };
            self.text_right(size, face, x, baseline, color, run.text);
            x -= s.width(face, run.text) + gap;
        }
    }

    /// Label at `left`, value flush right at `right`; a long value wraps. Returns the y below it.
    fn row(&mut self, size: usize, row: &Row, left: i32, right: i32, mut y: i32) -> i32 {
        let s = &self.sizes[size];
        let label = s.width(Face::Label, row.label);
        let needed = value_width(s, &row.value, Face::Value);
        let room = right - left - label - s.gap;
        if needed > room && !row.parts.is_empty() {
            // A pair that doesn't fit: its two rows.
            for (i, part) in row.parts.iter().enumerate() {
                y = self.row(size, part, left, right, y + if i > 0 { s.row_gap } else { 0 });
            }
            return y;
        }
        self.text(size, Face::Label, left, y + s.ascent, LABEL, row.label);
        if needed <= room {
            self.value(size, right, y + s.ascent, row, Face::Value);
            return y + s.line_h;
        }
        for line in wrap(&row.value, room.max(1), row.lines, &|t| s.width(Face::Value, t)) {
            self.text_right(size, Face::Value, right, y + s.ascent, row.color, &line);
            y += s.line_h;
        }
        y
    }

    /// The groups' rows between `left` and `right`. Returns the y below the last.
    fn rows(&mut self, blocks: &[&Block], left: i32, right: i32, mut y: i32) -> i32 {
        let look = self.look;
        let (mut any, mut after_line) = (false, false);
        for block in blocks {
            let (size, s) = self.size(block.place);
            if !block.title.is_empty() {
                y += if any { s.title_above } else { 0 };
                let color = look.title_of(block.place, look.title);
                self.text(size, Face::Title, left, y + s.title_ascent, color, &block.title);
                y += s.title_h + s.title_below;
                any = false;
            }
            for row in &block.rows {
                // A notice stands apart from the rows under it.
                let above = if any { s.row_gap + if after_line { s.em / 4 } else { 0 } } else { 0 };
                let fps = row.is(Item::Fps);
                let lift = if fps && look.large_fps { s.cap_h * 6 / 10 } else { 0 };
                match row.kind {
                    Kind::Graph => {
                        y += if any { s.graph_above } else { 0 };
                        self.out.push(Draw::Graph { x: left, y, w: right - left, h: s.graph_h });
                        y += s.graph_h;
                    }
                    Kind::Line => {
                        y += if any { s.row_gap } else { 0 };
                        for line in wrap(&row.value, right - left, row.lines, &|t| s.width(Face::Value, t)) {
                            let at = y + s.ascent;
                            if look.right {
                                self.text_right(size, Face::Value, right, at, row.color, &line);
                            } else {
                                self.text(size, Face::Value, left, at, row.color, &line);
                            }
                            y += s.line_h;
                        }
                    }
                    // The number alone, toward the screen's edge.
                    _ if fps && look.bare_fps => {
                        let face = if look.large_fps { Face::Large } else { Face::Value };
                        y += lift + if any { s.row_gap } else { 0 };
                        let w = value_width(s, &row.value, face).max(s.width(face, WIDE_FPS));
                        self.value(size, if look.right { right } else { left + w }, y + s.ascent, row, face);
                        y += s.line_h;
                    }
                    // Its taller digits get the extra room above, so the rows stay evenly spaced.
                    _ if fps && look.large_fps => {
                        y += above + lift;
                        self.text(size, Face::Label, left, y + s.ascent, LABEL, row.label);
                        self.value(size, right, y + s.ascent, row, Face::Large);
                        y += s.line_h;
                    }
                    _ => y = self.row(size, row, left, right, y + above),
                }
                after_line = row.kind == Kind::Line;
                any = true;
            }
        }
        y
    }

    fn label_width(&self, blocks: &[&Block]) -> i32 {
        sized_rows(blocks).map(|(place, r)| self.size(place).1.width(Face::Label, r.label)).max().unwrap_or(0)
    }

    /// As wide as `usual`, or half as much again for a value that needs it. Longer ones, and the game's name, wrap.
    fn value_column(&self, blocks: &[&Block], usual: &str) -> i32 {
        let usual = |place| self.size(place).1.width(Face::Value, usual);
        let rows = sized_rows(blocks).filter(|(_, r)| !r.is(Item::Game)).map(|(place, r)| {
            let s = self.size(place).1;
            value_width(s, &r.value, Face::Value).min(usual(place) * 3 / 2)
        });
        rows.chain(blocks.iter().map(|b| usual(b.place))).max().unwrap_or(0)
    }

    /// What a joined pair needs on one line, where a column can reasonably hold it.
    fn pair_width(&self, blocks: &[&Block], usual: &str) -> i32 {
        let pairs = blocks.iter().flat_map(|b| b.rows.iter().filter(|r| !r.parts.is_empty()).map(|r| (b.place, r)));
        let widths = pairs.filter_map(|(place, r)| {
            let s = self.size(place).1;
            let value = value_width(s, &r.value, Face::Value);
            (value <= s.width(Face::Value, usual) * 2).then(|| s.width(Face::Label, r.label) + s.gap + value)
        });
        widths.max().unwrap_or(0)
    }

    fn title_width(&self, blocks: &[&Block]) -> i32 {
        blocks.iter().map(|b| self.size(b.place).1.width(Face::Title, &b.title)).max().unwrap_or(0)
    }

    /// Labels, values, titles and joined rows of a column.
    fn column(&self, blocks: &[&Block], usual: &str) -> i32 {
        let gap = self.sizes[BASE].gap;
        let rows = self.label_width(blocks) + gap + self.value_column(blocks, usual);
        rows.max(self.title_width(blocks)).max(self.pair_width(blocks, usual))
    }

    fn pads(&self, cards: bool) -> Pads {
        let em = self.sizes[BASE].em;
        // Without a background the text runs to the overlay's edges, and only space tells groups apart.
        let backed = |part: i32| if self.look.opacity > 0 { part } else { 0 };
        let panel = backed(em * 35 / 100);
        let card = if self.look.bare_fps {
            (backed(em * 45 / 100), backed(em / 4))
        } else {
            (backed(em * 55 / 100), backed(em * 45 / 100))
        };
        Pads {
            panel: if cards { (panel, panel) } else { card },
            card: if cards { card } else { (0, 0) },
            between: if self.look.opacity > 0 { em * 35 / 100 } else { em * 8 / 10 },
        }
    }

    /// Classic: notices and time on a card, then one for each group. A lone group has no card.
    fn one_column(&mut self, blocks: &[Block], min_width: i32) -> (i32, i32) {
        let look = self.look;
        let all: Vec<&Block> = blocks.iter().collect();
        let cards = blocks.iter().any(|b| !b.title.is_empty());
        let pad = self.pads(cards);
        let has = |places: &[Place]| blocks.iter().any(|b| places.contains(&b.place));
        let usual = if has(&[Place::Game]) {
            WIDE_SIZE
        } else if has(&[Place::Gpu, Place::Cpu]) {
            WIDE_READING
        } else {
            WIDE_FRAME
        };
        let frames = self.size(Place::Frames).1;
        let shown = |kind| blocks.iter().flat_map(|b| &b.rows).any(|r| r.kind == kind);
        let mut inner = if look.bare_fps {
            // As wide as the number, wider only for a notice.
            let face = if look.large_fps { Face::Large } else { Face::Value };
            let rows = blocks.iter().flat_map(|b| b.rows.iter().map(|r| (self.size(b.place).1, r)));
            let widths = rows.map(|(s, r)| match r.is(Item::Fps) {
                true => value_width(s, &r.value, face),
                false => s.width(Face::Value, &r.value).min(16 * s.em),
            });
            widths.max().unwrap_or(0).max(frames.width(face, WIDE_FPS))
        } else {
            let large = look.large_fps && shown(Kind::Item(Item::Fps));
            let fps = if large {
                self.label_width(&all) + self.sizes[BASE].gap + frames.width(Face::Large, WIDE_FPS)
            } else {
                0
            };
            self.column(&all, usual).max(fps).max(if shown(Kind::Graph) { 8 * frames.em } else { 0 })
        };
        inner = inner.max(min_width - (pad.panel.0 + pad.card.0) * 2);
        let card_w = inner + pad.card.0 * 2;
        let left = pad.panel.0 + pad.card.0;
        let mut y = pad.panel.1;
        for (i, group) in grouped(&all).into_iter().enumerate() {
            y += if i > 0 { pad.between } else { 0 };
            let top = y;
            y = self.rows(&group, left, left + inner, y + pad.card.1) + pad.card.1;
            if cards {
                self.card(pad.panel.0, top, card_w, y - top, look.card);
            }
        }
        (card_w + pad.panel.0 * 2, y + pad.panel.1)
    }

    /// Classic with GPU and CPU side by side, the rest across. Of the two, `first` goes left.
    fn two_columns(&mut self, blocks: &[Block], first: usize, second: usize, min_width: i32) -> (i32, i32) {
        let fill = self.look.card;
        let pad = self.pads(true);
        let sides = [[&blocks[first]], [&blocks[second]]];
        let across: Vec<&Block> =
            blocks.iter().filter(|b| !matches!(b.place, Place::Gpu | Place::Cpu | Place::Frames)).collect();
        let frames = blocks.iter().find(|b| b.place == Place::Frames).map(FrameRows::new);
        let s = self.size(Place::Frames).1;
        let cell = |row: &Row| {
            let value = value_width(s, &row.value, Face::Value).min(s.width(Face::Value, WIDE_SIZE));
            s.width(Face::Label, row.label) + s.gap + value
        };
        let [mut left_w, mut right_w] = sides.map(|b| self.column(&b, WIDE_READING));
        let mut full = min_width - (pad.panel.0 + pad.card.0) * 2;
        if !across.is_empty() {
            full = full.max(self.column(&across, WIDE_SIZE));
        }
        if let Some(f) = &frames {
            for (i, row) in f.grid.iter().enumerate() {
                let side = if i % 2 == 0 { &mut left_w } else { &mut right_w };
                *side = (*side).max(cell(row));
            }
            right_w = f.beside.iter().map(|r| cell(r)).fold(right_w, i32::max);
            if let Some(fps) = f.fps {
                let number = s.width(Face::Big, &fps.value).max(s.width(Face::Big, WIDE_FPS));
                left_w = left_w.max(s.width(Face::Label, fps.label) + s.gap + number);
            }
            left_w = left_w.max(s.width(Face::Title, &f.block.title));
            full = full.max(if f.graph { 8 * s.em } else { 0 });
        }
        let middle = pad.card.0 * 2 + pad.between;
        let extra = (full - (left_w + right_w + middle)).max(0);
        left_w += extra / 2;
        right_w += extra - extra / 2;
        let card_w = left_w + right_w + middle + pad.card.0 * 2;
        let left = (pad.panel.0 + pad.card.0, pad.panel.0 + pad.card.0 + left_w);
        let right = (left.1 + middle, left.1 + middle + right_w);
        let mut y = pad.panel.1;
        let mut pair_done = false;
        let all: Vec<&Block> = blocks.iter().collect();
        for (i, group) in grouped(&all).into_iter().enumerate() {
            let pair = matches!(group[0].place, Place::Gpu | Place::Cpu);
            if pair && pair_done {
                continue;
            }
            y += if i > 0 { pad.between } else { 0 };
            let (top, inside) = (y, y + pad.card.1);
            if pair {
                pair_done = true;
                let ends = [left, right].iter().zip(&sides).map(|((l, r), b)| self.rows(b, *l, *r, inside)).max();
                y = ends.unwrap_or(inside) + pad.card.1;
                for (l, r) in [left, right] {
                    self.card(l - pad.card.0, top, r - l + pad.card.0 * 2, y - top, fill);
                }
                continue;
            }
            y = match &frames {
                Some(f) if group[0].place == Place::Frames => self.frame_rows(f, left, right, inside),
                _ => self.rows(&group, left.0, right.1, inside),
            } + pad.card.1;
            self.card(pad.panel.0, top, card_w, y - top, fill);
        }
        (card_w + pad.panel.0 * 2, y + pad.panel.1)
    }

    /// FPS spans two rows at the left, 1% low and frame time are beside it, then the rest in pairs and the graph.
    fn frame_rows(&mut self, f: &FrameRows, left: (i32, i32), right: (i32, i32), mut y: i32) -> i32 {
        let (size, s) = self.size(Place::Frames);
        let mut any = false;
        if !f.block.title.is_empty() {
            self.text(size, Face::Title, left.0, y + s.title_ascent, self.look.title, &f.block.title);
            y += s.title_h + s.title_below + if f.fps.is_some() { s.em * 15 / 100 } else { 0 };
        }
        if let Some(fps) = f.fps {
            // The digits' top is level with the first row's letters; they stand on the second row's line.
            let pitch = s.line_h + s.row_gap;
            let baseline = y + s.ascent + pitch;
            self.value(size, left.1, baseline, fps, Face::Big);
            self.text(size, Face::Label, left.0, baseline, LABEL, fps.label);
            let mut below = y;
            for row in &f.beside {
                below = self.row(size, row, right.0, right.1, below) + s.row_gap;
            }
            y = (y + pitch + s.line_h).max(below - s.row_gap);
            any = true;
        }
        for pair in f.grid.chunks(2) {
            y += if any { s.row_gap } else { 0 };
            let ends = pair.iter().zip([left, right]).map(|(row, (l, r))| self.row(size, row, l, r, y));
            y = ends.max().unwrap_or(y);
            any = true;
        }
        if f.graph {
            y += if any { s.graph_above } else { 0 };
            self.out.push(Draw::Graph { x: left.0, y, w: right.1 - left.0, h: s.graph_h });
            y += s.graph_h;
        }
        y
    }

    // ---- tiles ----

    /// A label line over a value line, two tiles to a row, transparent gaps between them.
    fn tiles(&mut self, blocks: &[Block], min_width: i32) -> (i32, i32) {
        let base = &self.sizes[BASE];
        let gap = base.tile_gap;
        let readings: Vec<_> = blocks.iter().filter(|b| b.place != Place::Status).flat_map(|b| &b.rows).collect();
        let fps_only = readings.len() == 1 && readings[0].is(Item::Fps);
        let (mut col, mut full) = (0, min_width);
        for block in blocks.iter().filter(|b| b.place != Place::Status) {
            let s = self.size(block.place).1;
            let label = |text: &str| s.width(Face::TileLabel, text);
            let mut one = s.width(Face::Value, WIDE_FRAME).max(label("FRAME TIME"));
            let mut both = 0;
            for row in block.rows.iter().filter(|r| is_on_tile(block.place, r)) {
                let value = |most: &str| value_width(s, &row.value, Face::Value).min(s.width(Face::Value, most));
                if row.kind == Kind::Graph {
                    both = both.max(9 * s.em);
                } else if block.place == Place::Game {
                    both = both.max(s.width(Face::Label, row.label) + s.gap + value("3840×2160 · 3840"));
                } else if row.is(Item::Fps) {
                    let face = if fps_only { Face::Large } else { Face::Hero };
                    one = one.max(value_width(s, &row.value, face)).max(s.width(face, WIDE_FPS));
                } else {
                    one = one.max(label(row.label)).max(value(WIDE_SIZE));
                }
            }
            if matches!(block.place, Place::Gpu | Place::Cpu) {
                both = both.max(s.width(Face::Title, &block.title));
            }
            col = col.max(one + s.tile_pad_x * 2);
            full = full.max(both + s.tile_pad_x * 2);
        }
        if col == 0 {
            col = base.width(Face::Value, WIDE_FRAME) + base.tile_pad_x * 2;
        }
        if fps_only {
            full = full.max(col);
        } else {
            col = (full.max(col * 2 + gap) - gap) / 2;
            full = col * 2 + gap;
        }
        let grid = Grid { col, full, gap, fps_only };
        let mut y = 0;
        for block in blocks {
            // Every part of a group leaves its gap below it.
            y = match block.place {
                Place::Status => self.notice_tile(block, &grid, y),
                Place::Game => self.game_tile(block, &grid, y),
                _ => self.group_tiles(block, &grid, y),
            };
        }
        (full, (y - gap).max(0))
    }

    fn notice_tile(&mut self, block: &Block, grid: &Grid, top: i32) -> i32 {
        let (size, s) = self.size(block.place);
        let mut y = top + s.tile_pad_y;
        for (i, row) in block.rows.iter().enumerate() {
            y += if i > 0 { s.row_gap } else { 0 };
            for line in wrap(&row.value, grid.full - s.tile_pad_x * 2, row.lines, &|t| s.width(Face::Value, t)) {
                self.text(size, Face::Value, s.tile_pad_x, y + s.ascent, row.color, &line);
                y += s.line_h;
            }
        }
        y += s.tile_pad_y;
        self.card(0, top, grid.full, y - top, self.look.card);
        y + grid.gap
    }

    /// The game's rows on one tile; empty readings are left out.
    fn game_tile(&mut self, block: &Block, grid: &Grid, top: i32) -> i32 {
        let (size, s) = self.size(block.place);
        let rows: Vec<_> = block.rows.iter().filter(|r| is_on_tile(block.place, r)).collect();
        if rows.is_empty() {
            return top;
        }
        let mut y = top + s.tile_pad_y;
        self.tile_label(size, s.tile_pad_x, y, "GAME", self.look.tile_label);
        y += s.tile_label_h + s.tile_label_gap;
        for (i, row) in rows.into_iter().enumerate() {
            // One line each, but no part of the upscaler is cut.
            let lines = if row.is(Item::Upscaler) || row.kind == Kind::Preset { 2 } else { 1 };
            let row = Row { lines, ..row.clone() };
            y = self.row(size, &row, s.tile_pad_x, grid.full - s.tile_pad_x, y + if i > 0 { s.row_gap } else { 0 });
        }
        y += s.tile_pad_y;
        self.card(0, top, grid.full, y - top, self.look.card);
        y + grid.gap
    }

    fn tile_label(&mut self, size: usize, x: i32, y: i32, text: &str, color: u32) -> i32 {
        let ascent = self.sizes[size].tile_label_ascent;
        self.text(size, Face::TileLabel, x, y + ascent, color, text)
    }

    fn reading_tile(&mut self, size: usize, row: &Row, x: i32, y: i32, w: i32) {
        let s = &self.sizes[size];
        let left = x + s.tile_pad_x;
        self.card(x, y, w, s.tile_h(), self.look.card);
        self.tile_label(size, left, y + s.tile_pad_y, row.label, self.look.tile_label);
        let baseline = y + s.tile_pad_y + s.tile_label_h + s.tile_label_gap + s.ascent;
        let (needed, room) = (value_width(s, &row.value, Face::Value), w - s.tile_pad_x * 2);
        if needed <= room {
            self.value(size, left + needed, baseline, row, Face::Value);
        } else if let Some(line) = wrap(&row.value, room, 1, &|t| s.width(Face::Value, t)).first() {
            self.text(size, Face::Value, left, baseline, row.color, line);
        }
    }

    fn group_tiles(&mut self, block: &Block, grid: &Grid, mut y: i32) -> i32 {
        let look = self.look;
        let (size, s) = self.size(block.place);
        if matches!(block.place, Place::Gpu | Place::Cpu) && !block.title.is_empty() {
            // The device's name on a slim tile of its own.
            let h = s.title_h + s.tile_pad_y * 12 / 10;
            self.card(0, y, grid.full, h, look.card);
            let color = look.title_of(block.place, look.accent);
            let baseline = y + (h - s.title_h) / 2 + s.title_ascent;
            self.text(size, Face::Title, s.tile_pad_x, baseline, color, &block.title);
            y += h + grid.gap;
        }
        let f = FrameRows::new(block);
        if let Some(fps) = f.fps {
            y = self.fps_tile(size, fps, &f.beside, grid, y);
        }
        for pair in f.grid.chunks(2) {
            for (i, row) in pair.iter().enumerate() {
                let w = if pair.len() == 2 { grid.col } else { grid.full };
                self.reading_tile(size, row, i as i32 * (grid.col + grid.gap), y, w);
            }
            y += s.tile_h() + grid.gap;
        }
        if f.graph { self.graph_tile(size, grid, y) } else { y }
    }

    fn fps_tile(&mut self, size: usize, fps: &Row, beside: &[&Row], grid: &Grid, y: i32) -> i32 {
        let s = &self.sizes[size];
        let descent = s.line_h - s.ascent;
        // Two tiles tall; one when nothing sits beside it.
        let (w, h) = match beside.is_empty() {
            _ if grid.fps_only => {
                (grid.full, s.tile_pad_y * 2 + s.tile_label_h + s.tile_label_gap + s.line_h * 17 / 10)
            }
            true => (grid.full, s.tile_h()),
            false => (grid.col, s.tile_h() * 2 + grid.gap),
        };
        self.card(0, y, w, h, self.look.hero);
        self.tile_label(size, s.tile_pad_x, y + s.tile_pad_y, fps.label, self.look.accent);
        let bottom = y + h - s.tile_pad_y;
        if beside.is_empty() {
            let (face, baseline) = match grid.fps_only {
                true => (Face::Large, bottom - descent * 17 / 10),
                false => (Face::Value, bottom - descent),
            };
            self.value(size, s.tile_pad_x + value_width(s, &fps.value, face), baseline, fps, face);
        } else {
            // In the middle of the space under the label, by the digits' real height.
            let below = y + s.tile_pad_y + s.tile_label_h;
            let number = value_width(s, &fps.value, Face::Hero);
            let right = w - s.tile_pad_x.max((w - number) / 2);
            self.value(size, right, below + (bottom - below + s.hero_cap) / 2, fps, Face::Hero);
        }
        for (i, row) in beside.iter().enumerate() {
            self.reading_tile(size, row, grid.col + grid.gap, y + i as i32 * (s.tile_h() + grid.gap), grid.col);
        }
        y + h + grid.gap
    }

    /// The graph under the names of its two lines: the target, dashed, and where a frame counts as a stutter.
    fn graph_tile(&mut self, size: usize, grid: &Grid, top: i32) -> i32 {
        let s = &self.sizes[size];
        let (left, right) = (s.tile_pad_x, grid.full - s.tile_pad_x);
        let (swatch, near, thick) = (s.em * 12 / 10, s.em * 3 / 10, (s.em / 10).max(2));
        let ms = |ms: f64| if ms >= 100.0 { format!(" {ms:.0}") } else { format!(" {ms:.1}") };
        let times = [ms(self.target_ms), ms(self.target_ms * osd::STUTTER_RATIO)];
        let named = |unit: &str| [format!("TARGET{}{unit}", times[0]), format!("STUTTER{}{unit}", times[1])];
        let names = ["TARGET".to_owned(), "STUTTER".to_owned()];
        let fits = |texts: &[String; 2]| {
            let words: i32 = texts.iter().map(|t| s.width(Face::TileLabel, t)).sum();
            (swatch + near) * 2 + s.em + words <= right - left
        };
        // Narrower: without "ms", then the names alone.
        let [target, stutter] = [named(" ms"), named("")].into_iter().find(fits).unwrap_or(names);
        let mut y = top + s.tile_pad_y;
        let mark = y + s.tile_label_ascent * 6 / 10 - thick / 2;
        for x in (left..left + swatch).step_by(thick as usize * 3) {
            let w = (thick * 2).min(left + swatch - x);
            self.out.push(Draw::Card { x, y: mark, w, h: thick, fill: LABEL, solid: true });
        }
        self.tile_label(size, left + swatch + near, y, &target, self.look.tile_label);
        let at = right - s.width(Face::TileLabel, &stutter);
        self.tile_label(size, at, y, &stutter, WARNING);
        self.out.push(Draw::Card { x: at - near - swatch, y: mark, w: swatch, h: thick, fill: WARNING, solid: true });
        y += s.tile_label_h + s.tile_label_gap + s.em * 15 / 100;
        self.out.push(Draw::Graph { x: left, y, w: right - left, h: s.graph_h });
        y += s.graph_h + s.tile_pad_y;
        self.card(0, top, grid.full, y - top, self.look.card);
        y + grid.gap
    }
}

/// Space around a card's text and around the cards.
struct Pads {
    panel: (i32, i32),
    card: (i32, i32),
    between: i32,
}

struct Grid {
    col: i32,
    full: i32,
    gap: i32,
    fps_only: bool,
}

/// The rows of a group as two columns and tiles place them: the large FPS, what is beside it, the rest, the graph.
struct FrameRows<'a> {
    block: &'a Block,
    fps: Option<&'a Row>,
    beside: Vec<&'a Row>,
    grid: Vec<&'a Row>,
    graph: bool,
}

impl<'a> FrameRows<'a> {
    fn new(block: &'a Block) -> Self {
        let fps = block.rows.iter().find(|r| r.is(Item::Fps));
        let rest = block.rows.iter().filter(|r| r.is_reading() && !r.is(Item::Fps));
        let (beside, grid) = rest.partition(|r| fps.is_some() && (r.is(Item::Low1) || r.is(Item::FrameTime)));
        Self { block, fps, beside, grid, graph: block.rows.iter().any(|r| r.kind == Kind::Graph) }
    }
}

fn is_on_tile(place: Place, row: &Row) -> bool {
    !(place == Place::Game && row.value == NONE)
}

/// Notices and time share the card of the group before them when neither has a title.
fn grouped<'a>(blocks: &[&'a Block]) -> Vec<Vec<&'a Block>> {
    let joins = |a: &Block, b: &Block| a.title.is_empty() && b.title.is_empty() && b.place.group() == Group::Status;
    blocks.chunk_by(|a, b| joins(a, b)).map(<[_]>::to_vec).collect()
}

/// A value's runs, each with its font and the space before it.
fn placed_runs<'t>(s: &Sizes, value: &'t str, face: Face) -> Vec<(Run<'t>, Face, i32)> {
    let mut after_separator = false;
    let place = |run: Run<'t>| {
        let muted = !matches!(run.part, Part::Value | Part::Second);
        let gap = match run.part {
            Part::Unit => s.thin,
            Part::Separator => s.sep_gap,
            _ if after_separator => s.sep_gap,
            _ => 0,
        };
        after_separator = run.part == Part::Separator;
        (run, if muted { Face::Label } else { face }, gap)
    };
    runs(value).into_iter().map(place).collect()
}

fn value_width(s: &Sizes, value: &str, face: Face) -> i32 {
    placed_runs(s, value, face).iter().map(|(run, face, gap)| gap + s.width(*face, run.text)).sum()
}

/// The color a text is really drawn in.
pub fn shown_color(look: &Look, color: u32) -> u32 {
    let color = match color {
        // Without a background, labels and titles are a step brighter.
        LABEL if look.opacity == 0 => 0xE2E6EC,
        TITLE if look.opacity == 0 => 0xC3CAD4,
        _ => color,
    };
    if look.mono && !look.brands.contains(&Some(color)) { mono(color) } else { color }
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::overlay_rows::{DANGER, TEXT};

    #[test]
    fn mono_keeps_only_warnings_in_color() {
        assert_eq!((mono(WARNING), mono(DANGER)), (WARNING, DANGER));
        for color in [TEXT, LABEL, 0x47C978, 0x4AA6FF] {
            let [_, r, g, b] = mono(color).to_be_bytes();
            assert!(r == g && g == b);
        }
    }

    #[test]
    fn the_width_shrinks_only_after_a_while() {
        let mut s = Steady::default();
        assert_eq!(s.width(100, true, 0), 100);
        assert_eq!(s.width(80, false, 4000), 100);
        assert_eq!(s.width(110, false, 4500), 110);
        assert_eq!(s.width(80, false, 9000), 110);
        assert_eq!(s.width(80, false, 9501), 80);
        assert_eq!(s.width(60, true, 9502), 60);
    }
}
