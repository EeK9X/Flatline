//! The G-SYNC tab's driver values, and a model of when the driver doubles frames (LFC).
//!
//! The NVIDIA driver reads a set of undocumented DWORDs from the graphics adapter's driver registry
//! key when it starts. Their names, defaults and meaning come from public research by Orbmu2k
//! (NvidiaGsyncTweaks, docs/DRIVER-ANALYSIS.md, driver 621.12) and u/PykeFeed (r/OLED_Gaming).
//! No code from that project is used.

/// vrrFrameSplitBehavior: bits 0-7 are how much the multiplier in use is favored (85 = 15% bonus).
pub const SPLIT_DEFAULT: u32 = 0x8000_0055;
/// The community fix: stay at 1x down to the VRR minimum.
pub const SPLIT_LOWEST: u32 = 0x8001_0055;
const LOWEST_FIT: u32 = 0x1_0000;
const NOT_STICKY: u32 = 0x2_0000;

/// One of the tab's lists.
pub struct Tweak {
    /// Registry value in the adapter's driver key.
    pub value_name: &'static str,
    /// What the driver uses when the value is absent.
    pub driver_default: u32,
    pub label: &'static str,
    pub tip: &'static str,
    /// The list. No value: the driver's own default, by removing the registry value. Always first.
    pub choices: &'static [(&'static str, Option<u32>)],
}

pub const TWEAKS: [Tweak; 5] = [
    Tweak {
        value_name: "vrrFrameSplitBehavior",
        driver_default: SPLIT_DEFAULT,
        label: "Frame doubling",
        tip: "When G-SYNC starts showing each frame twice (LFC).\n\
              • NVIDIA default starts early, so a game just above your VRR minimum can jump between single and double \
              refresh (53 and 106 Hz, say). OLEDs show that as flicker.\n\
              • Only when needed doubles only below your VRR minimum (the community fix 0x80010055).\n\
              Research: Orbmu2k (NvidiaGsyncTweaks) and u/PykeFeed.",
        choices: &[("NVIDIA default", None), ("Only when needed (less flicker)", Some(SPLIT_LOWEST))],
    },
    Tweak {
        value_name: "enableVrrFrameSmoothing",
        driver_default: 3,
        label: "Frame smoothing",
        tip: "Holds a frame back slightly so uneven frame times come out even.\n\
              • On: steadier refresh and less OLED flicker, for a little latency.\n\
              • Off: lowest latency.",
        choices: &[("On (NVIDIA default)", None), ("Off", Some(0))],
    },
    Tweak {
        value_name: "vrrDeflickerMaxUs",
        driver_default: 3000,
        label: "Smoothing limit",
        tip: "The most the driver may hold back one frame.\n\
              Higher evens out bigger swings, but can add up to that much latency.",
        choices: &[
            ("3 ms (NVIDIA default)", None),
            ("1 ms", Some(1000)),
            ("2 ms", Some(2000)),
            ("5 ms", Some(5000)),
            ("8 ms", Some(8000)),
        ],
    },
    Tweak {
        value_name: "vrrMonAdj",
        driver_default: 50,
        label: "Smoothing strength",
        tip: "How much of each long/short frame difference the driver evens out.",
        choices: &[("50% (NVIDIA default)", None), ("25%", Some(25)), ("75%", Some(75)), ("100%", Some(100))],
    },
    Tweak {
        value_name: "minVrrCursorFPS",
        driver_default: 30,
        label: "Cursor refresh rate",
        tip: "While a game stalls (menus, loading), the driver refreshes the screen this often so the mouse keeps moving.\n\
              On OLEDs, each refresh can show as a small brightness step. Fewer: less flicker, but a choppier cursor during stalls.",
        choices: &[
            ("30 per second (NVIDIA default)", None),
            ("10 per second", Some(10)),
            ("15 per second", Some(15)),
            ("20 per second", Some(20)),
            ("60 per second", Some(60)),
        ],
    },
];

/// Where Frame doubling sits in the list above.
pub const FRAME_DOUBLING: usize = 0;

/// Undo touches no other value, whatever its backup file says.
pub fn is_tweak_value(name: &str) -> bool {
    TWEAKS.iter().any(|t| t.value_name == name)
}

/// Values another tool may have changed: name, driver default, what it means. Flatline never writes
/// them; the report lists the ones that are set, because some cause flicker.
pub const WATCHED: [(&str, u32, &str); 11] = [
    ("VRRAlwaysOn", 0, "VRR stays on outside games (a common cause of desktop flicker)"),
    ("forceVrrTearingMode", 0, "tearing behavior overridden"),
    ("vrrMaxRRx1k", 0, "VRR top refresh capped"),
    ("disableOSVRR", 0, "Windows VRR support turned off"),
    (
        "vrrSmartDetection",
        0,
        "smart detection, which turns G-SYNC off during stutters and loading screens: less flicker, but choppier and more lag",
    ),
    ("vrrDecayCoefficient", 30, "frame-time estimate speed"),
    ("anomalousFrametimeDetectionCooldown", 10, "hitch filter"),
    ("enableVrrFlipMetering", 3, "frame-generation flip metering"),
    ("enableVrrCursorRelease", 1, "cursor refreshes while a game stalls"),
    ("vrrCursorMarginUs", 1500, "cursor refresh guard time"),
    ("vrrDeflickerMaxPulsar", 60, "smoothing limit on Pulsar panels"),
];

/// Version of the lists above, saved with the choices. Raise it when a list changes order.
pub const LIST_VERSION: i32 = 2;

impl Tweak {
    /// The choice that matches the registry; None when another tool set a value that isn't in the list.
    pub fn choice_for(&self, registry: Option<u32>) -> Option<usize> {
        // The driver default written out behaves like no value.
        let value = registry.filter(|v| *v != self.driver_default);
        self.choices.iter().position(|c| c.1 == value)
    }

    /// The value the driver ends up using.
    pub fn effective(&self, registry: Option<u32>) -> u32 {
        registry.unwrap_or(self.driver_default)
    }
}

/// The multiplier the driver picks for a frame of `frame_ms`, with `current` in use.
///
/// It splits the frame into n equal parts; only an n whose part fits the display's VRR range can be
/// used. By default it takes the part closest to the middle of that range, favoring the multiplier in
/// use. With lowest-fit it takes the smallest n that fits.
pub fn choose(frame_ms: f64, current: i32, min_ms: f64, max_ms: f64, split: u32) -> i32 {
    if !(frame_ms > 0.0 && min_ms > 0.0 && max_ms > min_ms) {
        return 1;
    }
    let bonus = if split & NOT_STICKY == 0 { f64::from(split & 0xFF) / 100.0 } else { 1.0 };
    let middle = (min_ms + max_ms) / 2.0;
    let mut best: Option<(f64, i32)> = None;
    for n in 1..64 {
        let part = frame_ms / f64::from(n);
        if part < min_ms {
            break; // Faster than the panel can go, and only faster from here.
        }
        if part > max_ms {
            continue; // Still slower than the VRR minimum.
        }
        if split & LOWEST_FIT != 0 {
            return n;
        }
        let distance = (part - middle).abs() * if n == current { bonus } else { 1.0 };
        if best.is_none_or(|b| distance < b.0) {
            best = Some((distance, n));
        }
    }
    // Nothing fits (faster than the top refresh, or a range narrower than 2:1): the smallest
    // multiplier that isn't slower than the VRR minimum.
    best.map_or_else(|| ((frame_ms / max_ms).ceil() as i32).max(1), |b| b.1)
}

/// Multiplier for a steady frame rate, starting from 1x.
pub fn multiplier_at(fps: f64, max_hz: f64, min_hz: f64, split: u32) -> i32 {
    if !(fps > 0.0 && max_hz > min_hz && min_hz > 0.0) {
        return 1;
    }
    choose(1000.0 / fps, 1, 1000.0 / max_hz, 1000.0 / min_hz, split)
}

/// Where doubling starts when the frame rate falls, and where it stops when it rises again.
#[derive(Clone, Copy, Debug, Default, PartialEq)]
pub struct Doubling {
    pub on_fps: f64,
    pub off_fps: f64,
}

/// Zeros when the display's range can't be used.
pub fn doubling(max_hz: f64, min_hz: f64, split: u32) -> Doubling {
    const STEP: f64 = 0.01;
    let mut out = Doubling::default();
    if !(min_hz > 0.0 && max_hz > min_hz * 1.05) {
        return out;
    }
    let pick = |fps: f64, current| choose(1000.0 / fps, current, 1000.0 / max_hz, 1000.0 / min_hz, split);
    let mut fps = max_hz;
    while fps > 1.0 {
        if pick(fps, 1) != 1 {
            out.on_fps = fps;
            break;
        }
        fps -= STEP;
    }
    fps = out.on_fps.max(1.0);
    while fps <= max_hz {
        if pick(fps, 2) == 1 {
            out.off_fps = fps;
            break;
        }
        fps += STEP;
    }
    out.on_fps = tenths(out.on_fps);
    out.off_fps = tenths(out.off_fps);
    out
}

fn tenths(value: f64) -> f64 {
    (value * 10.0).round() / 10.0
}

/// 52.5 -> "52.5", 48.0 -> "48".
pub fn fps_text(fps: f64) -> String {
    let rounded = tenths(fps);
    if (rounded - rounded.round()).abs() < 0.05 { format!("{rounded:.0}") } else { format!("{rounded:.1}") }
}

/// Advice for a cap that makes the driver double frames, or sits where it can switch, when
/// lowest-fit would avoid it. None when the cap is fine.
pub fn cap_advice(cap_fps: f64, max_hz: f64, min_hz: f64, split: u32) -> Option<String> {
    if split & LOWEST_FIT != 0 || cap_fps.is_nan() || cap_fps <= 0.0 || cap_fps < min_hz {
        return None;
    }
    let at = doubling(max_hz, min_hz, split);
    if at.on_fps <= 0.0 {
        return None;
    }
    let cap = fps_text(cap_fps);
    if cap_fps < at.on_fps {
        let doubled = fps_text(cap_fps * f64::from(multiplier_at(cap_fps, max_hz, min_hz, split)));
        Some(format!(
            "At {cap} FPS, NVIDIA shows each frame twice, so the screen runs at {doubled} Hz and jumps when the game \
             dips or recovers. Fix: G-SYNC tab > Frame doubling > Only when needed (stays at {cap} Hz)."
        ))
    } else if cap_fps < at.off_fps {
        Some(format!(
            "At {cap} FPS, NVIDIA can switch frame doubling on and off ({} to {} FPS), so the screen may jump between \
             {cap} and {} Hz. Fix: G-SYNC tab > Frame doubling > Only when needed.",
            fps_text(at.on_fps),
            fps_text(at.off_fps),
            fps_text(cap_fps * 2.0)
        ))
    } else {
        None
    }
}

/// NVIDIA Control Panel's "Vulkan/OpenGL present method" when it is the best one.
pub const PRESENT_LAYERED: i32 = 1;

/// The Control Panel's name for the present method's driver value.
pub fn present_method_name(value: i32) -> &'static str {
    match value {
        0 => "Prefer native",
        PRESENT_LAYERED => "Prefer layered on DXGI swapchain",
        2 => "Auto",
        _ => "Unknown",
    }
}

/// The G-SYNC tab's line about it. None: not read (no NVIDIA driver, or no answer).
pub fn present_method_status(value: Option<i32>) -> String {
    match value {
        None => "Vulkan/OpenGL present method: needs an NVIDIA driver.".into(),
        Some(PRESENT_LAYERED) => "Vulkan/OpenGL present method: ✓ Already set to Prefer layered on DXGI swapchain, \
             the best setting. There's nothing for Flatline to change, so no button is shown here."
            .into(),
        Some(other) => format!(
            "Vulkan/OpenGL present method: {}. Prefer layered on DXGI swapchain is better: in NVIDIA Control Panel, \
             open Manage 3D settings > Global Settings and set Vulkan/OpenGL present method to it.",
            present_method_name(other)
        ),
    }
}

pub const PRESENT_METHOD_TIP: &str = "Prefer layered on DXGI swapchain presents Vulkan and OpenGL games the way DirectX games present:\n\
     • Flip model: lower latency.\n\
     • G-SYNC works in borderless windows too.\n\
     • Windows Auto HDR and overlays work.\n\
     • Frame pacing matches DirectX games.\n\
     Auto leaves it to the driver for each game, and Prefer native never uses it.";
