//! The GPU power alert: colors the reading, warns, and, if the user wants that, lowers the cap or closes the game.
//! Fed about once a second; nothing in here touches Windows.

use flatline_core::settings::Power;

#[derive(Clone, Copy, Debug, Default, PartialEq, Eq)]
pub enum Level {
    #[default]
    Normal,
    Yellow,
    Red,
}

/// What is shown of it.
#[derive(Clone, Copy, Debug, Default, PartialEq, Eq)]
pub struct PowerView {
    pub level: Level,
    pub watts: i32,
    /// Over the alert now, or it ended less than 10 seconds ago.
    pub alert: bool,
    /// The game's cap was lowered.
    pub capped: bool,
    /// The user wants the cap lowered, but this game's limiter can't do that while it runs.
    pub cannot_cap: bool,
    /// Seconds until the game closes.
    pub closing: Option<u32>,
}

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum Act {
    Sound,
    /// Lower this game's cap.
    Cap(u32),
    /// Ask this game's windows to close, so it can offer to save.
    Close(u32),
}

const RISE: u32 = 3;
const FALL: u32 = 5;
/// Watts under a level before it counts as over.
const SLACK: i32 = 20;
const SHOWN_AFTER_MS: u64 = 10_000;
/// Readings well under the alert until the sound may come again, and the least time between two.
const REARM: u32 = 30;
const SOUND_MS: u64 = 60_000;

#[derive(Debug)]
pub struct Guard {
    level: Level,
    rising: u32,
    falling: u32,
    watts: i32,
    above: u32,
    below: u32,
    alerting: bool,
    alert_until: u64,
    sound_ready: bool,
    sound_at: Option<u64>,
    /// The game with a lowered cap, and the one with a countdown and its end. 0: none.
    pub capped: u32,
    closing: u32,
    close_at: u64,
    /// The user stopped the countdown for this game, or it was already asked: once per run.
    not_again: u32,
    cannot_cap: bool,
}

impl Default for Guard {
    fn default() -> Self {
        Self {
            level: Level::Normal,
            rising: 0,
            falling: 0,
            watts: 0,
            above: 0,
            below: 0,
            alerting: false,
            alert_until: 0,
            sound_ready: true,
            sound_at: None,
            capped: 0,
            closing: 0,
            close_at: 0,
            not_again: 0,
            cannot_cap: false,
        }
    }
}

impl Guard {
    pub fn wanted(set: &Power) -> bool {
        set.alert_w > 0
    }

    /// `game`: the one running, 0 for none; `can_cap`: Flatline's own limiter works in it. `watts`: None without a
    /// fresh reading.
    pub fn tick(&mut self, set: &Power, watts: Option<f64>, game: u32, can_cap: bool, now: u64) -> Vec<Act> {
        let mut acts = Vec::new();
        if self.capped != 0 && self.capped != game {
            self.capped = 0;
        }
        if self.closing != 0 && self.closing != game {
            (self.closing, self.close_at) = (0, 0);
        }
        if set.alert_w <= 0 {
            (self.alerting, self.alert_until, self.above) = (false, 0, 0);
            (self.closing, self.close_at) = (0, 0);
            self.cannot_cap = false;
        }
        if set.yellow_w <= 0 && set.red_w <= 0 {
            self.level = Level::Normal;
        }
        if let Some(watts) = watts {
            self.watts = watts.round() as i32;
            self.color(set);
            if set.alert_w > 0 {
                self.alert(set, game, can_cap, now, &mut acts);
            }
        }
        if self.closing != 0 && now >= self.close_at {
            acts.push(Act::Close(self.closing));
            self.not_again = self.closing;
            (self.closing, self.close_at) = (0, 0);
        }
        acts
    }

    fn color(&mut self, set: &Power) {
        let w = self.watts;
        let target = match () {
            _ if set.red_w > 0 && w >= set.red_w => Level::Red,
            _ if set.yellow_w > 0 && w >= set.yellow_w => Level::Yellow,
            _ => Level::Normal,
        };
        let edge = if self.level == Level::Red { set.red_w } else { set.yellow_w };
        if target as u8 > self.level as u8 {
            self.falling = 0;
            self.rising += 1;
            if self.rising >= RISE {
                (self.level, self.rising) = (target, 0);
            }
        } else if (target as u8) < self.level as u8 && (edge <= 0 || w < edge - SLACK) {
            self.rising = 0;
            self.falling += 1;
            if self.falling >= FALL {
                (self.level, self.falling) = (target, 0);
            }
        } else {
            (self.rising, self.falling) = (0, 0);
        }
    }

    fn alert(&mut self, set: &Power, game: u32, can_cap: bool, now: u64, acts: &mut Vec<Act>) {
        let after = |delay: i32| delay.max(1) as u32;
        let over = self.watts >= set.alert_w;
        self.above = if over { self.above + 1 } else { 0 };
        self.below = if self.watts < set.alert_w - SLACK { self.below + 1 } else { 0 };
        self.sound_ready |= self.below >= REARM;
        if self.above >= after(set.alert_delay) {
            self.alerting = true;
            if self.sound_ready && self.sound_at.is_none_or(|at| now - at >= SOUND_MS) {
                (self.sound_at, self.sound_ready) = (Some(now), false);
                acts.push(Act::Sound);
            }
        } else if self.alerting && !over {
            self.alerting = false;
            self.alert_until = now + SHOWN_AFTER_MS;
        }
        // The danger is over before the countdown is: the game stays open.
        if self.below >= FALL {
            (self.closing, self.close_at) = (0, 0);
        }
        let due = set.cap && self.above >= after(set.cap_delay) && game != 0 && self.capped != game;
        if due && can_cap {
            self.capped = game;
            acts.push(Act::Cap(game));
        }
        self.cannot_cap = due && !can_cap;
        let close = set.close && self.above >= after(set.close_delay);
        if close && game != 0 && self.closing == 0 && self.not_again != game {
            self.closing = game;
            self.close_at = now + set.countdown.max(0) as u64 * 1000;
            acts.push(Act::Sound);
        }
    }

    /// The overlay shortcut stops a countdown first, then a lowered cap. False: there was neither.
    pub fn cancel(&mut self) -> bool {
        if self.closing != 0 {
            self.not_again = self.closing;
            (self.closing, self.close_at) = (0, 0);
        } else if self.capped != 0 {
            self.capped = 0;
        } else {
            return false;
        }
        true
    }

    pub fn view(&self, now: u64) -> PowerView {
        PowerView {
            level: self.level,
            watts: self.watts,
            alert: self.alerting || now < self.alert_until,
            capped: self.capped != 0,
            cannot_cap: self.cannot_cap,
            closing: (self.closing != 0).then(|| (self.close_at.saturating_sub(now) as u32).div_ceil(1000)),
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    fn set() -> Power {
        Power {
            yellow_w: 300,
            red_w: 400,
            alert_w: 450,
            sound: true,
            overlay_alert: true,
            alert_delay: 3,
            cap: true,
            cap_fps: 60,
            cap_delay: 5,
            close: true,
            close_delay: 8,
            countdown: 10,
        }
    }

    #[test]
    fn a_spike_does_nothing_and_a_lasting_one_goes_step_by_step() {
        let (mut g, set) = (Guard::default(), set());
        let mut now = 0;
        let mut feed = |g: &mut Guard, w: f64, n: usize| {
            let mut all = Vec::new();
            for _ in 0..n {
                now += 1000;
                all.extend(g.tick(&set, Some(w), 7, true, now));
            }
            (all, now)
        };
        assert_eq!(feed(&mut g, 500.0, 2).0, []);
        let (acts, now) = feed(&mut g, 200.0, 1);
        assert_eq!((acts, g.view(now)), (vec![], PowerView { watts: 200, ..PowerView::default() }));
        let (acts, now) = feed(&mut g, 500.0, 5);
        assert_eq!(acts, [Act::Sound, Act::Cap(7)]);
        let view = g.view(now);
        assert_eq!((view.level, view.alert, view.capped, view.closing), (Level::Red, true, true, None));
        let (acts, now) = feed(&mut g, 500.0, 3);
        assert_eq!(acts, [Act::Sound]);
        assert_eq!(g.view(now).closing, Some(10));
        assert_eq!(feed(&mut g, 500.0, 10).0, [Act::Close(7)]);
        // Asked once: the game may be asking whether to save.
        assert_eq!(feed(&mut g, 500.0, 60).0, []);
    }

    #[test]
    fn the_shortcut_stops_the_countdown_then_the_cap() {
        let (mut g, set) = (Guard::default(), set());
        for i in 1..=9 {
            g.tick(&set, Some(500.0), 7, true, i * 1000);
        }
        assert!(g.view(9000).closing.is_some() && g.view(9000).capped);
        assert!(g.cancel() && g.view(9000).closing.is_none() && g.view(9000).capped);
        assert!(g.cancel() && !g.view(9000).capped);
        assert!(!g.cancel());
    }

    #[test]
    fn the_game_stays_open_when_power_drops_during_the_countdown() {
        let (mut g, set) = (Guard::default(), set());
        let mut now = 0;
        let mut feed = |g: &mut Guard, w: f64, n: usize| {
            let acts: Vec<Act> = (0..n)
                .flat_map(|_| {
                    now += 1000;
                    g.tick(&set, Some(w), 7, true, now)
                })
                .collect();
            (acts.contains(&Act::Close(7)), g.view(now).closing)
        };
        assert_eq!(feed(&mut g, 500.0, 8), (false, Some(10)));
        assert_eq!(feed(&mut g, 200.0, 4), (false, Some(6)));
        assert_eq!(feed(&mut g, 200.0, 10), (false, None));
        // The next time it lasts, it counts down again.
        assert_eq!(feed(&mut g, 500.0, 8), (false, Some(10)));
        assert!(feed(&mut g, 500.0, 10).0);
    }

    #[test]
    fn says_when_the_cap_cannot_be_lowered() {
        let (mut g, set) = (Guard::default(), set());
        for i in 1..=6 {
            let acts = g.tick(&set, Some(500.0), 7, false, i * 1000);
            assert!(!acts.contains(&Act::Cap(7)));
        }
        assert!(g.view(6000).cannot_cap && !g.view(6000).capped);
        // The game is gone: nothing left to do for it.
        g.tick(&set, None, 0, false, 7000);
        assert_eq!(g.capped, 0);
    }
}
