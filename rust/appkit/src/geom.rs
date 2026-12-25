//! Rectangles in layout units (96-dpi pixels before scaling).

#[derive(Clone, Copy, Debug, Default, PartialEq)]
pub struct Rect {
    pub x: f32,
    pub y: f32,
    pub w: f32,
    pub h: f32,
}

pub const fn rect(x: f32, y: f32, w: f32, h: f32) -> Rect {
    Rect { x, y, w, h }
}

impl Rect {
    pub fn right(&self) -> f32 {
        self.x + self.w
    }
    pub fn bottom(&self) -> f32 {
        self.y + self.h
    }
    pub fn contains(&self, x: f32, y: f32) -> bool {
        x >= self.x && y >= self.y && x < self.right() && y < self.bottom()
    }
    /// Smaller on every side by `d` (larger when negative).
    pub fn inset(&self, d: f32) -> Rect {
        self.inset_xy(d, d)
    }
    pub fn inset_xy(&self, dx: f32, dy: f32) -> Rect {
        rect(self.x + dx, self.y + dy, (self.w - 2.0 * dx).max(0.0), (self.h - 2.0 * dy).max(0.0))
    }
    pub fn moved(&self, dx: f32, dy: f32) -> Rect {
        rect(self.x + dx, self.y + dy, self.w, self.h)
    }
    /// Cuts `h` off the top and returns it; `self` keeps the rest. Stacks rows without counting y by hand.
    pub fn take_top(&mut self, h: f32) -> Rect {
        let r = rect(self.x, self.y, self.w, h);
        self.y += h;
        self.h -= h;
        r
    }
    pub fn take_left(&mut self, w: f32) -> Rect {
        let r = rect(self.x, self.y, w, self.h);
        self.x += w;
        self.w -= w;
        r
    }
    pub fn take_right(&mut self, w: f32) -> Rect {
        self.w -= w;
        rect(self.right(), self.y, w, self.h)
    }
    /// A box of this size, centered from top to bottom at the left edge.
    pub fn v_center(&self, w: f32, h: f32) -> Rect {
        rect(self.x, self.y + (self.h - h) / 2.0, w, h)
    }
    /// `n` equal columns with `gap` between them.
    pub fn column(&self, i: usize, n: usize, gap: f32) -> Rect {
        let w = (self.w - gap * (n as f32 - 1.0)) / n as f32;
        rect(self.x + i as f32 * (w + gap), self.y, w, self.h)
    }
    pub fn intersect(&self, o: &Rect) -> Rect {
        let (x, y) = (self.x.max(o.x), self.y.max(o.y));
        rect(x, y, (self.right().min(o.right()) - x).max(0.0), (self.bottom().min(o.bottom()) - y).max(0.0))
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn cutting_keeps_the_rest() {
        let mut r = rect(10.0, 10.0, 100.0, 50.0);
        assert_eq!(r.take_top(20.0), rect(10.0, 10.0, 100.0, 20.0));
        assert_eq!(r.take_right(30.0), rect(80.0, 30.0, 30.0, 30.0));
        assert_eq!(r.take_left(10.0), rect(10.0, 30.0, 10.0, 30.0));
        assert_eq!(r, rect(20.0, 30.0, 60.0, 30.0));
    }

    #[test]
    fn columns_fill_the_width() {
        let r = rect(0.0, 0.0, 110.0, 10.0);
        assert_eq!(r.column(1, 2, 10.0), rect(60.0, 0.0, 50.0, 10.0));
    }
}
