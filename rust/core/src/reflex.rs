//! Does the running game support NVIDIA Reflex? Reflex games carry NVIDIA's PCL Stats code (formerly Reflex Stats),
//! which reports Reflex's markers to Windows' event tracing. Flatline looks for it three ways, cheapest first:
//! 1. DLLs the game has loaded: Streamline's Reflex and PCL plug-ins, NVIDIA's Vulkan Reflex layer, Unity's NVIDIA
//!    plug-in, and DLSS Frame Generation (which only runs with Reflex on).
//! 2. The game's own files: the provider's name and ID inside the exe or its DLLs.
//! 3. Reflex markers arriving while the game runs (the strongest sign, and the only one for encrypted files).

use crate::text::{file_name, lower};

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum Sign {
    Markers,
    Streamline,
    VulkanLayer,
    UnityPlugin,
    FrameGeneration,
    GameFiles,
}

impl Sign {
    /// What the overlay and reports say.
    pub fn text(self) -> &'static str {
        match self {
            Self::Markers => "Reflex markers from the game",
            Self::Streamline => "NVIDIA Streamline Reflex",
            Self::VulkanLayer => "NVIDIA Reflex for Vulkan",
            Self::UnityPlugin => "NVIDIA Unity plug-in",
            Self::FrameGeneration => "DLSS Frame Generation (needs Reflex)",
            Self::GameFiles => "Reflex in the game's files",
        }
    }

    /// The first loaded DLL that means the game has Reflex. Names or full paths, any case.
    pub fn from_modules<S: AsRef<str>>(modules: &[S]) -> Option<Self> {
        modules.iter().find_map(|module| match lower(file_name(module.as_ref())).as_str() {
            "sl.reflex.dll" | "sl.pcl.dll" => Some(Self::Streamline),
            "nvlowlatencyvk.dll" => Some(Self::VulkanLayer),
            "nvunityplugin.dll" => Some(Self::UnityPlugin),
            "nvngx_dlssg.dll" | "sl.dlss_g.dll" => Some(Self::FrameGeneration),
            _ => None,
        })
    }
}

/// The signs found so far, combined into one answer.
#[derive(Clone, Copy, Debug, Default, PartialEq)]
pub struct Reflex {
    pub module: Option<Sign>,
    /// None while the game's files are still being read.
    pub in_files: Option<bool>,
    pub markers: bool,
}

impl Reflex {
    /// The best sign there is.
    pub fn sign(&self) -> Option<Sign> {
        let files = (self.in_files == Some(true)).then_some(Sign::GameFiles);
        self.markers.then_some(Sign::Markers).or(self.module).or(files)
    }

    /// None while it isn't known yet.
    pub fn supported(&self) -> Option<bool> {
        if self.sign().is_some() { Some(true) } else { self.in_files }
    }
}

/// NVIDIA's event provider ID as stored in memory, its name and its event names.
const PROVIDER_ID: [u8; 16] =
    [0x06, 0x6F, 0x21, 0x0D, 0xA6, 0x82, 0x49, 0x4D, 0xBC, 0x4F, 0x8F, 0x38, 0xAE, 0x56, 0xEF, 0xAB];
const NAMES: [&[u8]; 4] =
    [b"PCLStatsEvent", b"ReflexStatsEvent", b"PCLStatsTraceLoggingProvider", b"ReflexStatsTraceLoggingProvider"];

/// Whether a file's bytes hold NVIDIA's PCL Stats or Reflex Stats code.
pub fn in_file(data: &[u8]) -> bool {
    // One pass: three letters rare in programs start the check. All four names hold "Stats", the ID starts with 06 6F.
    let mut rest = data;
    let mut done = 0;
    while let Some(at) = rest.iter().position(|b| *b == b'P' || *b == b'R' || *b == PROVIDER_ID[0]) {
        let here = &data[done + at..];
        if here.starts_with(&PROVIDER_ID) || NAMES.iter().any(|name| here.starts_with(name)) {
            return true;
        }
        done += at + 1;
        rest = &data[done..];
    }
    false
}

/// The game's install folder, lower case with a trailing backslash: the exe's folder, or the folder above a
/// "binaries\win64" style one. Empty when `exe` has no folder.
pub fn install_folder(exe: &str) -> String {
    let path = lower(exe).replace('/', "\\");
    let Some(slash) = path.rfind('\\') else { return String::new() };
    let folder = &path[..=slash];
    for tail in ["\\binaries\\win64\\", "\\binaries\\wingdk\\", "\\binaries\\win32\\"] {
        // <game>\<Project>\Binaries\Win64\game.exe (Unreal): the game is one folder further up.
        if let Some(project) = folder.strip_suffix(tail).filter(|project| !project.is_empty()) {
            let up = project.rfind('\\').map_or(project, |at| &project[..at]);
            return format!("{up}\\");
        }
    }
    match folder.strip_suffix("\\bin\\x64\\") {
        Some(game) if !game.is_empty() => format!("{game}\\"),
        _ => folder.to_owned(),
    }
}

/// Which DLLs of a game are worth reading: the game's own, not Windows', the driver's or an overlay's. The folders are
/// lower case with a trailing backslash. A drive root is no install folder: it would take in everything.
pub fn is_games_own(module: &str, game_folder: &str, windows_folder: &str) -> bool {
    let path = lower(module).replace('/', "\\");
    let windows = !windows_folder.is_empty() && path.starts_with(windows_folder);
    game_folder.len() >= 4 && !windows && path.starts_with(game_folder)
}
