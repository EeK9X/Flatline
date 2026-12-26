//! The Overlay tab: where the overlay is, how it looks and what it shows.

use crate::app::Flatline;
use crate::form::{Form, Shown, button};
use appkit::canvas::{Canvas as _, Font, LEFT};
use appkit::geom::{Rect, rect};
use appkit::ui::{Drag, Id, Ui};
use flatline_core::latency::Metric;
use flatline_core::osd::{self, Design, Group, HwTitle, Item, Preset, Theme};
use flatline_core::settings::{Corner, Settings};
use windows::Win32::UI::Input::KeyboardAndMouse::{VK_DOWN, VK_UP};

const CORNER: Id = 200;
const MARGIN: Id = 204;
const SPAN: Id = 205;
const RATE: Id = 210;
const OLED: Id = 215;
const DESIGN: Id = 216;
// A list takes as many numbers as it has lines.
const COLORS: Id = 360;
const CARDS: Id = 219;
const TITLES: Id = 375;
const BRAND: Id = 221;
const COLUMNS: Id = 222;
const TEXT: Id = 224;
const BACKGROUND: Id = 225;
const FPS_SIZE: Id = 226;
const COMPACT: Id = 228;
const PRESET: Id = 230;
const RESET: Id = 234;
const ITEM: Id = 240;
const GROUP: Id = 330;
const SCALE: Id = 340;
const GRIP: Id = 350;
const LATENCY: Id = 310;
const INPUT: Id = 320;
pub const SCROLL: Id = 399;

const SPANS: [i32; 3] = [5, 10, 20];
const CORNERS: [Corner; 4] = [Corner::TopLeft, Corner::TopRight, Corner::BottomLeft, Corner::BottomRight];
const LABELS: [&str; 9] =
    ["Corner", "Margin", "Graph span", "Updates", "Background", "FPS number", "Text size", "Layout", "Titles"];

impl Flatline {
    pub fn overlay_tab(&mut self, ui: &mut Ui, area: Rect) {
        let config = self.shared.config();
        let mut set = config.set.clone();
        ui.scroll(SCROLL, area, |ui, page| {
            let mut f = Form::new(ui, Rect { w: page.w - 12.0, ..page }, &LABELS);
            self.place(ui, &mut f, &mut set);
            f.space(16.0);
            self.appearance(ui, &mut f, &mut set);
            f.space(16.0);
            self.items(ui, &mut f, &mut set);
            f.height()
        });
        if set != config.set {
            self.change(|c| c.set = set);
        }
    }

    /// The same for every item set.
    fn place(&self, ui: &mut Ui, f: &mut Form, set: &mut Settings) {
        let r = f.label(ui, "Corner");
        f.space(24.0);
        for (i, corner) in CORNERS.into_iter().enumerate() {
            let (right, bottom) = (i % 2 == 1, i / 2 == 1);
            let b = rect(r.x + if right { 48.0 } else { 0.0 }, r.y + if bottom { 28.0 } else { 0.0 }, 42.0, 24.0);
            if corner_button(ui, CORNER + i as Id, b, set.corner == corner, right, bottom) {
                set.corner = corner;
            }
            ui.tip(["Top left", "Top right", "Bottom left", "Bottom right"][i]);
        }
        let shown = format!("{} px", set.margin);
        if let Some(v) = f.slider(ui, MARGIN, "Margin", (0, 64), 2, Shown(set.margin, &shown)) {
            set.margin = v;
        }
        ui.tip("Distance from the screen edge.");
        let now = SPANS.iter().position(|s| *s == set.graph_span).unwrap_or(1);
        if let Some(i) = f.choice(ui, SPAN, "Graph span", &["5 s", "10 s", "20 s"], now) {
            set.graph_span = SPANS[i];
        }
        if let Some(i) = f.choice(ui, RATE, "Updates", &osd::RATES.map(|r| r.0), set.rate) {
            set.rate = i;
        }
        f.note(ui, "Each update adds a little GPU work to the game. Fewer updates keep frame times flatter.");
        if f.check(ui, OLED, "OLED care: shift 1 px every 3 min", set.oled_shift) {
            set.oled_shift ^= true;
        }

        if let Some(i) = f.choice(ui, DESIGN, "Style", &["Classic", "Tiles"], set.design as usize) {
            set.design = [Design::Classic, Design::Tiles][i];
        }
        let names = Theme::ALL.map(Theme::name);
        let classic = set.design == Design::Classic;
        if classic {
            let names: Vec<&str> = ["Original"].into_iter().chain(names).collect();
            let now = set.classic_theme.map_or(0, |t| t as usize + 1);
            if let Some(i) = f.list(ui, COLORS, "Colors", &names, now) {
                set.classic_theme = i.checked_sub(1).map(|i| Theme::ALL[i]);
            }
        } else if let Some(i) = f.list(ui, COLORS, "Colors", &names, set.tile_theme as usize) {
            set.tile_theme = Theme::ALL[i];
        }
        ui.tip("Original: slate gray with a blue graph.\nMono: grays only, no color except amber and red warnings.");
        // Tiles never have a panel.
        if classic && f.check(ui, CARDS, "Cards only, no panel", set.cards_only) {
            set.cards_only ^= true;
        }
        if let Some(i) = f.list(ui, TITLES, "Titles", &HwTitle::ALL.map(HwTitle::name), set.hw_title as usize) {
            set.hw_title = HwTitle::ALL[i];
        }
        ui.tip(
            "Automatic shows:\n\u{2022} GPU and CPU in one column.\n\u{2022} The model name in two columns.\n\u{2022} Both in Tiles.",
        );
        if f.check(ui, BRAND, "Vendor colors in GPU and CPU titles", set.brand_colors) {
            set.brand_colors ^= true;
        }
    }

    /// Kept for each item set.
    fn appearance(&self, ui: &mut Ui, f: &mut Form, set: &mut Settings) {
        f.heading(ui, &format!("Appearance: {}", set.preset().name()));
        let mut style = set.style();
        if let Some(i) = f.choice(ui, COLUMNS, "Layout", &["One column", "Two columns"], style.two_columns.into()) {
            style.two_columns = i == 1;
        }
        let shown = format!("{} pt", style.pt);
        if let Some(v) = f.slider(ui, TEXT, "Text size", (8, 24), 1, Shown(style.pt, &shown)) {
            style.pt = v;
        }
        let shown = format!("{}%", style.opacity_pct);
        if let Some(v) = f.slider(ui, BACKGROUND, "Background", (0, 100), 5, Shown(style.opacity_pct, &shown)) {
            style.opacity_pct = v;
        }
        ui.tip("Background opacity.");
        let columns = style.two_columns;
        *set.style_mut() = style;
        // The FPS number has one size in two columns and on tiles.
        if set.design == Design::Classic && !columns {
            let large = set.fps_large_mut();
            if let Some(i) = f.choice(ui, FPS_SIZE, "FPS number", &["Regular", "Large"], (*large).into()) {
                *large = i == 1;
            }
        }
        if set.design == Design::Classic {
            let compact = if columns { &mut set.compact_two } else { &mut set.compact_one };
            if f.check(ui, COMPACT, "Compact rows", *compact) {
                *compact ^= true;
            }
            ui.tip("Pairs share a line when they fit.");
        }
        if self.shared.live().overlay_too_tall {
            let warning = ui.colors().warning;
            f.colored(ui, "The overlay is taller than the screen. Turn on Compact rows or hide items.", warning);
        }
    }

    fn items(&mut self, ui: &mut Ui, f: &mut Form, set: &mut Settings) {
        f.heading(ui, "Show in overlay");
        let r = f.row(32.0);
        let names = Preset::BUTTONS.map(Preset::name);
        let now = Preset::BUTTONS.iter().position(|p| *p == set.preset()).unwrap_or(names.len());
        if let Some(i) = ui.segmented(PRESET, r, &names, now) {
            set.items = Preset::BUTTONS[i].mask();
        }
        let mut tops = [0.0; 6];
        for slot in 0..set.order.len() {
            tops[slot] = f.y;
            self.group(ui, f, set, slot);
        }
        tops[set.order.len()] = f.y;
        self.group_tops = tops;
        f.space(12.0);
        if f.buttons(ui, &[button(RESET, "Reset to defaults", "The default items and appearance. The corner stays.")])
            .is_some()
        {
            reset(set);
        }
    }

    fn group(&mut self, ui: &mut Ui, f: &mut Form, set: &mut Settings, slot: usize) {
        let group = set.order[slot];
        let g = group as Id;
        let p = ui.colors();
        f.space(4.0);
        ui.divider(f.x, f.y, f.w);
        f.space(9.0);

        // The group's own box: on, off, or a dash for some.
        let (all, shown) = (group.all_box(), set.items & group.mask());
        let state = if shown == 0 { Some(false) } else { (shown & all == all).then_some(true) };
        let head = f.row(24.0);
        let name = rect(head.x, head.y, ui.c.text_width(group.name(), Font::Bold) + 36.0, head.h);
        if ui.click(GROUP + g, name) {
            set.items = if state == Some(true) { set.items & !group.mask() } else { set.items | all };
        }
        ui.row_check(rect(name.x - 7.0, name.y, name.w, name.h), state);
        ui.text(group.name(), rect(name.x + 28.0, name.y, name.w, name.h), Font::Bold, p.text, LEFT);
        ui.ring(GROUP + g, name, 6.0);
        if group == Group::Gpu {
            ui.tip("All except power and voltage.");
        }
        self.grip(ui, rect(head.right() - 32.0, head.y - 4.0, 32.0, 32.0), set, slot);

        f.indented(28.0, |f| {
            let scale = &mut set.group_scale[group as usize];
            let shown = format!("{scale}%");
            let range = (*osd::GROUP_SCALE.start(), *osd::GROUP_SCALE.end());
            if let Some(v) = f.slider(ui, SCALE + g, "Size", range, osd::GROUP_SCALE_STEP, Shown(*scale, &shown)) {
                *scale = v;
            }
            let items = group.items();
            let rows = items.len().div_ceil(2);
            let area = f.row(rows as f32 * 28.0 - 4.0);
            for (i, item) in items.iter().enumerate() {
                let c = area.column(i / rows, 2, 8.0);
                let r = rect(c.x, c.y + (i % rows) as f32 * 28.0, c.w, 24.0);
                if ui.check(ITEM + *item as Id, r, item.name(), Some(item.shown_in(set.items))) {
                    set.items ^= item.bit();
                }
                let tip = self.item_tip(*item);
                if !tip.is_empty() {
                    ui.tip(&tip);
                }
            }
            if group == Group::Frames && Item::Latency.shown_in(set.items) {
                self.latency(ui, f, set);
            }
        });
    }

    /// Which latencies the overlay's rows show.
    fn latency(&self, ui: &mut Ui, f: &mut Form, set: &mut Settings) {
        f.space(4.0);
        let p = ui.colors();
        let r = f.row(20.0);
        ui.text("Latency shows", r, Font::Body, p.text2, LEFT);
        if f.check(ui, LATENCY, "Automatic", set.latency_rows == 0) {
            set.latency_rows = 0;
        }
        ui.tip(
            "One row with the best reading available:\n\u{2022} PC latency in Reflex games.\n\u{2022} Else input lag, while you move the mouse.\n\u{2022} Else render lag (always available).",
        );
        for metric in Metric::ALL {
            let bit = 1 << metric as u32;
            if f.check(ui, LATENCY + 1 + metric as Id, metric.name(), set.latency_rows & bit != 0) {
                set.latency_rows ^= bit;
            }
            ui.tip(&if metric == Metric::Pc { self.pc_latency_tip() } else { metric.tip().to_owned() });
        }
        if f.check(ui, INPUT, "Measure input (for PC latency, input and click lag)", set.latency_input) {
            set.latency_input ^= true;
        }
        ui.tip(
            "Needed only for PC latency, input lag and click lag.\nRender lag and display wait (and Automatic's render lag) work without it.",
        );
    }

    /// The handle that moves a group up or down: drag it, or hold Alt and press the arrow keys.
    fn grip(&mut self, ui: &mut Ui, r: Rect, set: &mut Settings, slot: usize) {
        let id = GRIP + set.order[slot] as Id;
        match ui.drag(id, r) {
            Some(Drag::Start | Drag::Move) => {
                // Past the middle of the group above or below, the two change places.
                let tops = self.group_tops;
                let middle = |slot: usize| (tops[slot] + tops[slot + 1]) / 2.0;
                if let Some((_, y)) = ui.pointer_at() {
                    if slot > 0 && y < middle(slot - 1) {
                        set.order.swap(slot, slot - 1);
                    } else if slot + 1 < set.order.len() && y > middle(slot + 1) {
                        set.order.swap(slot, slot + 1);
                    }
                }
            }
            Some(Drag::End) | None => {}
        }
        let p = ui.colors();
        let ink = if ui.hovered(id) || ui.active() == id { p.text } else { p.control };
        for i in 0..3 {
            ui.c.fill_round(rect(r.x + 9.0, r.y + 10.0 + i as f32 * 5.0, 14.0, 2.0), 1.0, ink);
        }
        ui.ring(id, r, 6.0);
        ui.tip("Drag to move, or Alt+Up and Alt+Down.");
    }

    /// Alt+Up and Alt+Down on a group's handle. True when it was that.
    pub fn move_group(&mut self, focus: Id, vk: u16) -> bool {
        let up = match vk {
            v if v == VK_UP.0 => true,
            v if v == VK_DOWN.0 => false,
            _ => return false,
        };
        let Some(group) = focus.checked_sub(GRIP).filter(|g| *g < 5) else { return false };
        self.change(|c| {
            let order = &mut c.set.order;
            let Some(at) = order.iter().position(|g| *g as Id == group) else { return };
            let to = if up { at.saturating_sub(1) } else { (at + 1).min(order.len() - 1) };
            order.swap(at, to);
        });
        true
    }

    fn item_tip(&self, item: Item) -> String {
        match item {
            Item::GpuPower | Item::GpuVoltage => "Can cause stutter on some drivers.".into(),
            Item::CpuTemp => "Motherboard sensor. Often not the CPU core temperature.".into(),
            Item::RealFps => self.frame_gen_tip().into(),
            Item::Latency => "Latency rows: Automatic, or the readings you tick under Latency shows.".into(),
            Item::CpuUsage => "Whole CPU.".into(),
            Item::Warnings => "Lower display mode, window size mismatch, anti-cheat, RTSS and similar tools.".into(),
            Item::Notices => "Shows briefly after a report is saved.".into(),
            _ => String::new(),
        }
    }
}

/// The default items and looks; where the overlay is and what is not about looks stays.
fn reset(set: &mut Settings) {
    let d = Settings::default();
    *set = Settings {
        items: d.items,
        styles: d.styles,
        compact_one: d.compact_one,
        compact_two: d.compact_two,
        fps_large: d.fps_large,
        fps_only_large: d.fps_only_large,
        order: d.order,
        group_scale: d.group_scale,
        design: d.design,
        tile_theme: d.tile_theme,
        classic_theme: d.classic_theme,
        cards_only: d.cards_only,
        hw_title: d.hw_title,
        brand_colors: d.brand_colors,
        latency_rows: d.latency_rows,
        ..set.clone()
    };
}

/// A small screen with a dot where the overlay goes.
fn corner_button(ui: &mut Ui, id: Id, r: Rect, on: bool, right: bool, bottom: bool) -> bool {
    let hit = ui.click(id, r);
    let p = ui.colors();
    let hot = ui.hovered(id);
    ui.c.fill_round(
        r,
        5.0,
        if on {
            p.accent
        } else if hot {
            p.surface3
        } else {
            p.surface2
        },
    );
    if !on {
        ui.c.stroke_round(r, 5.0, p.control, 1.0);
    }
    let x = if right { r.right() - 14.0 } else { r.x + 5.0 };
    let y = if bottom { r.bottom() - 11.0 } else { r.y + 5.0 };
    ui.c.fill_round(rect(x, y, 9.0, 6.0), 1.0, if on { p.on_accent } else { p.text2 });
    ui.ring(id, r, 5.0);
    hit
}
