//! Measures the game, draws the overlay and holds the caps, on a thread of its own.

use crate::shared::Shared;
use std::sync::Arc;

/// What the window asks the engine to do.
pub enum Ask {
    RemoveCaps,
}

/// What the engine shows the window.
#[derive(Clone, Default)]
pub struct Live {
    pub overlay_too_tall: bool,
    /// Games with a cap in the NVIDIA driver from Flatline.
    pub capped_games: usize,
    pub caps_message: String,
}

pub fn start(_shared: Arc<Shared>) {}
