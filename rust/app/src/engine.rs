//! Measures the game, draws the overlay and holds the caps, on a thread of its own.

use crate::drs::Job;
use crate::shared::Shared;
use std::sync::Arc;

pub use crate::live::Live;

/// What the window asks the engine to do.
pub enum Ask {
    /// Stop or go on measuring and capping.
    Pause(bool),
    /// The app the limiter works on; None: the game in front.
    Pick(Option<(u32, String)>),
    /// The cap slider's value while it moves; 0: it was let go.
    Drag(i32),
    RemoveCaps,
    /// Something for the NVIDIA driver (fixed refresh, present method). The answers are in `Live`.
    Driver(Job),
    /// The G-SYNC values in the registry changed.
    GsyncChanged,
    /// Record a side of the latency comparison: 0 before, 1 after.
    RecordLatency(usize),
    ClearLatency,
    /// Compare with PresentMon for a minute.
    Verify,
    /// Start the session over.
    Reset,
    /// Look at everything around the game again.
    CheckOthers,
    /// Close a conflicting program: its number.
    CloseOther(u32),
    /// Put the game on "Never treat as games", or take it off again.
    NotAGame,
    /// Show the left half of the game without the HDR fixes.
    HdrCompare(bool),
    /// Fill `Live` for a report and count `Live::reports` up.
    Report,
}

pub fn start(_shared: Arc<Shared>) {}
