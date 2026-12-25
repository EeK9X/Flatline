//! How a game's frames reach the screen, and its graphics API: what the overlay and the Analyzer say about both.

use crate::text::{file_name, lower};

/// The ways PresentMon tells apart.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
enum Path {
    HardwareComposed,
    Independent,
    LegacyFlip,
    ComposedFlip,
    LegacyCopy,
    Gdi,
}

impl Path {
    fn of(model: &str) -> Option<Self> {
        let model = lower(model);
        let has = |part: &str| model.contains(part);
        Some(if has("independent flip") {
            if has("hardware composed") { Path::HardwareComposed } else { Path::Independent }
        } else if has("legacy flip") {
            Path::LegacyFlip
        } else if has("composed") && has("flip") {
            Path::ComposedFlip
        } else if has("legacy copy") {
            Path::LegacyCopy
        } else if has("gdi") || has("copy with") {
            Path::Gdi
        } else {
            return None;
        })
    }

    const fn grade(self, exclusive: bool) -> Grade {
        match self {
            Path::HardwareComposed | Path::Independent => Grade::Best,
            Path::LegacyFlip if exclusive => Grade::Best,
            Path::LegacyFlip | Path::ComposedFlip | Path::LegacyCopy => Grade::Good,
            Path::Gdi => Grade::Poor,
        }
    }

    /// Its short name and what that means.
    const fn names(self, exclusive: bool) -> (&'static str, &'static str) {
        match self {
            Path::HardwareComposed => ("HCIF", "hardware overlay plane"),
            Path::Independent => ("Independent Flip", "direct flip"),
            Path::LegacyFlip => ("Legacy Flip", if exclusive { "likely FSE" } else { "FSE unconfirmed" }),
            Path::ComposedFlip => ("Composed Flip", "DWM composed"),
            Path::LegacyCopy => ("Legacy Copy", "front-buffer copy"),
            Path::Gdi => ("GDI Copy", "legacy copy"),
        }
    }
}

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum Grade {
    Best,
    Good,
    Poor,
}

/// `model`: PresentMon's, such as "Hardware: Independent Flip". `exclusive`: the window looks like exclusive fullscreen.
/// None: no frame seen yet, or a model Flatline doesn't know.
pub fn grade(model: &str, exclusive: bool) -> Option<Grade> {
    Path::of(model).map(|path| path.grade(exclusive))
}

pub const fn grade_name(grade: Option<Grade>) -> &'static str {
    match grade {
        Some(Grade::Best) => "BEST",
        Some(Grade::Good) => "GOOD",
        Some(Grade::Poor) => "POOR",
        None => "UNAVAILABLE",
    }
}

/// The Analyzer's row.
pub fn model_display(model: &str, exclusive: bool) -> String {
    let more = match Path::of(model) {
        _ if model.is_empty() => "Unavailable",
        Some(Path::LegacyFlip) if exclusive => " — likely exclusive fullscreen confirmed",
        Some(Path::LegacyFlip) => " — exclusive fullscreen not confirmed",
        _ => "",
    };
    format!("{model}{more}")
}

/// What is known about the game's way to the screen.
#[derive(Clone, Copy, Debug, Default)]
pub struct Info<'a> {
    /// A game is being tracked.
    pub game: bool,
    pub model: &'a str,
    pub exclusive: bool,
    /// Whether Windows shows the game through a hardware overlay plane (MPO); None: not reported.
    pub mpo: Option<bool>,
    pub mpo_off: Option<&'static str>,
    /// "DXGI", "Direct3D 9"; empty: not known yet.
    pub runtime: &'a str,
    /// Where the readings come from: "ETW".
    pub collector: &'a str,
}

impl Info<'_> {
    pub fn heading(&self) -> String {
        let Some(path) = Path::of(self.model) else { return "WAITING FOR PRESENTATION TELEMETRY".into() };
        let (name, context) = path.names(self.exclusive);
        format!("{} — {name} · {context}", grade_name(Some(path.grade(self.exclusive))))
    }

    /// The overlay's PATH line.
    pub fn path_text(&self) -> String {
        let path = Path::of(self.model);
        let mut out = format!("PATH     {} — ", grade_name(path.map(|path| path.grade(self.exclusive))));
        match path.map(|path| path.names(self.exclusive)) {
            Some((name, context)) => out.extend([name, " · ", context]),
            None if self.model.is_empty() => out.push_str("awaiting presentation model"),
            None => out.push_str(self.model),
        }
        out.push_str(match self.mpo {
            Some(true) => " · MPO ON",
            Some(false) => " · MPO OFF",
            None => " · MPO ?",
        });
        if self.mpo_off.is_some() {
            out.push_str(" · MPO POLICY OFF");
        }
        if !self.runtime.is_empty() {
            out.extend([" · ", self.runtime]);
        }
        out.extend([" · ", self.collector]);
        out
    }

    /// What it means and what to do about it.
    pub fn summary(&self) -> String {
        if !self.game {
            return "Start a game to see how its frames reach the screen.".into();
        }
        if self.model.is_empty() {
            return "Game found. Waiting for Windows to report how it shows frames.".into();
        }
        match Path::of(self.model) {
            Some(Path::HardwareComposed) => {
                "Best path: frames go straight to a hardware overlay plane (MPO), with no extra copy.".into()
            }
            Some(Path::Independent) => {
                "Best path for windowed and borderless games: frames go straight to the screen, \
                 with no extra copy. MPO isn't needed."
                    .into()
            }
            Some(Path::LegacyFlip) if self.exclusive => {
                "Best path: the game looks like exclusive fullscreen, so frames go straight to the screen.".into()
            }
            Some(Path::LegacyFlip) => "Graded GOOD, not BEST: Legacy Flip is only the best path in exclusive \
                 fullscreen, and Flatline can't confirm that here."
                .into(),
            Some(Path::ComposedFlip) => {
                let mut text = String::from(
                    "Works, but Windows (DWM) copies each frame into the desktop first. That adds a little GPU work \
                     and up to one frame of delay.\n\n\
                     Independent Flip skips that copy. To get it:\n\
                     • Play fullscreen or borderless at your screen's native resolution\n\
                     • Keep other windows and pop-ups (Discord, Steam, Game Bar, notifications) off the game\n\
                     • DirectX 10 and 11 games: Windows Settings > System > Display > Graphics > turn on Optimizations \
                     for windowed games",
                );
                if let Some(off) = self.mpo_off {
                    text.push_str(
                        "\n• MPO, another way to skip the copy, is turned off in the registry. A guide or tool may \
                         have set that to stop flicker. If you don't need it, delete it in Registry Editor and restart \
                         the PC:",
                    );
                    for (name, key) in MPO_KEYS {
                        if off.contains(name) {
                            text.extend(["\n", name, " in HKLM > ", key]);
                        }
                    }
                }
                text
            }
            Some(Path::LegacyCopy) => "Works, but each frame is copied through an old, slower path. A flip path is \
                 better. To get one:\n\
                 • Play fullscreen or borderless\n\
                 • DirectX 10 and 11 games: Windows Settings > System > Display > Graphics > turn on Optimizations for \
                 windowed games"
                .into(),
            Some(Path::Gdi) => "GDI copy: the slowest way to show frames. To fix it:\n\
                 • Play fullscreen or borderless\n\
                 • Windows Settings > System > Display > Graphics > turn on Optimizations for windowed games"
                .into(),
            None => "Windows reported a path Flatline can't grade yet.".into(),
        }
    }
}

const MPO_KEYS: [(&str, &str); 2] = [
    ("DisableOverlays", "SYSTEM > CurrentControlSet > Control > GraphicsDrivers"),
    ("OverlayTestMode", "SOFTWARE > Microsoft > Windows > Dwm"),
];

/// The registry values that turn MPO off, by name. Guides and tools set them against flicker. None among the arguments:
/// the value isn't there. OverlayTestMode does it only at 5, DisableOverlays at anything but 0.
pub fn mpo_off_setting(disable_overlays: Option<u32>, overlay_test_mode: Option<u32>) -> Option<&'static str> {
    match (disable_overlays.unwrap_or(0) != 0, overlay_test_mode == Some(5)) {
        (true, true) => Some("DisableOverlays and OverlayTestMode"),
        (true, false) => Some("DisableOverlays"),
        (false, true) => Some("OverlayTestMode"),
        (false, false) => None,
    }
}

/// The Analyzer's "MPO policy". `active`: Windows shows the game through MPO all the same.
pub fn mpo_policy_text(off: Option<&str>, active: bool) -> String {
    match off {
        None => "Driver controlled".into(),
        Some(off) if active => format!("On (Windows ignores {off})"),
        Some(off) => format!("Off in the registry ({off})"),
    }
}

/// The game's graphics API for the overlay, as RTSS shows it: "DX12", "Vulkan", or "DX11 (DXVK)" for DirectX translated
/// to Vulkan. Empty when nothing points to one.
///
/// `present_api`: what Flatline's limiter DLL saw the game present with, which is exact; 0 when it isn't in the game.
/// Otherwise it is worked out from the game's DLLs (full paths) and PresentMon's runtime. `windows_dir` ("C:\Windows")
/// tells Windows' own DirectX DLLs from wrappers such as DXVK; empty: any folder named Windows.
pub fn graphics_api<S: AsRef<str>>(modules: &[S], runtime: &str, present_api: u32, windows_dir: &str) -> String {
    let paths: Vec<String> = modules.iter().map(|path| lower(path.as_ref())).collect();
    let names: Vec<&str> = paths.iter().map(|path| file_name(path)).collect();
    let has = |name: &str| names.contains(&name);
    // Drivers load only while their API is in use, so they tell that from an API that is merely linked. NVIDIA's nvoglv
    // serves both Vulkan and OpenGL.
    let driver = |starts: &[&str]| names.iter().any(|name| starts.iter().any(|start| name.starts_with(start)));
    let vulkan = has("vulkan-1.dll") && driver(&["nvoglv", "amdvlk", "igvk", "vulkan_"]);
    let intel_open_gl = || names.iter().any(|name| name.starts_with("ig") && name.contains("icd"));
    let open_gl = has("opengl32.dll") && (driver(&["nvoglv", "atio6axx", "atioglxx", "amdogl"]) || intel_open_gl());
    let wrapped = wrapped_direct_x(&paths, &lower(windows_dir));

    let exact = match present_api {
        9 if has("d3d8.dll") || wrapped == Some("DX8") => Some("DX8"),
        9 => Some("DX9"),
        10 => Some("DX10"),
        11 => Some("DX11"),
        12 => Some("DX12"),
        20 => Some("Vulkan"),
        30 => Some("OpenGL"),
        _ => None,
    };
    if let Some(exact) = exact {
        return if vulkan && wrapped == Some(exact) { format!("{exact} (DXVK)") } else { exact.into() };
    }

    // NVIDIA's driver shows Vulkan and OpenGL games through a DXGI swap chain ("Layered on DXGI swapchain"), which loads
    // Direct3D 12 and makes PresentMon say DXGI. So a Vulkan or OpenGL driver in use outranks the DirectX DLLs.
    let runtime = lower(runtime);
    let direct3d9 = matches!(runtime.as_str(), "direct3d 9" | "d3d9");
    let neither = !direct3d9 && !matches!(runtime.as_str(), "" | "dxgi");
    if let Some(wrapped) = wrapped.filter(|_| vulkan || (neither && has("vulkan-1.dll"))) {
        return format!("{wrapped} (DXVK)");
    }
    let api = if direct3d9 {
        if has("d3d8.dll") { "DX8" } else { "DX9" }
    } else if neither && has("vulkan-1.dll") && (vulkan || !open_gl) {
        "Vulkan"
    } else if neither && has("opengl32.dll") {
        "OpenGL"
    } else if vulkan {
        "Vulkan"
    } else if open_gl {
        "OpenGL"
    } else if let Some(wrapped) = wrapped {
        wrapped // dgVoodoo2 or d3d8to9 on Windows' own Direct3D.
    } else if has("d3d12core.dll") {
        "DX12" // Loaded with a Direct3D 12 device, while d3d12.dll may only be linked.
    } else {
        let loaded = [
            ("d3d12.dll", "DX12"),
            ("d3d11.dll", "DX11"),
            ("d3d10_1.dll", "DX10"),
            ("d3d10.dll", "DX10"),
            ("vulkan-1.dll", "Vulkan"),
            ("opengl32.dll", "OpenGL"),
            ("d3d9.dll", "DX9"),
            ("d3d8.dll", "DX8"),
        ];
        let last = if runtime == "dxgi" { "DXGI" } else { "" };
        loaded.into_iter().find(|(dll, _)| has(dll)).map_or(last, |(_, api)| api)
    };
    api.into()
}

/// The DirectX version that a DLL from outside Windows' folder stands in for: DXVK, d3d8to9, dgVoodoo2. The oldest wins:
/// d3d8 wraps onto d3d9. Everything in lower case.
fn wrapped_direct_x(paths: &[String], windows_dir: &str) -> Option<&'static str> {
    const WRAPS: [(&str, &str); 6] = [
        ("d3d8.dll", "DX8"),
        ("ddraw.dll", "DX7"),
        ("d3d9.dll", "DX9"),
        ("d3d10core.dll", "DX10"),
        ("d3d11.dll", "DX11"),
        ("dxgi.dll", "DX11"),
    ];
    let windows_dir = windows_dir.trim_end_matches('\\');
    let foreign = |path: &str| {
        if windows_dir.is_empty() {
            return !path.contains("\\windows\\");
        }
        path.strip_prefix(windows_dir).is_none_or(|rest| !rest.starts_with(['\\', '/']))
    };
    let stands_in = |path: &&String| path.contains(['\\', '/']) && foreign(path); // No folder: no telling.
    let rank = |path: &String| WRAPS.iter().position(|(dll, _)| *dll == file_name(path));
    paths.iter().filter(stands_in).filter_map(rank).min().map(|at| WRAPS[at].1)
}

/// The size the game draws at, from the size it presents and a known render scale in percent. At least 1.
pub fn scaled_dimension(present: i32, percent: i32) -> i32 {
    let product = i64::from(present) * i64::from(percent);
    i32::try_from((product + 50).div_euclid(100)).unwrap_or(i32::MAX).max(1)
}
