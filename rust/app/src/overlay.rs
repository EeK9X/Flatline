//! The in-game overlay: a click-through window on top of the game.
//!
//! `overlay_rows` says what it shows, `overlay_layout` where, `overlay_draw` paints it. This puts the picture on
//! screen, up to ten times a second beside a game, so it does nothing while nothing changed.

use crate::live::Live;
use crate::overlay_draw::{Canvas, Dc, Graph, Sizes, mul_div};
use crate::overlay_layout::{AllSizes, Layout, Look, Steady, layout, notice_width};
use crate::overlay_rows::{self as rows, Block, Here};
use crate::shared::Config;
use crate::win::{self, Monitor};
use appkit::sys::{from_wide, instance, ticks};
use flatline_core::frames::Frame;
use flatline_core::osd::{self, GROUP_SCALE};
use flatline_core::settings::{Corner, Settings};
use std::ptr::null;
use std::rc::Rc;
use std::sync::{Arc, OnceLock};
use windows::Win32::Foundation::*;
use windows::Win32::Globalization::{GetTimeFormatEx, TIME_NOSECONDS};
use windows::Win32::Graphics::Gdi::{AC_SRC_ALPHA, AC_SRC_OVER, BLENDFUNCTION, HMONITOR};
use windows::Win32::System::Performance::QueryPerformanceCounter;
use windows::Win32::UI::WindowsAndMessaging::*;
use windows::core::{PCWSTR, w};

/// Why the overlay is on screen.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum Show {
    /// Over the game in front.
    Game,
    /// The Overlay tab is open: on the display Flatline's window is on (an HMONITOR), with sample values where nothing
    /// is measured.
    Preview(isize),
    /// Only `Live::notice`.
    Notice,
    Hidden,
}

#[derive(Default)]
pub struct Overlay {
    /// More rows than fit on the display.
    pub too_tall: bool,
    /// How often it was drawn, and the time that took in ticks of the performance counter.
    pub draws: u64,
    pub draw_ticks: u64,
    window: Option<Window>,
    painter: Painter,
    placed: Option<POINT>,
    raised_at: u64,
}

impl Overlay {
    /// Draws it again. Called on the engine's thread, up to ten times a second.
    pub fn draw(&mut self, live: &Live, config: &Config, show: Show) {
        let start = counter();
        let own_plane = live.in_front && live.game.as_ref().is_some_and(|g| g.model.contains("Independent"));
        if self.update(live, config, show).is_none() {
            self.hide(own_plane);
        }
        self.draw_ticks += counter().saturating_sub(start);
    }

    /// None: there is nothing to show.
    fn update(&mut self, live: &Live, config: &Config, show: Show) -> Option<()> {
        let sampled;
        let (live, handle) = match show {
            Show::Hidden => return None,
            Show::Notice if live.notice.is_empty() => return None,
            Show::Notice if live.notice_monitor != 0 => (live, live.notice_monitor),
            Show::Notice | Show::Game => (live, live.game.as_ref().map_or(0, |g| g.monitor)),
            Show::Preview(monitor) => {
                sampled = rows::with_samples(live);
                (&sampled, monitor)
            }
        };
        let monitor = monitor_or_primary(handle)?;
        let clock = if osd::Item::Clock.shown_in(config.set.items) { clock_text() } else { String::new() };
        let now = ticks();
        let here = Here { clock: &clock, cpu: cpu_name(), now };
        let notice = show == Show::Notice;
        let blocks = if notice { rows::notice_only(&live.notice) } else { rows::build(live, config, &here) };
        if blocks.is_empty() {
            return None;
        }
        let scene = Scene {
            blocks,
            notice,
            set: config.set.clone(),
            dpi: win::monitor_dpi(monitor.handle) as i32,
            gpu: live.sensors.gpu_name.clone(),
            graph: live.measured.graph.clone(),
            frequency: live.measured.frequency,
            target_ms: rows::graph_target_ms(live, config),
        };
        let change = self.painter.paint(scene, rows::two_columns(config), here.cpu, now)?;
        let canvas = self.painter.canvas.as_ref()?;
        let margin = mul_div(config.set.margin, win::monitor_dpi(monitor.handle) as i32, 96);
        let a = monitor.area;
        self.too_tall = canvas.h + margin * 2 > a.bottom - a.top;
        let shift =
            if config.set.oled_shift { osd::orbit_offset(osd::ORBIT_SECONDS, osd::ORBIT_RADIUS, now) } else { (0, 0) };
        let at = place(&config.set, &a, (canvas.w, canvas.h), margin, shift);

        if self.window.is_none() {
            self.window = Window::new();
        }
        let window = self.window.as_ref()?;
        let moved = self.placed != Some(at);
        let visible = window.is_visible();
        self.draws += u64::from(change != Change::None);
        // Only the changed part goes to the compositor.
        match change {
            Change::Part(r) if visible && !moved => window.show(canvas, at, Some(&r)),
            Change::None if visible && !moved => {}
            _ => window.show(canvas, at, None),
        }
        if osd::needs_raise(moved, visible, window.is_on_top(), now.saturating_sub(self.raised_at)) {
            window.raise(visible);
            self.raised_at = now;
        }
        self.placed = Some(at);
        Some(())
    }

    /// Over a game on a display plane of its own the window is emptied instead: taking it away makes Windows arrange
    /// the planes anew, which costs the game a second or two of shown frames.
    fn hide(&mut self, own_plane: bool) {
        self.too_tall = false;
        let Some(window) = self.window.as_ref().filter(|w| w.is_visible()) else { return };
        if own_plane && let (Some(canvas), Some(at)) = (self.painter.canvas.as_mut(), self.placed) {
            if canvas.clear() {
                window.show(canvas, at, None);
            }
            self.painter.last = None;
            return;
        }
        window.hide();
        self.painter.canvas = None;
        self.painter.last = None;
        self.placed = None;
    }
}

fn counter() -> u64 {
    let mut now = 0;
    // SAFETY: writes one number.
    unsafe { _ = QueryPerformanceCounter(&mut now) };
    now as u64
}

/// "20:15" or "8:15 PM", as the user's Windows writes it.
fn clock_text() -> String {
    let mut text = [0; 64];
    // SAFETY: writes no more than the buffer holds; the names are the user's own settings.
    unsafe { GetTimeFormatEx(PCWSTR::null(), TIME_NOSECONDS, None, PCWSTR::null(), Some(&mut text)) };
    from_wide(&text)
}

fn cpu_name() -> &'static str {
    static NAME: OnceLock<String> = OnceLock::new();
    let read = || win::machine_text("HARDWARE\\DESCRIPTION\\System\\CentralProcessor\\0", "ProcessorNameString");
    NAME.get_or_init(|| read().unwrap_or_default().trim().to_owned())
}

fn monitor_or_primary(handle: isize) -> Option<Monitor> {
    let given = if handle != 0 { win::monitor(HMONITOR(handle as *mut _)) } else { None };
    given.or_else(|| win::monitors().into_iter().find(|m| m.primary))
}

/// The corner the overlay sits in; `shift` always moves it away from the screen's edge.
fn place(set: &Settings, area: &RECT, size: (i32, i32), margin: i32, shift: (i32, i32)) -> POINT {
    let right = matches!(set.corner, Corner::TopRight | Corner::BottomRight);
    let bottom = matches!(set.corner, Corner::BottomLeft | Corner::BottomRight);
    POINT {
        x: if right { area.right - size.0 - margin - shift.0 } else { area.left + margin + shift.0 },
        y: if bottom { area.bottom - size.1 - margin - shift.1 } else { area.top + margin + shift.1 },
    }
}

/// Everything the picture depends on.
struct Scene {
    blocks: Vec<Block>,
    notice: bool,
    set: Settings,
    dpi: i32,
    gpu: String,
    graph: Arc<Vec<Frame>>,
    frequency: u64,
    target_ms: f64,
}

impl Scene {
    fn has_graph(&self) -> bool {
        self.blocks.iter().flat_map(|b| &b.rows).any(|r| r.kind == rows::Kind::Graph)
    }

    fn same_look(&self, other: &Scene) -> bool {
        self.dpi == other.dpi && self.notice == other.notice && self.gpu == other.gpu && self.set == other.set
    }

    fn same_graph(&self, other: &Scene) -> bool {
        !self.has_graph() || Arc::ptr_eq(&self.graph, &other.graph) && self.target_ms == other.target_ms
    }
}

#[derive(Clone, Copy, Debug, PartialEq)]
enum Change {
    None,
    Part(RECT),
    All,
}

/// Turns scenes into pictures. Keeps fonts and the picture between draws.
#[derive(Default)]
struct Painter {
    dc: Option<Rc<Dc>>,
    /// By scaling and text size in tenths of a point: only those in use.
    sizes: Vec<((i32, i32), Rc<Sizes>)>,
    canvas: Option<Canvas>,
    steady: Steady,
    /// The picture is narrower than the overlay is kept.
    held: bool,
    last: Option<Scene>,
}

impl Painter {
    /// None: nothing to show, or Windows is out of memory.
    fn paint(&mut self, scene: Scene, two_columns: bool, cpu: &str, now: u64) -> Option<Change> {
        let same_look = self.last.as_ref().is_some_and(|l| l.same_look(&scene));
        let same = same_look && self.last.as_ref().is_some_and(|l| l.blocks == scene.blocks && l.same_graph(&scene));
        if same && self.canvas.is_some() && !(self.held && self.steady.is_over(now)) {
            return Some(Change::None);
        }
        let look = Look::new(&scene.set, &scene.gpu, cpu);
        let sizes = self.sizes_for(&scene.set, scene.dpi);
        let least = match scene.blocks.first().and_then(|b| b.rows.first()) {
            Some(row) if scene.notice => notice_width(&sizes, &row.value),
            _ => 0,
        };
        let lay_out = |least| layout(&look, &sizes, &scene.blocks, two_columns, least, scene.target_ms);
        let mut placed = lay_out(least);
        let steady = self.steady.width(placed.w, !same_look, now);
        self.held = steady > placed.w;
        if self.held {
            placed = lay_out(steady);
        }
        let Layout { draws, w, h } = placed;
        if self.canvas.as_ref().is_none_or(|c| (c.w, c.h) != (w, h)) {
            let dc = self.dc.get_or_insert_with(|| Rc::new(Dc::new()));
            self.canvas = Some(Canvas::new(dc, w, h)?);
        }
        let graph = Graph {
            frames: &scene.graph,
            frequency: scene.frequency,
            span: f64::from(scene.set.graph_span),
            target_ms: scene.target_ms,
        };
        let canvas = self.canvas.as_mut()?;
        let dirty = canvas.paint(&look, &sizes, draws, &graph, scene.dpi, !same_look);
        self.last = Some(scene);
        Some(match dirty {
            None => Change::None,
            Some(r) if (r.right - r.left, r.bottom - r.top) == (w, h) => Change::All,
            Some(r) => Change::Part(r),
        })
    }

    fn sizes_for(&mut self, set: &Settings, dpi: i32) -> AllSizes {
        let dc = self.dc.get_or_insert_with(|| Rc::new(Dc::new())).clone();
        let mut used = Vec::new();
        let base = set.style().pt * 10;
        let all = std::array::from_fn(|i| {
            let percent =
                if i == 0 { 100 } else { set.group_scale[i - 1].clamp(*GROUP_SCALE.start(), *GROUP_SCALE.end()) };
            let key = (dpi, base * percent / 100);
            used.push(key);
            if let Some((_, sizes)) = self.sizes.iter().find(|(k, _)| *k == key) {
                return sizes.clone();
            }
            let sizes = Rc::new(Sizes::new(&dc, dpi, key.1));
            self.sizes.push((key, sizes.clone()));
            sizes
        });
        self.sizes.retain(|(key, _)| used.contains(key));
        all
    }
}

const CLASS: PCWSTR = w!("FlatlineRustOverlay");

struct Window(HWND);

impl Window {
    fn new() -> Option<Self> {
        extern "system" fn answer(w: HWND, message: u32, wp: WPARAM, lp: LPARAM) -> LRESULT {
            // SAFETY: Windows' own answer to everything.
            unsafe { DefWindowProcW(w, message, wp, lp) }
        }
        let class =
            WNDCLASSW { lpfnWndProc: Some(answer), hInstance: instance(), lpszClassName: CLASS, ..Default::default() };
        let style = WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE;
        // SAFETY: the class's texts last as long as the program. Registering it again only fails.
        unsafe {
            RegisterClassW(&class);
            CreateWindowExW(style, CLASS, w!("Flatline"), WS_POPUP, 0, 0, 1, 1, None, None, Some(instance()), None)
        }
        .ok()
        .map(Self)
    }

    fn is_visible(&self) -> bool {
        // SAFETY: asks about our own window.
        unsafe { IsWindowVisible(self.0).as_bool() }
    }

    fn is_on_top(&self) -> bool {
        // SAFETY: as above.
        unsafe { GetWindow(self.0, GW_HWNDPREV).is_err() }
    }

    /// `part`: what changed in it; None: all.
    fn show(&self, canvas: &Canvas, at: POINT, part: Option<&RECT>) {
        let size = SIZE { cx: canvas.w, cy: canvas.h };
        let from = POINT::default();
        let blend = BLENDFUNCTION {
            BlendOp: AC_SRC_OVER as u8,
            SourceConstantAlpha: 255,
            AlphaFormat: AC_SRC_ALPHA as u8,
            ..Default::default()
        };
        canvas.with_picture(|dc| {
            let mut update = UPDATELAYEREDWINDOWINFO {
                cbSize: size_of::<UPDATELAYEREDWINDOWINFO>() as u32,
                pptDst: &at,
                psize: &size,
                hdcSrc: dc,
                pptSrc: &from,
                pblend: &blend,
                dwFlags: ULW_ALPHA,
                prcDirty: part.map_or(null(), |r| r),
                ..Default::default()
            };
            // SAFETY: everything it points to outlives the calls. Where a part isn't taken, all of it is.
            unsafe {
                if !UpdateLayeredWindowIndirect(self.0, &update).as_bool() && part.is_some() {
                    update.prcDirty = null();
                    _ = UpdateLayeredWindowIndirect(self.0, &update);
                }
            }
        });
    }

    fn raise(&self, visible: bool) {
        let flags =
            SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | if visible { Default::default() } else { SWP_SHOWWINDOW };
        // SAFETY: our own window.
        unsafe { _ = SetWindowPos(self.0, Some(HWND_TOPMOST), 0, 0, 0, 0, flags) };
    }

    fn hide(&self) {
        // SAFETY: our own window.
        unsafe { _ = ShowWindow(self.0, SW_HIDE) };
    }
}

impl Drop for Window {
    fn drop(&mut self) {
        // SAFETY: made on this thread, ended only here.
        unsafe { _ = DestroyWindow(self.0) };
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::overlay_layout::Draw;
    use crate::overlay_rows::tests::{HERE, config, sample};
    use flatline_core::osd::{ALL_ITEMS, Design, Preset, Theme};

    fn scene(live: &Live, config: &Config, dpi: i32) -> Scene {
        Scene {
            blocks: rows::build(live, config, &HERE),
            notice: false,
            set: config.set.clone(),
            dpi,
            gpu: live.sensors.gpu_name.clone(),
            graph: live.measured.graph.clone(),
            frequency: live.measured.frequency,
            target_ms: rows::graph_target_ms(live, config),
        }
    }

    fn paint(p: &mut Painter, live: &Live, config: &Config, dpi: i32) -> Change {
        p.paint(scene(live, config, dpi), rows::two_columns(config), HERE.cpu, 0).unwrap()
    }

    fn edge(d: &Draw) -> (i32, i32) {
        match *d {
            Draw::Text { x, baseline, w, .. } => (x + w, baseline),
            Draw::Card { x, y, w, h, .. } | Draw::Graph { x, y, w, h } => (x + w, y + h),
        }
    }

    #[test]
    fn everything_stays_inside_the_picture_and_the_display() {
        let live = sample();
        for (dpi, screen) in [(96, (1920, 1080)), (288, (3840, 2160))] {
            for design in [Design::Classic, Design::Tiles] {
                for two in [false, true] {
                    for preset in Preset::BUTTONS {
                        let mut c = config(preset);
                        c.set.design = design;
                        c.set.style_mut().two_columns = two;
                        let mut p = Painter::default();
                        let sizes = p.sizes_for(&c.set, dpi);
                        let look = Look::new(&c.set, "", "");
                        let blocks = rows::build(&live, &c, &HERE);
                        let l = layout(&look, &sizes, &blocks, rows::two_columns(&c), 0, 7.0);
                        assert!(l.w > 0 && l.h > 0 && l.w + 48 < screen.0 && l.h + 48 * dpi / 96 < screen.1);
                        for d in &l.draws {
                            let (right, bottom) = edge(d);
                            assert!(right <= l.w && bottom <= l.h, "{d:?} in {} x {}", l.w, l.h);
                        }
                    }
                }
            }
        }
    }

    #[test]
    fn nothing_known_still_draws() {
        let mut c = config(Preset::Custom);
        c.set.items = ALL_ITEMS;
        for design in [Design::Classic, Design::Tiles] {
            c.set.design = design;
            assert_eq!(paint(&mut Painter::default(), &Live::default(), &c, 96), Change::All);
        }
        // Only a game's rows, all unknown: no tile is left.
        c.set.items = osd::Group::Game.mask();
        let nothing = scene(&Live::default(), &c, 96);
        assert_eq!(Painter::default().paint(nothing, false, "", 0), None);
    }

    #[test]
    fn unchanged_texts_are_not_drawn_again() {
        let (mut p, mut live, c) = (Painter::default(), sample(), config(Preset::FpsOnly));
        assert_eq!(paint(&mut p, &live, &c, 96), Change::All);
        assert_eq!(paint(&mut p, &live, &c, 96), Change::None);
        live.measured.fast.avg_fps = 137.0;
        assert!(matches!(paint(&mut p, &live, &c, 96), Change::Part(_) | Change::All));
        // The graph alone: only its part.
        let c = config(Preset::Standard);
        assert_eq!(paint(&mut p, &live, &c, 96), Change::All);
        live.measured.graph = Arc::new(live.measured.graph[100..].to_vec());
        let Change::Part(r) = paint(&mut p, &live, &c, 96) else { panic!() };
        assert!(r.top > 0);
    }

    #[test]
    fn redrawing_a_part_gives_the_same_picture_as_drawing_all() {
        for opacity in [0, 70] {
            let (mut p, mut live) = (Painter::default(), sample());
            let mut c = config(Preset::Detailed);
            c.set.style_mut().opacity_pct = opacity;
            paint(&mut p, &live, &c, 144);
            live.measured.fast.avg_fps = 95.0;
            live.sensors.gpu_temp_c = Some(59);
            assert!(matches!(paint(&mut p, &live, &c, 144), Change::Part(_)));
            let mut whole = Painter::default();
            paint(&mut whole, &live, &c, 144);
            assert!(p.canvas.unwrap().picture() == whole.canvas.unwrap().picture());
        }
    }

    #[test]
    fn it_sits_in_its_corner_and_shifts_inward() {
        let area = RECT { left: -1920, top: 0, right: 0, bottom: 1080 };
        let mut set = Settings { corner: Corner::TopLeft, ..Settings::default() };
        assert_eq!(place(&set, &area, (200, 100), 24, (2, 1)), POINT { x: -1894, y: 25 });
        set.corner = Corner::BottomRight;
        assert_eq!(place(&set, &area, (200, 100), 24, (2, 1)), POINT { x: -226, y: 955 });
    }

    #[test]
    fn the_window_shows_hides_and_says_when_it_is_too_tall() {
        let (mut o, live, mut c) = (Overlay::default(), sample(), config(Preset::Standard));
        o.draw(&live, &c, Show::Game);
        let visible = |o: &Overlay| o.window.as_ref().is_some_and(Window::is_visible);
        assert!(visible(&o) && !o.too_tall && o.draws == 1);
        o.draw(&live, &c, Show::Game);
        assert_eq!(o.draws, 1);
        // A game on its own display plane: the window stays, empty.
        o.draw(&live, &c, Show::Hidden);
        assert!(visible(&o) && o.painter.canvas.as_mut().unwrap().picture().iter().all(|p| *p == 0));
        o.draw(&live, &c, Show::Game);
        assert_eq!(o.draws, 2);
        o.draw(&Live::default(), &c, Show::Hidden);
        assert!(!visible(&o));
        c.set.items = ALL_ITEMS;
        c.set.style_mut().pt = 24;
        c.set.group_scale = [200; 5];
        o.draw(&live, &c, Show::Preview(0));
        assert!(visible(&o) && o.too_tall);
        o.draw(&Live { notice: "Cap: off".into(), ..Live::default() }, &c, Show::Notice);
        assert!(visible(&o) && !o.too_tall);
        o.draw(&Live::default(), &c, Show::Notice);
        assert!(!visible(&o));
    }

    /// Pictures to look at: `cargo test -p flatline pictures -- --ignored`, then the temp folder.
    #[test]
    #[ignore]
    fn pictures() {
        let folder = std::env::temp_dir().join("flatline-overlay");
        std::fs::create_dir_all(&folder).unwrap();
        let live = sample();
        let shot = |name: &str, preset: Preset, change: &dyn Fn(&mut Settings, &mut Live)| {
            for dpi in [96, 288] {
                let (mut c, mut live) = (config(preset), live.clone());
                change(&mut c.set, &mut live);
                let mut p = Painter::default();
                paint(&mut p, &live, &c, dpi);
                let mut canvas = p.canvas.unwrap();
                save(&folder.join(format!("{name}-{dpi}.bmp")), &mut canvas);
            }
        };
        let two = |s: &mut Settings| s.style_mut().two_columns = true;
        let tiles = |s: &mut Settings| s.design = Design::Tiles;
        shot("classic-fps", Preset::FpsOnly, &|_, _| {});
        shot("classic-standard", Preset::Standard, &|_, _| {});
        shot("classic-detailed", Preset::Detailed, &|_, _| {});
        shot("classic-two", Preset::Detailed, &|s, _| two(s));
        shot("classic-two-all", Preset::Custom, &|s, _| {
            s.items = ALL_ITEMS;
            two(s);
        });
        shot("classic-all", Preset::Custom, &|s, _| s.items = ALL_ITEMS);
        shot("classic-oled-cards", Preset::Detailed, &|s, _| {
            (s.classic_theme, s.cards_only) = (Some(Theme::OledBlack), true);
        });
        shot("classic-green-brand", Preset::Detailed, &|s, _| {
            (s.classic_theme, s.brand_colors) = (Some(Theme::GeForce), true);
            s.hw_title = osd::HwTitle::TypeAndModel;
        });
        shot("classic-frames-150", Preset::Detailed, &|s, _| s.group_scale[0] = 150);
        shot("classic-notices", Preset::Detailed, &|_, l| {
            l.notice = "Game.exe: not a game · Ctrl+Alt+N undoes".into();
            l.power.capped = true;
        });
        shot("tiles-fps", Preset::FpsOnly, &|s, _| tiles(s));
        shot("tiles-standard", Preset::Standard, &|s, _| tiles(s));
        shot("tiles-all", Preset::Custom, &|s, _| {
            s.items = ALL_ITEMS;
            tiles(s);
        });
        for theme in Theme::ALL {
            shot(&format!("tiles-{}", theme.name()), Preset::Detailed, &|s, _| {
                tiles(s);
                s.tile_theme = theme;
            });
        }
    }

    /// Over a picture that is bright above and dark below.
    fn save(path: &std::path::Path, canvas: &mut Canvas) {
        let (w, h) = (canvas.w as usize, canvas.h as usize);
        let mut out = vec![b'B', b'M'];
        for n in [54 + w * h * 4, 0, 54, 40, w, h] {
            out.extend((n as u32).to_le_bytes());
        }
        out.extend([1, 0, 32, 0]);
        out.extend([0; 24]);
        for (y, row) in canvas.picture().chunks(w).enumerate().rev() {
            for (x, p) in row.iter().enumerate() {
                let back = if x * 2 > w { [0x9A, 0xC4, 0xD8] } else { [0x20 + (y * 60 / h) as u8, 0x38, 0x30] };
                let [b, g, r, a] = p.to_le_bytes();
                let over = |c: u8, under: u8| c.saturating_add((u32::from(under) * (255 - u32::from(a)) / 255) as u8);
                out.extend([over(b, back[2]), over(g, back[1]), over(r, back[0]), 255]);
            }
        }
        std::fs::write(path, out).unwrap();
    }
}
