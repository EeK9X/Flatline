//! The G-SYNC tab.

use crate::app::Flatline;
use appkit::geom::Rect;
use appkit::ui::Ui;

#[derive(Default)]
pub struct Gsync;

impl Flatline {
    pub fn gsync_tab(&mut self, _ui: &mut Ui, _area: Rect) {}
}
