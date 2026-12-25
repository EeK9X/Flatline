//! The in-game overlay's items, groups, presets, names and themes, and its graph's data.

use Item::*;

/// Everything the overlay can show. The number is the item's bit in the saved set, so it never changes.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
#[repr(u8)]
pub enum Item {
    Fps = 0,
    Low1,
    FrameTime,
    Graph,
    Cap,
    Flatness,
    Flicker,
    Path,
    Display,
    Present,
    Render,
    Output,
    Upscaler,
    Client,
    Game,
    Warnings,
    Notices,
    GpuUsage,
    GpuTemp,
    GpuClock,
    GpuFan,
    GpuPower,
    GpuVoltage,
    Vram,
    MemClock,
    CpuUsage,
    CpuClock,
    Ram,
    Clock,
    CpuMaxCore,
    CpuTemp,
    Latency,
    Api,
    GameRam,
    // 34 is the current version's motion clarity row, which this version doesn't have.
    /// The frames the game drew itself and the ones frame generation added, as two rows.
    RealFps = 35,
}

/// A set of items, one bit each.
pub type Mask = u64;

impl Item {
    pub const fn bit(self) -> Mask {
        1 << self as u8
    }

    pub const fn shown_in(self, mask: Mask) -> bool {
        mask & self.bit() != 0
    }

    /// The check box on the Overlay tab.
    pub const fn name(self) -> &'static str {
        match self {
            Fps => "FPS",
            Low1 => "1% low",
            FrameTime => "Frame time",
            Graph => "Frame time graph",
            Cap => "Frame cap",
            Flatness => "Flatness, spikes",
            Flicker => "Flicker, LFC",
            Path => "Presentation path",
            Display => "Display mode",
            Present => "Present size",
            Render => "Render size",
            Output => "Output size",
            Upscaler => "Upscaler",
            Client => "Window size",
            Game => "Game and mode",
            Warnings => "Warnings",
            Notices => "Report saved notice",
            GpuUsage => "GPU usage",
            GpuTemp => "GPU temperature",
            GpuClock => "GPU clock",
            GpuFan => "GPU fan",
            GpuPower => "GPU power ⚠",
            GpuVoltage => "GPU voltage ⚠",
            Vram => "VRAM used",
            MemClock => "Memory clock",
            CpuUsage => "CPU usage",
            CpuClock => "CPU clock",
            Ram => "RAM used (system)",
            Clock => "Time",
            CpuMaxCore => "Max core",
            CpuTemp => "System temp (ACPI)",
            Latency => "Latency",
            Api => "Graphics API",
            GameRam => "Game RAM",
            RealFps => "Real and generated FPS",
        }
    }

    /// The short label on the overlay. GPU and CPU rows sit under a title, so theirs drop the prefix.
    pub const fn label(self) -> &'static str {
        match self {
            Fps => "FPS",
            Low1 => "1% LOW",
            FrameTime => "FRAME TIME",
            Clock => "TIME",
            Cap => "CAP",
            Flatness => "FLAT",
            Flicker => "FLICKER",
            Path => "PATH",
            Display => "DISPLAY",
            Present => "PRESENT",
            Render => "RENDER",
            Output => "OUTPUT",
            Upscaler => "UPSCALER",
            Client => "WINDOW",
            Game => "PROCESS",
            Notices => "REPORT",
            GpuUsage | CpuUsage => "USAGE",
            GpuTemp => "TEMP",
            CpuTemp => "SYS TEMP",
            Latency => "LATENCY",
            GpuClock | CpuClock => "CLOCK",
            GpuFan => "FAN",
            GpuPower => "POWER",
            GpuVoltage => "VOLTAGE",
            Vram => "VRAM",
            MemClock => "MEM CLOCK",
            CpuMaxCore => "MAX CORE",
            Ram => "RAM",
            GameRam => "GAME RAM",
            Api => "API",
            RealFps => "REAL FPS", // The second row's label is GENERATED.
            Graph | Warnings => "",
        }
    }
}

const fn mask_of(items: &[Item]) -> Mask {
    let mut mask = 0;
    let mut i = 0;
    while i < items.len() {
        mask |= items[i].bit();
        i += 1;
    }
    mask
}

/// Groups on the Overlay tab and on the overlay. The number is what the saved order holds.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
#[repr(u8)]
pub enum Group {
    Frames = 0,
    Gpu,
    Cpu,
    Game,
    Status,
}

impl Group {
    pub const ALL: [Group; 5] = [Group::Frames, Group::Gpu, Group::Cpu, Group::Game, Group::Status];

    pub const fn name(self) -> &'static str {
        match self {
            Group::Frames => "Frames",
            Group::Gpu => "GPU",
            Group::Cpu => "CPU",
            Group::Game => "Game and display",
            Group::Status => "Status and time",
        }
    }

    /// The group's items in the order the overlay shows them.
    pub const fn items(self) -> &'static [Item] {
        match self {
            Group::Frames => &[Fps, RealFps, Low1, FrameTime, Latency, Api, Path, Cap, Flatness, Flicker, Graph],
            Group::Gpu => &[GpuUsage, GpuTemp, GpuClock, GpuFan, Vram, MemClock, GpuPower, GpuVoltage],
            Group::Cpu => &[CpuUsage, CpuMaxCore, CpuClock, Ram, GameRam, CpuTemp],
            Group::Game => &[Game, Display, Client, Present, Render, Output, Upscaler],
            Group::Status => &[Notices, Warnings, Clock],
        }
    }

    pub const fn mask(self) -> Mask {
        mask_of(self.items())
    }

    /// What the group's "All" check box turns on: for the GPU, all but power and voltage.
    pub const fn all_box(self) -> Mask {
        self.mask() & !RISKY_ITEMS
    }
}

pub const ALL_ITEMS: Mask =
    Group::Frames.mask() | Group::Gpu.mask() | Group::Cpu.mask() | Group::Game.mask() | Group::Status.mask();
/// Reading these can make the NVIDIA driver stall on some systems.
pub const RISKY_ITEMS: Mask = mask_of(&[GpuPower, GpuVoltage]);

/// Item sets on the Overlay tab. Each one, and every other set together ("Custom"), keeps its own
/// text size, background and layout.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
#[repr(u8)]
pub enum Preset {
    FpsOnly = 0,
    Standard,
    Detailed,
    Custom,
}

impl Preset {
    /// The ones with a button.
    pub const BUTTONS: [Preset; 3] = [Preset::FpsOnly, Preset::Standard, Preset::Detailed];

    pub const fn name(self) -> &'static str {
        match self {
            Preset::FpsOnly => "FPS only",
            Preset::Standard => "Standard",
            Preset::Detailed => "Detailed",
            Preset::Custom => "Custom",
        }
    }

    /// The preset's items; `Custom` is whatever the user picked and has none of its own.
    pub const fn mask(self) -> Mask {
        const STANDARD: Mask = mask_of(&[Fps, Low1, FrameTime, Graph, Warnings, Notices]);
        match self {
            Preset::FpsOnly => Fps.bit(),
            Preset::Standard => STANDARD,
            Preset::Detailed => {
                STANDARD
                    | mask_of(&[GpuUsage, GpuTemp, GpuClock, Vram, CpuUsage, CpuClock, Ram, Clock, CpuMaxCore, Latency])
            }
            Preset::Custom => 0,
        }
    }

    pub fn of(mask: Mask) -> Preset {
        Self::BUTTONS.into_iter().find(|p| p.mask() == mask).unwrap_or(Preset::Custom)
    }
}

/// Top to bottom on the overlay and the Overlay tab; the user can drag groups.
pub type GroupOrder = [Group; 5];
pub const DEFAULT_ORDER: GroupOrder = [Group::Status, Group::Game, Group::Gpu, Group::Cpu, Group::Frames];

/// "4,3,1,2,0" as an order, if it starts by naming every group once; otherwise the default.
pub fn parse_order(text: &str) -> GroupOrder {
    let mut order = DEFAULT_ORDER;
    let mut seen = [false; 5];
    let mut parts = text.split(',');
    for slot in &mut order {
        let Some(&[digit @ b'0'..=b'4']) = parts.next().map(str::as_bytes) else { return DEFAULT_ORDER };
        let at = usize::from(digit - b'0');
        if seen[at] {
            return DEFAULT_ORDER;
        }
        seen[at] = true;
        *slot = Group::ALL[at];
    }
    order
}

pub fn format_order(order: &GroupOrder) -> String {
    order.map(|g| (g as u8).to_string()).join(",")
}

/// Whether the overlay window is put back on top of the game. Each raise reorders the windows over a
/// picture going straight to the display, so only when it moved, was just shown, or is covered.
pub const fn needs_raise(moved: bool, visible: bool, on_top: bool, since_raise_ms: u64) -> bool {
    moved || !visible || (!on_top && since_raise_ms >= 1000)
}

/// One frame for the graph: how long ago it was (0 = newest) and how long it took.
#[derive(Clone, Copy, Debug)]
pub struct GraphSample {
    pub age_seconds: f64,
    pub ms: f64,
}

/// Each column's longest frame time, so a spike is never averaged away; None where no frame fell.
pub fn max_per_column(samples: &[GraphSample], span_seconds: f64, columns: usize) -> Vec<Option<f64>> {
    let mut out = vec![None; columns];
    if columns == 0 || span_seconds <= 0.0 {
        return out;
    }
    for s in samples {
        if s.ms.is_nan() || s.ms <= 0.0 || !(0.0..=span_seconds).contains(&s.age_seconds) {
            continue;
        }
        // Newest at the right edge.
        let back = ((s.age_seconds / span_seconds * columns as f64) as usize).min(columns - 1);
        let cell: &mut Option<f64> = &mut out[columns - 1 - back];
        *cell = Some(cell.map_or(s.ms, |old| old.max(s.ms)));
    }
    out
}

/// The graph's top: twice the cap's frame time, or twice the median frame time without a cap.
pub fn graph_top_ms(cap_fps: i32, median_ms: f64) -> f64 {
    2.0 * if cap_fps > 0 {
        1000.0 / f64::from(cap_fps)
    } else if median_ms > 0.0 {
        median_ms
    } else {
        1000.0 / 60.0
    }
}

/// Frames longer than this many times the target are drawn as spikes, as the Analyzer counts them.
pub const STUTTER_RATIO: f64 = 1.5;

/// One space between words, none around them.
fn collapse(text: &str) -> String {
    text.split(' ').filter(|w| !w.is_empty()).collect::<Vec<_>>().join(" ")
}

fn without(mut text: String, parts: &[&str]) -> String {
    for part in parts {
        while let Some(at) = text.find(part) {
            text.replace_range(at..at + part.len(), "");
        }
    }
    text
}

/// "NVIDIA GeForce RTX 4090" -> "RTX 4090".
pub fn short_gpu_name(name: &str) -> String {
    const DROP: [&str; 9] = ["(R)", "(TM)", "(tm)", "NVIDIA ", "GeForce ", "AMD ", "Radeon ", "Intel ", "Graphics "];
    collapse(&without(format!(" {name} "), &DROP))
}

/// "AMD Ryzen 7 9800X3D 8-Core Processor" -> "R7 9800X3D", "Intel(R) Core(TM) i9-14900K" -> "i9-14900K".
pub fn short_cpu_name(name: &str) -> String {
    let mut out = without(format!(" {name} "), &["(R)", "(TM)", "(tm)"]);
    for tail in [" with ", " CPU @", " @ "] {
        if let Some(at) = out.find(tail) {
            out.truncate(at);
        }
    }
    while let Some(at) = out.find("-Core") {
        let start = out[..at].trim_end_matches(|c: char| c.is_ascii_digit()).len();
        out.replace_range(start..at + 5, "");
    }
    out = without(out, &["AMD ", "Intel ", "Core ", "Processor"]);
    // "14th Gen Intel Core i9-14900K": without the generation.
    while let Some(at) = out.find(" Gen ") {
        let start = out[..at].rfind(' ').map_or(0, |i| i + 1);
        out.replace_range(start..at + 5, "");
    }
    for tier in [9, 7, 5, 3] {
        out = out.replacen(&format!("Ryzen {tier} "), &format!("R{tier} "), 1);
    }
    collapse(&without(out, &["Ryzen "]))
}

/// What the overlay's GPU and CPU group titles show.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
#[repr(u8)]
pub enum HwTitle {
    /// The style's own choice: "GPU" in one column, the model in two, both on tiles.
    Automatic = 0,
    Type,
    TypeAndModel,
    Model,
}

impl HwTitle {
    pub const ALL: [HwTitle; 4] = [HwTitle::Automatic, HwTitle::Type, HwTitle::TypeAndModel, HwTitle::Model];

    pub const fn name(self) -> &'static str {
        match self {
            HwTitle::Automatic => "Automatic",
            HwTitle::Type => "GPU / CPU",
            HwTitle::TypeAndModel => "GPU / CPU and model",
            HwTitle::Model => "Model only",
        }
    }

    /// The title for `kind` ("GPU" or "CPU") and the short model name, which may be unknown (empty).
    pub fn text(self, kind: &str, model: &str, style_shows_model: bool, style_shows_type: bool) -> String {
        let (show_type, show_model) = match self {
            HwTitle::Type => (true, false),
            HwTitle::TypeAndModel => (true, true),
            HwTitle::Model => (false, true),
            HwTitle::Automatic => (style_shows_type || !style_shows_model, style_shows_model),
        };
        match (show_type, show_model && !model.is_empty()) {
            (true, true) => format!("{kind} · {model}"),
            (false, true) => model.to_string(),
            _ => kind.to_string(),
        }
    }
}

/// The brand color for a GPU or CPU's title (0xRRGGBB, readable on the overlay's dark cards).
pub fn brand_color(name: &str) -> Option<u32> {
    let name = name.to_ascii_lowercase();
    let has = |parts: &[&str]| parts.iter().any(|p| name.contains(p));
    if has(&["nvidia", "geforce", "quadro", "rtx ", "gtx "]) {
        Some(0x76B900)
    } else if has(&["amd", "radeon", "ryzen", "threadripper", "athlon"]) {
        Some(0xF0464B)
    } else if has(&["intel", "core(tm)", "arc ", "xeon"]) {
        Some(0x3D9BFF)
    } else {
        None
    }
}

/// Each group's text size, as a percentage of the overlay's.
pub const GROUP_SCALE: std::ops::RangeInclusive<i32> = 60..=200;
pub const GROUP_SCALE_STEP: i32 = 10;

/// Classic is rows in one or two columns; Tiles puts each reading on a tile of its own.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
#[repr(u8)]
pub enum Design {
    Classic = 0,
    Tiles,
}

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
#[repr(u8)]
pub enum Theme {
    Flatline = 0,
    GeForce,
    Radeon,
    Ice,
    Mono,
    /// Pure black tiles and cards, so an OLED's pixels behind them stay off.
    OledBlack,
}

impl Theme {
    pub const ALL: [Theme; 6] =
        [Theme::Flatline, Theme::GeForce, Theme::Radeon, Theme::Ice, Theme::Mono, Theme::OledBlack];

    pub const fn name(self) -> &'static str {
        match self {
            Theme::Flatline => "Flatline",
            Theme::GeForce => "Green",
            Theme::Radeon => "Red",
            Theme::Ice => "Ice",
            Theme::Mono => "Mono",
            Theme::OledBlack => "OLED black",
        }
    }

    /// The accent as 0xRRGGBB. Flatline's is the graph line's blue.
    pub const fn accent(self) -> u32 {
        match self {
            Theme::Flatline | Theme::OledBlack => 0x4AA6FF,
            Theme::GeForce => 0x76B900,
            Theme::Radeon => 0xF0505A,
            Theme::Ice => 0x5EEAD4,
            Theme::Mono => 0xC8CED7,
        }
    }
}

/// `base` moved toward `accent` by `percent`, all 0xRRGGBB.
pub fn blend(base: u32, accent: u32, percent: i32) -> u32 {
    let percent = percent.clamp(0, 100) as u32;
    [0, 8, 16].into_iter().fold(0, |out, shift| {
        let (b, a) = ((base >> shift) & 0xFF, (accent >> shift) & 0xFF);
        out | (((b * (100 - percent) + a * percent + 50) / 100) << shift)
    })
}

/// How often the overlay redraws in a game: label and 100 ms ticks between redraws. Each redraw adds
/// a present to the game's GPU work, so fewer redraws mean flatter frame times.
pub const RATES: [(&str, u32); 4] = [("10/s", 1), ("5/s", 2), ("2/s", 5), ("1/s", 10)];

pub const ORBIT_SECONDS: i32 = 180;
pub const ORBIT_RADIUS: i32 = 6;

/// OLED pixel orbit (after CapFrameX's OsdPixelOrbit, MIT): one pixel per interval along a walk that
/// runs back and forth over a (radius + 1) square, so static text never stays on the same subpixels.
/// The offset points away from the anchored edge and is never negative.
pub fn orbit_offset(interval_seconds: i32, radius: i32, time_ms: u64) -> (i32, i32) {
    let side = radius.clamp(1, 32) + 1;
    let step = time_ms / (interval_seconds.clamp(10, 3600) as u64 * 1000);
    let index = (step % (side * side) as u64) as i32;
    let (row, column) = (index / side, index % side);
    (if row % 2 == 1 { side - 1 - column } else { column }, row)
}
