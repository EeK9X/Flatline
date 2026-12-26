//! AMD and Intel graphics cards: what the G-SYNC tab and the report say about them.

use crate::gsync::{Doubling, fps_text};
use std::fmt::Write as _;

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum Vendor {
    Amd,
    Intel,
}

/// "G-SYNC" means nothing on an AMD or Intel card. None: NVIDIA, or no card read.
pub const fn tab_label(vendor: Option<Vendor>) -> &'static str {
    match vendor {
        Some(Vendor::Amd) => "FreeSync",
        Some(Vendor::Intel) => "VRR",
        None => "G-SYNC",
    }
}

#[derive(Clone, Copy, Debug, Default, PartialEq)]
pub struct Display {
    /// The display and the card can do variable refresh.
    pub supported: bool,
    pub on: bool,
    pub min_hz: f64,
    pub max_hz: f64,
    /// Intel only: how hard the driver follows the frame rate (Arc Sync profile). 0: not read.
    pub arc_profile: i32,
}

/// The profile that turns Arc Sync off.
pub const ARC_OFF: i32 = 5;

const fn arc_profile_name(profile: i32) -> &'static str {
    match profile {
        0 => "not read",
        1 => "Recommended",
        2 => "Excellent",
        3 => "Good",
        4 => "Compatible",
        ARC_OFF => "Off",
        6 => "VESA",
        7 => "Custom",
        _ => "unknown",
    }
}

/// Where AMD's driver starts and stops showing frames twice; None: never. The only published source is AMD's Linux
/// driver (amdgpu freesync.c, MIT), so the text calls it an estimate.
fn amd_doubling(display: &Display) -> Option<Doubling> {
    if display.min_hz <= 0.0 || display.max_hz < 2.0 * display.min_hz {
        return None;
    }
    let (longest, shortest) = (1e6 / display.min_hz, 1e6 / display.max_hz); // Frame times, in microseconds.
    let margin = (longest - 2.0 * shortest).min(2500.0);
    let enter = longest - margin;
    Some(Doubling { on_fps: 1e6 / (enter + margin / 2.0), off_fps: 1e6 / (enter - margin / 2.0) })
}

/// Radeon Chill, the driver's own frame limiter.
#[derive(Clone, Copy, Debug, PartialEq)]
pub struct Chill {
    pub on: bool,
    pub min_fps: i32,
    pub max_fps: i32,
}

#[derive(Clone, Debug, PartialEq)]
pub struct Gpu {
    pub vendor: Vendor,
    pub name: String,
    pub displays: Vec<Display>,
    /// None: not read, or not supported.
    pub chill: Option<Chill>,
}

/// The tab's introduction.
pub const fn hint(vendor: Vendor) -> &'static str {
    match vendor {
        Vendor::Amd => {
            "What your AMD driver does with FreeSync, the usual cause of OLED flicker.\n\n\
             AMD has no settings for frame doubling or smoothing, so the lists NVIDIA cards get here aren't shown."
        }
        Vendor::Intel => {
            "What your Intel driver does with variable refresh, the usual cause of OLED flicker.\n\n\
             Flatline only reads these values."
        }
    }
}

impl Gpu {
    fn range(display: &Display) -> String {
        format!("{} to {} Hz", fps_text(display.min_hz), fps_text(display.max_hz))
    }

    fn doubling(&self, display: &Display) -> Option<Doubling> {
        if self.vendor == Vendor::Amd { amd_doubling(display) } else { None }
    }

    /// The card, its range, the doubling and the steps to change things by hand. `vrr_min_hz`: Settings > Display.
    pub fn status(&self, vrr_min_hz: i32) -> String {
        let (feature, in_text) = match self.vendor {
            Vendor::Amd => ("FreeSync", "FreeSync"),
            Vendor::Intel => ("Variable refresh", "variable refresh"),
        };
        let mut out = self.name.clone();
        let supported = || self.displays.iter().enumerate().filter(|(_, d)| d.supported);
        for (i, d) in supported() {
            let _ = write!(out, "\n• {feature}");
            if self.displays.len() > 1 {
                let _ = write!(out, " on display {}", i + 1);
            }
            out.push_str(if d.on { ": on" } else { ": off" });
            if d.max_hz > 0.0 {
                out.extend([", ", &Self::range(d)]);
            }
            if !d.on {
                continue;
            }
            if self.vendor == Vendor::Intel && d.arc_profile > 0 {
                let _ = write!(out, ", {} profile", arc_profile_name(d.arc_profile));
            }
            if let Some(doubling) = self.doubling(d) {
                let _ = write!(
                    out,
                    "\n• Frame doubling starts below about {} FPS and stops above {} FPS (estimate from AMD's Linux \
                     driver)",
                    doubling.on_fps.round(),
                    doubling.off_fps.round()
                );
            }
        }
        if supported().next().is_none() {
            let _ =
                write!(out, "\n• No {in_text} display found. If yours has it, turn it on in the screen's own menu.");
        }
        let lowest = supported().filter(|(_, d)| d.on).map(|(_, d)| d.min_hz).find(|hz| *hz > 0.0);
        if let Some(lowest) = lowest.filter(|hz| (hz - f64::from(vrr_min_hz)).abs() >= 1.0) {
            let _ = write!(
                out,
                "\n• Flatline counts doubled frames from {vrr_min_hz} Hz. Set {} in Settings > Display.",
                lowest.round()
            );
        }
        out.push_str(match self.vendor {
            Vendor::Amd => {
                "\n\nLess flicker, by hand:\n\
                 • Keep games well above the doubling range: a steady cap helps most.\n\
                 • One game still flickers: AMD Software > Gaming > pick the game > turn off AMD FreeSync.\n\
                 • A cap from the driver: turn on Radeon Chill there, with both limits at the same number."
            }
            Vendor::Intel => {
                "\n\nLess flicker, by hand:\n\
                 • Keep games well above the lowest rate of the range: a steady cap helps most.\n\
                 • Intel Graphics Software > Display: turn variable refresh off if a game still flickers."
            }
        });
        out
    }

    /// Lines for the report file.
    pub fn report(&self) -> String {
        let feature = if self.vendor == Vendor::Amd { "FreeSync" } else { "Arc Sync" };
        let mut out = format!("Card: {}\n", self.name);
        for (i, d) in self.displays.iter().enumerate() {
            let _ = write!(out, "{feature}, display {}: ", i + 1);
            if !d.supported {
                out.push_str("not supported\n");
                continue;
            }
            out.extend([if d.on { "on, " } else { "off, " }, &Self::range(d)]);
            if self.vendor == Vendor::Intel {
                out.extend([", profile ", arc_profile_name(d.arc_profile)]);
            }
            if let Some(doubling) = self.doubling(d) {
                let (on, off) = (fps_text(doubling.on_fps), fps_text(doubling.off_fps));
                let _ = write!(out, ", doubling estimate on {on} / off {off} FPS");
            }
            out.push('\n');
        }
        if self.vendor == Vendor::Amd {
            let _ = match self.chill {
                None => writeln!(out, "Radeon Chill: not read"),
                Some(Chill { on, min_fps, max_fps }) => {
                    writeln!(out, "Radeon Chill: {}, {min_fps} to {max_fps} FPS", if on { "on" } else { "off" })
                }
            };
        }
        out
    }
}
