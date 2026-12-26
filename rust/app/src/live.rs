//! What the engine knows, as the overlay and the window show it. The engine keeps one and hands out copies.

use crate::drs::DlssState;
use crate::game::Game;
use crate::limiter;
use crate::power::PowerView;
use crate::sensors;
use crate::session::{LatencyView, Verified};
use flatline_core::frame_gen;
use flatline_core::frames::{Frame, Stats};
use flatline_core::hdr;
use flatline_core::latency::Metric;
use flatline_core::other_gpu::Gpu;
use flatline_core::overlays::Finding;
use flatline_core::reflex::Reflex;
use flatline_core::trace_loss::Loss;
use std::sync::Arc;

#[derive(Clone, Default, PartialEq)]
pub struct Live {
    /// The user stopped everything for now.
    pub paused: bool,
    /// The game is in front.
    pub in_front: bool,
    /// The game being measured; stays while another window is in front.
    pub game: Option<Arc<Game>>,
    pub measured: Measured,
    pub latency: LatencyView,
    /// The overlay's automatic latency row: the best metric this game has.
    pub latency_choice: Option<Metric>,
    pub limiter: limiter::View,
    pub others: Around,
    /// What the NVIDIA driver did with DLSS in the game; None: not read.
    pub dlss: Option<DlssState>,
    pub sensors: sensors::Values,
    /// The memory the game occupies now, in GB. Read only while the overlay shows it.
    pub game_ram_gb: Option<f64>,
    pub power: PowerView,
    /// The game's display, or else the one Flatline's window is on; None: Windows doesn't say.
    pub display: Option<hdr::Display>,
    /// None: no game runs.
    pub hdr_game: Option<hdr::Game>,
    pub hdr_compare: bool,
    /// The AMD or Intel card, on a PC without an NVIDIA one.
    pub other_gpu: Option<Gpu>,
    /// What the NVIDIA driver has for G-SYNC; None: no NVIDIA card.
    pub gsync: Option<crate::vrr::Values>,
    /// A short message, such as what a shortcut did. The overlay shows it even with nothing else on.
    pub notice: String,
    /// The display the notice belongs to; 0: the game's.
    pub notice_monitor: isize,
    /// The overlay has more rows than fit on the display.
    pub overlay_too_tall: bool,

    /// Games with a cap in the NVIDIA driver from Flatline.
    pub capped_games: usize,
    pub caps_message: String,
    /// Apps with a fixed refresh rate in the driver; None: not asked yet.
    pub fixed_refresh: Option<Result<Vec<String>, String>>,
    /// Why the last change of one app failed.
    pub fixed_refresh_error: String,
    /// The driver's Vulkan/OpenGL present method; None: not asked yet.
    pub present_method: Option<Result<i32, String>>,

    /// The normal Flatline runs too: this one leaves the games' caps to it.
    pub normal_runs: bool,
    /// Counts the answers to "Check other apps".
    pub checks: u32,
    /// Counts the reports asked for with the shortcut or the button. The rest of this is complete then.
    pub reports: u32,
    /// Only for a report: when the session started, its latencies, and Flatline's own use of the processor.
    pub started: String,
    pub latency_report: String,
    pub cpu_use: String,
    /// The last app in front that was no game, and why, for the report.
    pub skipped: String,
}

/// The session: everything measured since the game came to the front first.
#[derive(Clone, Default, PartialEq)]
pub struct Measured {
    /// 0: none.
    pub pid: u32,
    pub exe: String,
    /// Over the last half second, the last ten seconds, and all of it.
    pub fast: Stats,
    pub recent: Stats,
    pub whole: Stats,
    /// Real and generated frames, over ten seconds and all of it. `rates`: now.
    pub rates: Option<frame_gen::Rates>,
    pub generated: (frame_gen::Summary, frame_gen::Summary),
    /// The last ten seconds, oldest first, and the ticks per second of their `qpc`.
    pub graph: Arc<Vec<Frame>>,
    pub frequency: u64,
    /// The oldest frames were dropped to save memory.
    pub truncated: bool,
    pub loss: Loss,
    /// Takes the place of the Analyzer's status line; empty: nothing special.
    pub message: String,
    pub verifying: bool,
    pub verified: Verified,
}

/// What else runs around the game.
#[derive(Clone, Default, PartialEq)]
pub struct Around {
    pub pid: u32,
    pub findings: Vec<Finding>,
    /// The conflicting programs that can be closed: name and number.
    pub closable: Vec<(&'static str, u32)>,
    /// The overlay says until then (`appkit::sys::ticks`) that they run.
    pub notice_until: u64,
    pub reflex: Reflex,
    /// False when anti-cheat blocks looking inside the game.
    pub modules_readable: bool,
    /// A game runs, and nothing in or around it generates frames.
    pub no_frame_gen: bool,
}
