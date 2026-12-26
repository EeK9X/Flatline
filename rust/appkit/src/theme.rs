//! Colors, the three theme choices and the text size. The current look is kept in one place for the whole app, so
//! a dialog shown before the main window already uses it.

use std::sync::RwLock;
use std::sync::atomic::{AtomicBool, AtomicU8, AtomicU32, Ordering::Relaxed};

use windows::Win32::Foundation::{COLORREF, HWND};
use windows::Win32::Graphics::Dwm::*;
use windows::Win32::UI::WindowsAndMessaging::*;
use windows::core::{BOOL, w};

use crate::sys;

/// 0xAARRGGBB.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub struct Color(pub u32);

pub const fn rgb(hex: u32) -> Color {
    Color(0xFF00_0000 | hex)
}

impl Color {
    pub const fn alpha(self, a: u8) -> Color {
        Color((self.0 & 0x00FF_FFFF) | ((a as u32) << 24))
    }
    pub(crate) const fn cref(self) -> COLORREF {
        COLORREF(((self.0 >> 16) & 255) | (self.0 & 0xFF00) | ((self.0 & 255) << 16))
    }
    fn luminance(self) -> f32 {
        let f = |shift: u32| {
            let v = ((self.0 >> shift) & 255) as f32 / 255.0;
            if v <= 0.040_45 { v / 12.92 } else { ((v + 0.055) / 1.055).powf(2.4) }
        };
        0.2126 * f(16) + 0.7152 * f(8) + 0.0722 * f(0)
    }
    /// WCAG contrast ratio, 1 to 21.
    pub fn contrast(self, other: Color) -> f32 {
        let (a, b) = (self.luminance(), other.luminance());
        (a.max(b) + 0.05) / (a.min(b) + 0.05)
    }
}

/// Text reaches 4.5:1 on its surfaces and `control` outlines 3:1 in both sets (tested below).
#[derive(Clone, Copy)]
pub struct Palette {
    pub bg: Color,
    pub surface: Color,
    pub surface2: Color,
    pub surface3: Color,
    pub border: Color,
    pub border_hi: Color,
    /// Outlines of things people can click.
    pub control: Color,
    pub text: Color,
    pub text2: Color,
    pub text3: Color,
    pub accent: Color,
    /// Accent used as text: links, highlights, the focus ring.
    pub accent_hi: Color,
    pub accent_dim: Color,
    pub on_accent: Color,
    pub success: Color,
    pub warning: Color,
    pub danger: Color,
    pub danger_dim: Color,
    /// Dims the page behind a panel.
    pub scrim: Color,
}

pub const DARK: Palette = Palette {
    bg: rgb(0x111317),
    surface: rgb(0x1A1D23),
    surface2: rgb(0x23272F),
    surface3: rgb(0x2C313B),
    border: rgb(0x323844),
    border_hi: rgb(0x4A5260),
    control: rgb(0x69717F),
    text: rgb(0xECEEF2),
    text2: rgb(0xA9B0BD),
    text3: rgb(0x8A92A0),
    accent: rgb(0x5AA2FF),
    accent_hi: rgb(0x7DB6FF),
    accent_dim: rgb(0x1F3A5C),
    on_accent: rgb(0x0A1424),
    success: rgb(0x4CC38A),
    warning: rgb(0xE5B454),
    danger: rgb(0xF07A7A),
    danger_dim: rgb(0x3A2226),
    scrim: Color(0x9600_0000),
};

pub const LIGHT: Palette = Palette {
    bg: rgb(0xF3F4F6),
    surface: rgb(0xFFFFFF),
    surface2: rgb(0xF1F3F6),
    surface3: rgb(0xE4E7EC),
    border: rgb(0xDADDE3),
    border_hi: rgb(0xC2C7CF),
    control: rgb(0x7B8390),
    text: rgb(0x1B1F24),
    text2: rgb(0x4E5562),
    text3: rgb(0x5F6672),
    accent: rgb(0x1F6FD6),
    accent_hi: rgb(0x1A5FBA),
    accent_dim: rgb(0xD6E6FB),
    on_accent: rgb(0xFFFFFF),
    success: rgb(0x1C7A4B),
    warning: rgb(0x8F5C00),
    danger: rgb(0xC23B3B),
    danger_dim: rgb(0xFBE4E4),
    scrim: Color(0x5A00_0000),
};

#[derive(Clone, Copy, Debug, PartialEq, Eq, Default)]
#[repr(u8)]
pub enum Mode {
    #[default]
    Dark,
    Light,
    Windows,
}

impl Mode {
    pub const ALL: [Mode; 3] = [Mode::Dark, Mode::Light, Mode::Windows];
    pub const LABELS: [&'static str; 3] = ["Dark", "Light", "Match Windows"];

    /// The word kept in settings files.
    pub fn name(self) -> &'static str {
        ["Dark", "Light", "Windows"][self as usize]
    }
    pub fn parse(s: &str) -> Option<Mode> {
        Mode::ALL.into_iter().find(|m| m.name().eq_ignore_ascii_case(s.trim()))
    }
}

/// The five text sizes, in percent. 100 is the default, in the exact middle.
pub const TEXT_STOPS: [u32; 5] = [70, 85, 100, 125, 150];

/// A saved size as one of the stops. Older versions had 175 and 200, which load as 150.
pub fn text_stop(percent: i64) -> Option<u32> {
    match percent {
        175 | 200 => Some(150),
        p => TEXT_STOPS.into_iter().find(|&s| s as i64 == p),
    }
}

static MODE: AtomicU8 = AtomicU8::new(0);
static IS_DARK: AtomicBool = AtomicBool::new(true);
static TEXT: AtomicU32 = AtomicU32::new(100);
static STANDARD: (Palette, Palette) = (DARK, LIGHT);
static COLORS: RwLock<&'static (Palette, Palette)> = RwLock::new(&STANDARD);

/// Replaces the standard colors for good, before the first window: (dark, light).
pub fn use_palettes(dark: Palette, light: Palette) {
    set_palettes(Some(Box::leak(Box::new((dark, light)))));
}

/// Other colors (dark, light) at any time, or None for the standard ones. Call [`crate::window::Host::apply_look`]
/// afterwards when the window is open.
pub fn set_palettes(own: Option<&'static (Palette, Palette)>) {
    if let Ok(mut c) = COLORS.write() {
        *c = own.unwrap_or(&STANDARD);
    }
}

/// Sets the look. Call [`crate::window::Host::apply_look`] afterwards when the window is open.
pub fn set(mode: Mode, text_percent: u32) {
    MODE.store(mode as u8, Relaxed);
    TEXT.store(text_stop(text_percent.into()).unwrap_or(100), Relaxed);
    refresh();
}

/// Works out dark or light again, for Match Windows. True when it changed.
pub fn refresh() -> bool {
    let dark = match mode() {
        Mode::Dark => true,
        Mode::Light => false,
        Mode::Windows => !windows_is_light(),
    };
    IS_DARK.swap(dark, Relaxed) != dark
}

pub fn mode() -> Mode {
    Mode::ALL[MODE.load(Relaxed) as usize % 3]
}
pub fn is_dark() -> bool {
    IS_DARK.load(Relaxed)
}
/// Text size in percent.
pub fn text_size() -> u32 {
    TEXT.load(Relaxed)
}

pub fn palette() -> &'static Palette {
    let (dark, light) = COLORS.read().map_or(&STANDARD, |c| *c);
    if is_dark() { dark } else { light }
}

fn windows_is_light() -> bool {
    sys::reg_u32("Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize", "AppsUseLightTheme") == Some(1)
}

/// Title bar in the theme's colors.
pub fn apply_to_frame(hwnd: HWND) {
    let dark = BOOL::from(is_dark());
    let caption = palette().bg.cref();
    // SAFETY: both values live through the calls and their sizes are given. Windows 10 doesn't know the caption
    // color and says so; the dark title bar still applies.
    unsafe {
        _ = DwmSetWindowAttribute(hwnd, DWMWA_USE_IMMERSIVE_DARK_MODE, (&raw const dark).cast(), 4);
        _ = DwmSetWindowAttribute(hwnd, DWMWA_CAPTION_COLOR, (&raw const caption).cast(), 4);
    }
}

/// Tray and window menus in the theme's colors. Windows only offers this through two functions without a name
/// (uxtheme 135 and 136), there since Windows 10 1903 (build 18362).
pub fn apply_to_menus() {
    if sys::windows_build() < 18362 {
        return;
    }
    let ordinal = |n: usize| windows::core::PCSTR(n as *const u8);
    let (Some(set), Some(flush)) =
        (sys::system_proc(w!("uxtheme.dll"), ordinal(135)), sys::system_proc(w!("uxtheme.dll"), ordinal(136)))
    else {
        return;
    };
    // SAFETY: SetPreferredAppMode(int) and FlushMenuThemes(), the same calls Windows' own programs make.
    unsafe {
        let set: unsafe extern "system" fn(i32) -> i32 = std::mem::transmute(set);
        set(if is_dark() { 2 } else { 3 });
        flush();
    }
}

/// Redraws a window's frame after [`apply_to_frame`].
pub(crate) fn redraw_frame(hwnd: HWND) {
    // SAFETY: only flags, no position or size.
    unsafe {
        _ = SetWindowPos(
            hwnd,
            None,
            0,
            0,
            0,
            0,
            SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED,
        );
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn text_and_controls_are_readable() {
        for p in [DARK, LIGHT] {
            for (what, ink) in [
                ("text", p.text),
                ("text2", p.text2),
                ("text3", p.text3),
                ("accent_hi", p.accent_hi),
                ("success", p.success),
                ("warning", p.warning),
                ("danger", p.danger),
            ] {
                for on in [p.bg, p.surface, p.surface2] {
                    assert!(ink.contrast(on) >= 4.5, "{what} {:.2}", ink.contrast(on));
                }
            }
            assert!(p.on_accent.contrast(p.accent) >= 4.5);
            assert!(p.text.contrast(p.accent_dim) >= 4.5);
            assert!(p.text.contrast(p.surface3) >= 4.5);
            assert!(p.control.contrast(p.surface) >= 3.0 && p.control.contrast(p.surface2) >= 3.0);
        }
    }

    #[test]
    fn stops_and_old_sizes() {
        assert_eq!(TEXT_STOPS[TEXT_STOPS.len() / 2], 100);
        assert_eq!(text_stop(125), Some(125));
        assert_eq!(text_stop(175), Some(150));
        assert_eq!(text_stop(200), Some(150));
        assert_eq!(text_stop(90), None);
        assert_eq!(text_stop(-1), None);
        assert_eq!(Mode::parse(" windows "), Some(Mode::Windows));
        assert_eq!(Mode::parse("blue"), None);
    }
}
