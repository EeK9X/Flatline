//! Frame events Windows dropped before Flatline could read them. Its event trace has a fixed amount of memory: a very
//! busy PC can fill it, and the gap then looks like a long frame.

#[derive(Clone, Copy, Debug, Default, PartialEq, Eq)]
pub struct Loss {
    /// Single events.
    pub events: u64,
    /// Whole buffers, many events each.
    pub buffers: u64,
    /// Windows gave the count at least once; without it, 0 proves nothing.
    pub read: bool,
}

impl Loss {
    pub fn add(&mut self, more: Loss) {
        self.events += more.events;
        self.buffers += more.buffers;
        self.read |= more.read;
    }

    /// The Analyzer's line; None when nothing was dropped.
    pub fn warning(&self) -> Option<String> {
        let (count, what, of) = match self {
            Loss { events: 0, buffers: 0, .. } => return None,
            Loss { events: 0, buffers, .. } => (buffers, "block", " of frame events"),
            Loss { events, .. } => (events, "frame event", ""),
        };
        let s = if *count == 1 { "" } else { "s" };
        Some(format!(
            "Windows dropped {count} {what}{s}{of} in this session, usually because the PC was too busy. Some spikes may be \
             gaps in the data, not stutter."
        ))
    }

    /// The report's line, always there, so it shows whether the measurement is complete.
    pub fn report(&self) -> String {
        if !self.read {
            return "Dropped by Windows: not read".into();
        }
        format!("Dropped by Windows: {} events, {} buffers", self.events, self.buffers)
    }
}

/// Turns the trace's running totals into what is new since the last reading. A new trace counts from 0 again, so it
/// gets a new counter.
#[derive(Clone, Copy, Debug, Default)]
pub struct Counter {
    events: u32,
    buffers: u32,
}

impl Counter {
    pub fn update(&mut self, events: u32, buffers: u32) -> Loss {
        // Right across a wrap of Windows' 32-bit counters too.
        let new = Loss {
            events: events.wrapping_sub(self.events).into(),
            buffers: buffers.wrapping_sub(self.buffers).into(),
            read: true,
        };
        *self = Self { events, buffers };
        new
    }
}
