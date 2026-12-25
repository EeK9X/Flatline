//! The HDR tab.

use crate::app::Flatline;
use appkit::geom::Rect;
use appkit::ui::Ui;

#[derive(Default)]
pub struct Hdr;

impl Flatline {
    pub fn hdr_tab(&mut self, _ui: &mut Ui, _area: Rect) {}
}
