//! The in-game overlay: a click-through window on top of the game.

use crate::live::Live;
use crate::shared::Config;

/// Why the overlay is on screen.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum Show {
    /// Over the game in front.
    Game,
    /// The Overlay tab is open: on the display Flatline's window is on (an HMONITOR), with sample values where nothing
    /// is measured.
    Preview(isize),
    /// Only `Live::notice`.
    Notice,
    Hidden,
}

#[derive(Default)]
pub struct Overlay {
    /// More rows than fit on the display.
    pub too_tall: bool,
    /// How often it was drawn, and the time that took in ticks of the performance counter.
    pub draws: u64,
    pub draw_ticks: u64,
}

impl Overlay {
    /// Draws it again. Called on the engine's thread, up to ten times a second.
    pub fn draw(&mut self, _live: &Live, _config: &Config, _show: Show) {}
}
