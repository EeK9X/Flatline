//! Which upscaler a game has loaded, from its module names. A loaded DLL means the game can use it; some games keep it
//! loaded after it is switched off.

use crate::text::{file_name, lower};

#[derive(Clone, Debug, Default, PartialEq, Eq)]
pub struct Upscaler {
    /// "DLSS", "XeSS", "FSR"; empty when none.
    pub name: &'static str,
    /// The DLL whose version is worth showing.
    pub module: String,
    pub frame_generation: bool,
    pub ray_reconstruction: bool,
    pub super_resolution: bool,
    /// DLSS Super Resolution loaded from the driver's store.
    pub driver_module: String,
}

/// DLSS the NVIDIA driver supplies instead of the game's own file (the NVIDIA app's "DLSS Override" or DLSSX). The driver
/// keeps these under %ProgramData%\NVIDIA\NGX\models\<feature>\versions\<n>\files\.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum DriverDlss {
    SuperResolution,
    RayReconstruction,
    FrameGeneration,
}

pub fn driver_dlss(path: &str) -> Option<DriverDlss> {
    let path = lower(path).replace('/', "\\");
    let features = [
        ("dlssd", DriverDlss::RayReconstruction),
        ("dlssg", DriverDlss::FrameGeneration),
        ("dlss", DriverDlss::SuperResolution),
    ];
    features.into_iter().find(|(name, _)| path.contains(&format!("ngx\\models\\{name}\\"))).map(|(_, feature)| feature)
}

/// A folder number in the driver's store, for picking the newest: major << 16 | minor << 8 | patch.
pub fn driver_folder_number(name: &str) -> Option<u32> {
    let digits = (1..=9).contains(&name.len()) && name.bytes().all(|c| c.is_ascii_digit());
    if digits { name.parse().ok().filter(|n| *n > 0) } else { None }
}

/// The version in the store's folder number: "versions\20317184\" is 310.4.0.
pub fn driver_folder_version(path: &str) -> Option<String> {
    let path = lower(path).replace('/', "\\");
    let (_, rest) = path.split_once("\\versions\\")?;
    let number = driver_folder_number(rest.split('\\').next()?)?;
    (number >> 16 > 0).then(|| format!("{}.{}.{}", number >> 16, (number >> 8) & 0xFF, number & 0xFF))
}

/// `modules` are file names or full paths.
pub fn detect<S: AsRef<str>>(modules: &[S]) -> Upscaler {
    let (mut dlss, mut xess, mut fsr) = (Upscaler::default(), Upscaler::default(), Upscaler::default());
    let first = |module: &mut String, path: &str| {
        if module.is_empty() {
            path.clone_into(module);
        }
    };
    for path in modules.iter().map(AsRef::as_ref) {
        let name = lower(file_name(path));
        match driver_dlss(path) {
            Some(DriverDlss::SuperResolution) => {
                dlss.super_resolution = true;
                path.clone_into(&mut dlss.driver_module);
            }
            Some(DriverDlss::RayReconstruction) => dlss.ray_reconstruction = true,
            Some(DriverDlss::FrameGeneration) => dlss.frame_generation = true,
            None if name == "nvngx_dlss.dll" => {
                dlss.super_resolution = true;
                path.clone_into(&mut dlss.module);
            }
            None if name == "nvngx_dlssg.dll" => dlss.frame_generation = true,
            None if name == "nvngx_dlssd.dll" => {
                dlss.ray_reconstruction = true;
                first(&mut dlss.module, path);
            }
            None if name.starts_with("libxess") => {
                xess.name = "XeSS";
                first(&mut xess.module, path);
            }
            None if name.starts_with("amd_fidelityfx") || name.starts_with("ffx_fsr") => {
                fsr.name = "FSR";
                first(&mut fsr.module, path);
                fsr.frame_generation |= name.contains("framegeneration");
            }
            None => {}
        }
    }
    if dlss.super_resolution || dlss.ray_reconstruction {
        dlss.name = "DLSS";
        return dlss;
    }
    match [xess, fsr].into_iter().find(|found| !found.name.is_empty()) {
        Some(found) => found,
        None => Upscaler { frame_generation: dlss.frame_generation, ..Upscaler::default() },
    }
}

/// The quality mode for the overlay, from `PacerBlock::upscaler_quality`; empty when unknown.
pub fn quality_name(quality: i32, dlss: bool) -> &'static str {
    match quality {
        1 if dlss => "DLAA",
        1 => "Native AA",
        2 => "Ultra quality+",
        3 => "Ultra quality",
        4 => "Quality",
        5 => "Balanced",
        6 => "Performance",
        7 => "Ultra perf",
        _ => "",
    }
}

/// The DLSS file's own choice for the mode, as the driver profile says it.
const PRESET_DEFAULT: i32 = 0xFF_FFFE;
const PRESET_LATEST: i32 = 0xFF_FFFF;

/// A DLSS render preset: "K", "Default", "Latest" (the NVIDIA app's override); empty when unknown.
pub fn preset_name(preset: i32) -> String {
    match preset {
        0 | PRESET_DEFAULT => "Default".into(),
        PRESET_LATEST => "Latest".into(),
        1..=26 => char::from(b'A' + (preset - 1) as u8).into(),
        _ => String::new(),
    }
}

/// Where one DLSS part's preset can come from; -1 when unknown.
#[derive(Clone, Copy, Debug)]
pub struct PresetSource {
    /// The game has this part loaded.
    pub used: bool,
    /// What the driver says it applied.
    pub applied: i32,
    /// Forced in the driver profile (NVIDIA app, DLSSX); 0: not forced.
    pub forced: i32,
    /// The game's own hint, read in the game by the limiter.
    pub game: i32,
}

impl Default for PresetSource {
    fn default() -> Self {
        Self { used: false, applied: -1, forced: -1, game: -1 }
    }
}

impl PresetSource {
    /// The preset the part ends up with: applied, then forced, then the game's own.
    pub fn effective(&self) -> i32 {
        match *self {
            Self { applied, .. } if applied > 0 => applied,
            Self { forced, .. } if forced > 0 && forced != PRESET_DEFAULT => forced,
            Self { game, .. } if game >= 0 => game,
            Self { forced: PRESET_DEFAULT, .. } => PRESET_DEFAULT,
            _ => -1,
        }
    }
}

/// The overlay's preset: "K" when only Super Resolution is in use, else each part in use, "SR K · RR E · FG B" ("—" for
/// a part not known). Empty when no part is in use or none is known.
pub fn preset_summary(sr: &PresetSource, rr: &PresetSource, fg: &PresetSource) -> String {
    let used: Vec<(&str, String)> = [("SR", sr), ("RR", rr), ("FG", fg)]
        .into_iter()
        .filter(|(_, source)| source.used)
        .map(|(label, source)| (label, preset_name(source.effective())))
        .collect();
    if used.iter().all(|(_, name)| name.is_empty()) {
        return String::new();
    }
    if let [("SR", name)] = &used[..] {
        return name.clone();
    }
    // A no-break space: never wrap between a part and its preset.
    let part = |(label, name): &(&str, String)| format!("{label}\u{A0}{}", if name.is_empty() { "—" } else { name });
    used.iter().map(part).collect::<Vec<_>>().join(" · ")
}

/// "Q · K · FG": the parts that are known.
pub fn detail(parts: &[&str]) -> String {
    parts.iter().copied().filter(|part| !part.is_empty()).collect::<Vec<_>>().join(" · ")
}
