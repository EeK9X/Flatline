//! The G-SYNC tab: what the NVIDIA driver does with variable refresh, the Vulkan/OpenGL present method, and apps that
//! flicker. On an AMD or Intel card, only what its driver says.

use crate::app::{Flatline, TIMER_DRIVER};
use crate::drs::{self, Driver, Job};
use crate::engine::{Ask, Live};
use crate::form::{Button, Form, button};
use crate::shared::{Config, NEWS};
use crate::vrr::{self, Tweaks};
use crate::win;
use appkit::canvas::{Canvas as _, Font, LEFT};
use appkit::dialog::{CANCEL, Dialog, OK};
use appkit::geom::{Rect, rect};
use appkit::sys::{self, ticks};
use appkit::ui::{Id, Kind, Ui};
use appkit::window::Item;
use flatline_core::gsync::{self, PRESENT_LAYERED, SPLIT_DEFAULT, SPLIT_LOWEST, TWEAKS, fps_text};
use flatline_core::text::{file_name, flicker_app_list, lower, remove_from_list, split_list, toggle_list_item};
use flatline_core::{games, other_gpu};
use std::collections::{BTreeMap, BTreeSet};
use std::sync::{Arc, Mutex, PoisonError};
use windows::Win32::UI::WindowsAndMessaging::*;

const SCROLL: Id = 1599;
// A list takes as many numbers as it has lines.
const LISTS: Id = 1500;
const APPLY_AGAIN: Id = 1410;
const RESTART: Id = 1411;
const DEFAULTS: Id = 1412;
const PRESENT_HEAD: Id = 1413;
const PRESENT_TEXT: Id = 1414;
const PRESENT: Id = 1415;
const ADD: Id = 1416;
const REMOVE: Id = 1417;
const APPS: Id = 1420;

const SMOOTHING: usize = 1;
const INDENT: f32 = 24.0;
const MAX_APPS: usize = 24;
const COMMON: [(&str, &str); 4] = [
    ("xboxpcapp.exe", "Xbox app"),
    ("msedge.exe", "Microsoft Edge"),
    ("chrome.exe", "Google Chrome"),
    ("discord.exe", "Discord"),
];
const APP_TIP: &str = "Turns off G-SYNC for apps that flicker constantly on OLED VRR screens, like the Xbox PC app, web \
    apps and Chromium-based apps (Chrome, Edge, Discord).\nThey run at a fixed refresh rate instead.\nApplies the next \
    time the app starts.";

#[derive(Default)]
pub struct Gsync {
    height: f32,
    /// The driver was asked for the present method and the apps with fixed refresh.
    asked: bool,
    /// The main display's refresh rate, and when it was read.
    hz: (u64, i32),

    /// A change of the values or a driver restart runs on a thread of its own, which leaves its outcome here.
    outcome: Arc<Mutex<Option<Outcome>>>,
    work: Work,
    /// The values before and after a change, for the moment until the engine has read them again.
    changed: Option<(Tweaks, Tweaks)>,
    /// Why the last change or restart failed.
    error: String,

    /// The last present method the driver told.
    present: Option<i32>,
    present_waits: Option<Wait>,
    /// The timer for them runs.
    timer: bool,

    /// Apps the driver is still busy with.
    waits: BTreeMap<String, Wait>,
    message: String,
}

/// Waits for this copy to end, as after an update; the second word tells the two apart.
pub const AFTER_RESTART: &str = "/updated /driver-restarted";

#[derive(Clone, Copy, Default, PartialEq)]
enum Work {
    #[default]
    None,
    Change,
    Restart,
}

enum Outcome {
    /// These were written; empty: none. And what went wrong.
    Changed(Vec<(usize, Option<u32>)>, String),
    /// True: Windows needs a restart to finish it.
    Restarted(Result<bool, String>),
}

/// A question to the driver that isn't answered yet.
struct Wait {
    on: bool,
    /// The error that was shown before, which is no answer.
    error: String,
    since: u64,
}

impl Wait {
    fn new(on: bool, error: &str) -> Self {
        Self { on, error: error.into(), since: ticks() }
    }

    /// None: no answer yet. `on`: how it is now.
    fn answer(&self, on: bool, error: &str, now: u64) -> Option<Result<(), String>> {
        let waited = now.saturating_sub(self.since);
        if on == self.on {
            Some(Ok(()))
        } else if !error.is_empty() && (error != self.error || waited > 5000) {
            Some(Err(error.into()))
        } else {
            (waited > 30_000).then(|| Err("The NVIDIA driver did not take the change.".into()))
        }
    }
}

impl Flatline {
    pub fn gsync_tab(&mut self, ui: &mut Ui, area: Rect) {
        self.gsync_news();
        let (config, live) = (self.shared.config(), self.shared.live());
        if !self.gsync.asked {
            self.gsync.asked = true;
            for (known, job) in [
                (live.present_method.is_some(), Job::PresentMethod),
                (live.fixed_refresh.is_some(), Job::FixedRefreshNow),
            ] {
                if !known {
                    self.shared.ask(Ask::Driver(job));
                }
            }
        }
        let was = self.gsync.height;
        ui.scroll(SCROLL, area, |ui, page| {
            let page = Rect { w: page.w - if was > page.h { 12.0 } else { 0.0 }, ..page };
            let mut f = Form::new(ui, page, &[]);
            if let (None, Some(gpu)) = (&live.gsync, &live.other_gpu) {
                f.note(ui, other_gpu::hint(gpu.vendor));
                let color = ui.colors().text;
                f.colored(ui, &gpu.status(config.set.vrr_min_hz), color);
                if vrr::changed(&self.home.data) {
                    f.note(ui, KEPT);
                }
            } else {
                self.values(ui, &mut f, &live, &config);
                f.space(12.0);
                self.present_method(ui, &mut f, &live);
                f.space(12.0);
                self.flicker_apps(ui, &mut f, &live, &config);
            }
            self.gsync.height = f.height();
            f.height()
        });
    }

    /// Takes in what the threads and the driver answered. Call it on news too: a driver restart ends this copy of
    /// Flatline whatever tab is open.
    pub fn gsync_news(&mut self) {
        let live = self.shared.live();
        self.settle(&live);
        let outcome = self.gsync.outcome.lock().unwrap_or_else(PoisonError::into_inner).take();
        if let Some(outcome) = outcome {
            self.gsync.work = Work::None;
            self.finish(outcome, &live);
        }

        let s = &mut self.gsync;
        if live.gsync.as_ref().map(|v| v.tweaks) != s.changed.map(|(before, _)| before) {
            s.changed = None;
        }
        let present_error = match &live.present_method {
            Some(Ok(value)) => {
                s.present = Some(*value);
                ""
            }
            Some(Err(why)) => why,
            None => "",
        };
        if let Some(wait) = &s.present_waits {
            let noted = drs::present_method_changed(&self.home.data);
            // The note comes before the change, so it alone doesn't say that the driver took it.
            let on = noted && (!wait.on || matches!(live.present_method, Some(Ok(PRESENT_LAYERED))));
            if wait.answer(on, present_error, ticks()).is_some() {
                s.present_waits = None;
            }
        }
        if !s.waits.is_empty() {
            let fixed = fixed_apps(&live, &self.home.data);
            let mut last = None;
            s.waits.retain(|exe, wait| {
                let answer = wait.answer(fixed.contains(exe), &live.fixed_refresh_error, ticks());
                let waiting = answer.is_none();
                if let Some(answer) = answer {
                    last = Some(answer.map(|()| {
                        let done = if wait.on { "Done. Restart " } else { "G-SYNC is back on. Restart " };
                        format!("{done}{} to apply it.", app_name(exe))
                    }));
                }
                waiting
            });
            match last {
                Some(Err(why)) => s.message = why,
                Some(Ok(text)) if s.waits.is_empty() => s.message = text,
                _ => (),
            }
        }
        // Giving up needs no news.
        let waiting = s.present_waits.is_some() || !s.waits.is_empty();
        if waiting != s.timer {
            s.timer = waiting;
            self.host.timer(TIMER_DRIVER, if waiting { 1000 } else { 0 }, 0);
        }
    }

    /// The saved choices follow what the driver has, and a start of Windows loads what was waiting for one.
    fn settle(&self, live: &Live) {
        let Some(now) = &live.gsync else { return };
        let saved = self.shared.config().set.gsync;
        let mut settled = saved;
        vrr::settle(&mut settled, &now.tweaks, vrr::windows_started());
        if settled != saved {
            self.change(|c| c.set.gsync = settled);
        }
    }

    fn finish(&mut self, outcome: Outcome, live: &Live) {
        match outcome {
            Outcome::Changed(written, error) => {
                self.gsync.error = error;
                if written.is_empty() {
                    self.gsync.changed = None;
                } else {
                    self.change(|c| {
                        let tweaks = live.gsync.as_ref().map(|v| v.tweaks).unwrap_or_default();
                        vrr::settle(&mut c.set.gsync, &tweaks, vrr::windows_started());
                        if let Some(saved) = &mut c.set.gsync {
                            for (i, value) in written {
                                saved.choice[i] = TWEAKS[i].choice_for(value);
                            }
                            (saved.pending, saved.changed_at) = (true, vrr::now());
                        }
                    });
                }
                self.shared.ask(Ask::GsyncChanged);
            }
            Outcome::Restarted(Err(why)) => {
                self.gsync.error = format!("{why} Restart Windows instead to apply the settings.");
            }
            Outcome::Restarted(Ok(true)) => {
                self.gsync.error = "Windows needs a restart to finish restarting the graphics driver.".into();
            }
            Outcome::Restarted(Ok(false)) => {
                self.change(|c| {
                    if let Some(saved) = &mut c.set.gsync {
                        saved.pending = false;
                    }
                });
                self.save_now();
                // What this copy holds of the graphics card is lost. The new one waits until this one has ended.
                let exe = sys::exe_path();
                match sys::start(&exe, AFTER_RESTART, &[], false, exe.parent()) {
                    Ok(_) => self.host.exit(),
                    Err(_) => {
                        self.gsync.error =
                            "The graphics driver was restarted. Close Flatline and open it again, so it can use the \
                             graphics card."
                                .into();
                    }
                }
            }
        }
    }

    /// Runs a change or a restart without holding up the window.
    fn work(&mut self, kind: Work, work: impl FnOnce() -> Outcome + Send + 'static) {
        let (outcome, sender) = (self.gsync.outcome.clone(), self.host.sender());
        let thread = std::thread::Builder::new().name("g-sync".into()).spawn(move || {
            let done = work();
            *outcome.lock().unwrap_or_else(PoisonError::into_inner) = Some(done);
            sender.send(NEWS, 0);
        });
        self.gsync.error.clear();
        if thread.is_ok() {
            self.gsync.work = kind;
        }
    }

    fn write(&mut self, before: Tweaks, changes: Vec<(usize, Option<u32>)>) {
        let mut after = before;
        for (i, value) in &changes {
            after[*i] = *value;
        }
        self.gsync.changed = Some((before, after));
        let data = self.home.data.clone();
        self.work(Work::Change, move || match vrr::write(&data, &changes) {
            Ok(()) => Outcome::Changed(changes, String::new()),
            Err(why) => Outcome::Changed(Vec::new(), why),
        });
    }

    /// NVIDIA's own values: puts back what Flatline changed, then takes out what another tool had set. What belongs to
    /// a card that isn't there stays in the undo note, and the text says so.
    fn restore_defaults(&mut self, before: Tweaks) {
        self.gsync.changed = Some((before, Tweaks::default()));
        let data = self.home.data.clone();
        self.work(Work::Change, move || {
            let kept = vrr::restore(&data).err().unwrap_or_default();
            let tweaks = vrr::read().map(|v| v.tweaks).unwrap_or_default();
            let left: Vec<_> = tweaks.iter().enumerate().filter(|(_, v)| v.is_some()).map(|(i, _)| (i, None)).collect();
            let all = (0..TWEAKS.len()).map(|i| (i, None)).collect();
            match if left.is_empty() { Ok(()) } else { vrr::write(&data, &left) } {
                Ok(()) => Outcome::Changed(all, kept),
                Err(why) => Outcome::Changed(Vec::new(), why),
            }
        });
    }

    // ---- the driver's values ----

    fn values(&mut self, ui: &mut Ui, f: &mut Form, live: &Live, c: &Config) {
        let has = live.gsync.is_some();
        let now = live.gsync.as_ref().map(|v| v.tweaks).unwrap_or_default();
        let tweaks = self.gsync.changed.filter(|(before, _)| *before == now).map_or(now, |(_, after)| after);
        let idle = self.gsync.work == Work::None;
        f.note(
            ui,
            "Advanced NVIDIA settings that reduce G-SYNC flicker, mostly on OLED screens.\n\nThey apply to every game on \
             this graphics card. Restore NVIDIA defaults undoes them.",
        );
        let indent = |i: usize| if matches!(i, 2 | 3) { INDENT } else { 0.0 };
        let widths = TWEAKS.iter().enumerate().map(|(i, t)| indent(i) + ui.c.text_width(t.label, Font::Body));
        let column = widths.fold(0.0, f32::max).ceil() + 16.0;
        // All as wide as the widest.
        let list_w = list_width(ui, TWEAKS.iter().flat_map(|t| t.choices).map(|c| c.0));
        let smoothing = TWEAKS[SMOOTHING].effective(tweaks[SMOOTHING]) == TWEAKS[SMOOTHING].driver_default;
        for (i, tweak) in TWEAKS.iter().enumerate() {
            let names: Vec<&str> = tweak.choices.iter().map(|c| c.0).collect();
            // A value that isn't in the list, from another tool, shows as an empty box.
            let now = if has { tweak.choice_for(tweaks[i]).unwrap_or(names.len()) } else { 0 };
            let on = has && (indent(i) == 0.0 || smoothing);
            let r = Label { text: tweak.label, indent: indent(i), column, on }.place(ui, f, list_w);
            let r = Rect { w: r.w.min(list_w), ..r };
            let picked = ui.enabled(on, |ui| ui.dropdown(LISTS + 10 * i as Id, r, &names, now));
            ui.tip(tweak.tip);
            if let Some((_, value)) = picked.filter(|_| idle).and_then(|to| tweak.choices.get(to)) {
                self.write(tweaks, vec![(i, *value)]);
            }
        }
        f.space(4.0);
        let missing = c.set.gsync.filter(|_| has).map(|saved| vrr::missing(&saved, &tweaks)).unwrap_or_default();
        let kept = !has && vrr::changed(&self.home.data);
        let hz = self.display_hz(live);
        let text = self.gsync.status(live, c, &tweaks, hz, !missing.is_empty(), kept);
        let color = ui.colors().text;
        f.colored(ui, &text, color);

        let restart = Button {
            on: has && idle,
            ..button(
                RESTART,
                "Restart graphics driver…",
                "The driver reads these settings when it starts.\nRestarting it applies them without restarting Windows.",
            )
        };
        let again =
            Button { on: idle, ..button(APPLY_AGAIN, "Apply again", "Write your G-SYNC choices to the driver again.") };
        let pressed = if missing.is_empty() { f.buttons(ui, &[restart]) } else { f.buttons(ui, &[again, restart]) };
        match pressed {
            Some(APPLY_AGAIN) => self.write(tweaks, missing),
            Some(_) => self.restart_driver(live),
            None => (),
        }
        // Apart from the everyday button.
        f.space(8.0);
        let can_restore = has && idle && (tweaks.iter().any(Option::is_some) || vrr::changed(&self.home.data));
        let defaults = button(
            DEFAULTS,
            "Restore NVIDIA defaults",
            "Remove Flatline's G-SYNC changes so the driver uses NVIDIA's own values.\nDoesn't change Apps that \
             flicker: uncheck an app there.",
        );
        if f.buttons(ui, &[Button { on: can_restore, ..defaults }]).is_some() {
            self.restore_defaults(tweaks);
        }
    }

    /// The game's display, or else the main one. That is read at most every 2 seconds.
    fn display_hz(&mut self, live: &Live) -> f64 {
        if let Some(game) = live.game.as_ref().filter(|g| g.hz > 0) {
            return game.hz.into();
        }
        let now = ticks();
        if self.gsync.hz.0 == 0 || now - self.gsync.hz.0 > 2000 {
            let main = win::monitors().into_iter().find(|m| m.primary);
            let mode = main.and_then(|m| win::display_modes(&m.device));
            // 0 and 1 mean "the hardware's default".
            self.gsync.hz = (now, mode.map(|(now, _)| now.hz).filter(|hz| *hz > 1).unwrap_or(0));
        }
        self.gsync.hz.1.into()
    }

    fn restart_driver(&mut self, live: &Live) {
        let mut text = String::from(
            "- All screens go black for a few seconds, and windows may move.\n\
             - Games and videos using the graphics card can crash: close them first.\n\
             - Flatline closes and opens again by itself.",
        );
        if live.limiter.running() {
            text = format!("Close {} first: it is still running.\n\n{text}", live.limiter.exe);
        }
        let answer = Dialog::new("Flatline", "Restart the graphics driver now?", &text)
            .button(OK, "Restart the driver", Kind::Danger)
            .button(CANCEL, "Cancel", Kind::Normal)
            .default(CANCEL)
            .show(self.host.main_window());
        if answer.id == OK {
            self.work(Work::Restart, || Outcome::Restarted(vrr::restart_driver()));
        }
    }

    // ---- Vulkan and OpenGL ----

    fn present_method(&mut self, ui: &mut Ui, f: &mut Form, live: &Live) {
        let p = ui.colors();
        let r = f.row(24.0);
        ui.text("Vulkan and OpenGL games", r, Font::Heading, p.text, LEFT);
        ui.click(PRESENT_HEAD, r);
        ui.tip(gsync::PRESENT_METHOD_TIP);
        let changed = drs::present_method_changed(&self.home.data);
        let value = self.gsync.present;
        let top = f.y;
        f.note(ui, &present_text(value, changed, live));
        ui.click(PRESENT_TEXT, rect(f.x, top, f.w, f.y - top - 8.0));
        ui.tip(gsync::PRESENT_METHOD_TIP);
        if value.is_none() || !changed && value == Some(PRESENT_LAYERED) {
            return;
        }
        let waits = &self.gsync.present_waits;
        let on = waits.as_ref().map_or(changed, |wait| wait.on);
        let free = waits.is_none();
        if ui.enabled(free, |ui| f.check(ui, PRESENT, "Prefer layered on DXGI swapchain", on)) {
            let error = live.present_method.as_ref().and_then(|r| r.as_ref().err()).map_or("", |e| e);
            self.gsync.present_waits = Some(Wait::new(!changed, error));
            self.shared.ask(Ask::Driver(Job::PreferLayered { on: !changed }));
        }
        ui.tip(
            "Sets the NVIDIA global Vulkan/OpenGL present method for all games.\nUnchecking it or uninstalling Flatline \
             puts back what was there before.\nApplies the next time each game starts.",
        );
    }

    // ---- apps that flicker ----

    fn flicker_apps(&mut self, ui: &mut Ui, f: &mut Form, live: &Live, c: &Config) {
        f.heading(ui, "Apps that flicker");
        f.note(
            ui,
            "Checked apps run at a fixed refresh rate with G-SYNC off, which stops the constant flicker some apps cause \
             on OLED VRR screens. Games aren't affected. Applies the next time each app starts.",
        );
        let available = live.gsync.is_some();
        let fixed = fixed_apps(live, &self.home.data);
        let apps =
            flicker_app_list(&COMMON.map(|app| app.0), &c.set.flicker_apps, &c.set.flicker_hidden, &fixed, MAX_APPS);
        for (i, exe) in apps.iter().enumerate() {
            let on = self.flicker_checked(exe, &fixed);
            if ui.enabled(available, |ui| f.check(ui, APPS + i as Id, &app_name(exe), on)) {
                self.fix_flicker(exe, !on, live);
            }
            ui.tip(APP_TIP);
        }
        f.space(4.0);
        let (add, remove) = ("Add an app…", "Remove an app…");
        let y = f.y + 32.0 - ui.scroll_pos(SCROLL);
        let mut buttons = vec![Button {
            on: available,
            ..button(ADD, add, "Pick an open app or a program on disk to add to the list and fix.")
        }];
        if !apps.is_empty() || !c.set.flicker_hidden.is_empty() {
            buttons.push(Button {
                on: available,
                ..button(
                    REMOVE,
                    remove,
                    "Take an app off the list. If it was checked, it gets G-SYNC back.\nThe built-in apps can come back \
                     with Restore built-in apps in this menu.",
                )
            });
        }
        match f.buttons(ui, &buttons) {
            Some(ADD) => self.add_flicker_app((f.x, y), &apps, live),
            Some(_) => self.remove_flicker_app((f.x + ui.button_w(add) + 8.0, y), &apps, live, c),
            None => (),
        }
        let text = if available {
            flicker_status(&apps, &fixed, !self.gsync.waits.is_empty(), &self.gsync.message)
        } else {
            "Needs an NVIDIA graphics card and driver.".into()
        };
        let color = ui.colors().text;
        f.colored(ui, &text, color);
    }

    fn flicker_checked(&self, exe: &str, fixed: &BTreeSet<String>) -> bool {
        self.gsync.waits.get(exe).map_or(fixed.contains(exe), |wait| wait.on)
    }

    fn fix_flicker(&mut self, exe: &str, on: bool, live: &Live) {
        self.gsync.message.clear();
        self.gsync.waits.insert(exe.into(), Wait::new(on, &live.fixed_refresh_error));
        self.shared.ask(Ask::Driver(Job::FixedRefresh { exe: exe.into(), on }));
    }

    fn add_flicker_app(&mut self, at: (f32, f32), listed: &[String], live: &Live) {
        const BROWSE: u32 = 1;
        let mut open = open_apps();
        open.retain(|(exe, _)| !listed.contains(exe));
        let mut title = Item::new(2, if open.is_empty() { "No other apps are open" } else { "Open apps:" });
        title.disabled = true;
        let mut items = vec![title];
        for (i, (exe, title)) in open.iter().take(40).enumerate() {
            let short: String = title.chars().take(39).collect();
            let more = if title.chars().count() > 39 { "…" } else { "" };
            items.push(Item::new(100 + i as u32, &format!("{exe}\t{short}{more}")));
        }
        items.extend([Item::line(), Item::new(BROWSE, "Browse for a program…")]);
        let exe = match self.host.menu_at(&items, Some(at)) {
            Some(BROWSE) => {
                let owner = self.host.main_window();
                sys::pick_file(owner, "Fix flicker in this app", "Applications (*.exe)", "*.exe")
                    .and_then(|path| Some(lower(&path.file_name()?.to_string_lossy())))
            }
            Some(id @ 100..) => open.into_iter().nth(id as usize - 100).map(|(exe, _)| exe),
            _ => None,
        };
        let Some(exe) = exe.filter(|exe| !exe.is_empty()) else { return };
        self.change(|c| {
            if is_common(&exe) {
                c.set.flicker_hidden = remove_from_list(&c.set.flicker_hidden, &exe);
            } else if !split_list(&c.set.flicker_apps).contains(&exe) {
                toggle_list_item(&mut c.set.flicker_apps, &exe);
            }
        });
        // Picking an app means "fix it", unless it looks like a game.
        if games::classify(&exe, "", &[], &[]).is_blocked() || self.shared.config().rules.get(&exe).is_none() {
            if !self.flicker_checked(&exe, &fixed_apps(live, &self.home.data)) {
                self.fix_flicker(&exe, true, live);
            }
        } else {
            self.gsync.message = format!(
                "{} looks like a game: G-SYNC off can cause tearing or stutter in it, so it was added unchecked.",
                app_name(&exe)
            );
        }
    }

    fn remove_flicker_app(&mut self, at: (f32, f32), listed: &[String], live: &Live, c: &Config) {
        const RESTORE: u32 = 1;
        let mut title = Item::new(2, if listed.is_empty() { "The list is empty" } else { "Remove from the list:" });
        title.disabled = true;
        let mut items = vec![title];
        let apps = listed.iter().enumerate();
        items.extend(apps.map(|(i, exe)| Item::new(100 + i as u32, &format!("{}\t{exe}", app_name(exe)))));
        if !c.set.flicker_hidden.is_empty() {
            items.extend([Item::line(), Item::new(RESTORE, "Restore built-in apps")]);
        }
        match self.host.menu_at(&items, Some(at)) {
            Some(RESTORE) => {
                self.change(|c| c.set.flicker_hidden.clear());
                self.gsync.message = "The built-in apps are back on the list.".into();
            }
            Some(id @ 100..) => {
                let Some(exe) = listed.get(id as usize - 100) else { return };
                self.change(|c| {
                    if !is_common(exe) {
                        c.set.flicker_apps = remove_from_list(&c.set.flicker_apps, exe);
                    } else if !split_list(&c.set.flicker_hidden).contains(exe) {
                        toggle_list_item(&mut c.set.flicker_hidden, exe);
                    }
                });
                // It leaves the list once the driver has undone it.
                if self.flicker_checked(exe, &fixed_apps(live, &self.home.data)) {
                    self.fix_flicker(exe, false, live);
                }
                self.gsync.message = format!("{} was removed from the list.", app_name(exe));
            }
            _ => (),
        }
    }
}

const KEPT: &str = "Flatline changed G-SYNC values of an NVIDIA card that isn't there now. What they were before is kept, \
    and can be put back when the card is there again.";

impl Gsync {
    fn status(&self, live: &Live, c: &Config, tweaks: &Tweaks, hz: f64, missing: bool, kept: bool) -> String {
        let Some(card) = &live.gsync else {
            return match live.limiter.driver {
                Driver::Unknown => "Reading the driver settings…".into(),
                _ if kept => format!("No NVIDIA graphics card found. These settings need one.\n\n{KEPT}"),
                _ => "No NVIDIA graphics card found. These settings need one.".into(),
            };
        };
        let mut parts = Vec::new();
        let min = f64::from(c.set.vrr_min_hz);
        if hz > min * 1.05 {
            let below = |split| fps_text(gsync::doubling(hz, min, split).on_fps);
            let mut text = format!(
                "Your display: {} Hz, G-SYNC from {} Hz (Settings > Display).\nFrame doubling starts below:\n\
                 \u{2022} NVIDIA default: {} FPS\n\u{2022} Only when needed: {} FPS",
                fps_text(hz),
                c.set.vrr_min_hz,
                below(SPLIT_DEFAULT),
                below(SPLIT_LOWEST)
            );
            let split = TWEAKS[gsync::FRAME_DOUBLING].effective(tweaks[gsync::FRAME_DOUBLING]);
            if split != SPLIT_DEFAULT && split != SPLIT_LOWEST {
                text += &format!("\n\u{2022} Value now in the driver: {} FPS", below(split));
            }
            parts.push(text);
        }
        if !self.error.is_empty() {
            parts.push(self.error.clone());
        }
        if self.work == Work::Restart {
            parts.push("Restarting the graphics driver…".into());
        } else if missing {
            parts.push(
                "Some of your G-SYNC choices are no longer in the driver (a clean driver install or uninstalling \
                 Flatline removes them).\nApply again puts them back."
                    .into(),
            );
        } else if c.set.gsync.is_some_and(|saved| saved.pending) {
            parts.push("Saved. To use it now, click Restart graphics driver below, or restart Windows.".into());
        }
        if !card.others.is_empty() {
            parts.push(format!("Also changed outside Flatline: {}.", card.others.join("; ")));
        }
        parts.join("\n\n")
    }
}

fn present_text(value: Option<i32>, changed: bool, live: &Live) -> String {
    let error = live.present_method.as_ref().and_then(|r| r.as_ref().err());
    let mut text = match value {
        Some(PRESENT_LAYERED) if changed => "Vulkan/OpenGL present method: Prefer layered on DXGI swapchain, set by \
             Flatline. Uncheck to put back what was there before."
            .into(),
        Some(PRESENT_LAYERED) => gsync::present_method_status(value),
        Some(_) => gsync::present_method_status(value) + " Or check the box below, and Flatline sets it for you.",
        None if matches!(live.limiter.driver, Driver::Missing(_)) => return gsync::present_method_status(None),
        None if error.is_some() => "Vulkan/OpenGL present method: couldn't be read.".into(),
        None => "Vulkan/OpenGL present method: checking…".into(),
    };
    if let Some(error) = error {
        text = format!("{text}\n{error}");
    }
    text
}

/// Apps with fixed refresh, from the driver, or else from Flatline's own note.
fn fixed_apps(live: &Live, data: &std::path::Path) -> BTreeSet<String> {
    match &live.fixed_refresh {
        Some(Ok(apps)) => apps.iter().map(|exe| lower(exe)).collect(),
        _ => drs::fixed_refresh_apps(data).iter().map(|exe| lower(exe)).collect(),
    }
}

fn is_common(exe: &str) -> bool {
    COMMON.iter().any(|app| app.0 == exe)
}

/// "spotify.exe" is "Spotify".
fn app_name(exe: &str) -> String {
    if let Some((_, name)) = COMMON.iter().find(|app| app.0 == exe) {
        return (*name).into();
    }
    let mut letters = exe.strip_suffix(".exe").unwrap_or(exe).chars();
    letters.next().map(|first| first.to_uppercase().chain(letters).collect()).unwrap_or_default()
}

fn flicker_status(apps: &[String], fixed: &BTreeSet<String>, busy: bool, message: &str) -> String {
    let on: Vec<_> = apps.iter().filter(|exe| fixed.contains(*exe)).map(|exe| app_name(exe)).collect();
    let mut text = if on.is_empty() {
        "No apps are set to fixed refresh.".into()
    } else {
        format!("Fixed refresh is on for: {}.", on.join(", "))
    };
    let news = if busy { "Saving to the NVIDIA driver…" } else { message };
    if !news.is_empty() {
        text = format!("{text}\n{news}");
    }
    text
}

/// The apps with a window on the desktop: file name in lower case, and title.
fn open_apps() -> Vec<(String, String)> {
    let mut out: Vec<(String, String)> = Vec::new();
    // SAFETY: the window at the front of the list, then each one below it.
    let mut at = unsafe { GetTopWindow(None) }.unwrap_or_default();
    for _ in 0..4096 {
        if at.is_invalid() {
            break;
        }
        // SAFETY: questions about a window.
        let shown = unsafe {
            IsWindowVisible(at).as_bool()
                && GetWindow(at, GW_OWNER).is_err()
                && GetWindowLongPtrW(at, GWL_EXSTYLE) as u32 & WS_EX_TOOLWINDOW.0 == 0
        };
        let title = if shown && !win::is_cloaked(at) { win::window_title(at) } else { String::new() };
        let pid = win::window_pid(at);
        if !title.is_empty()
            && pid != std::process::id()
            && let Some(path) = win::process_path(pid)
        {
            let exe = lower(file_name(&path));
            // Windows' own desktop and app frames.
            let frame = matches!(exe.as_str(), "explorer.exe" | "applicationframehost.exe");
            if !frame && !out.iter().any(|app| app.0 == exe) {
                out.push((exe, title));
            }
        }
        // SAFETY: a window that is gone ends the walk.
        at = unsafe { GetWindow(at, GW_HWNDNEXT) }.unwrap_or_default();
    }
    out.sort();
    out
}

// ---- rows ----

/// A label in a column of `column` units. `on`: gray otherwise.
#[derive(Clone, Copy)]
pub struct Label<'a> {
    pub text: &'a str,
    pub indent: f32,
    pub column: f32,
    pub on: bool,
}

impl Label<'_> {
    /// Draws it and returns the place of its control: beside it, or on a row below when that needs more than there is.
    pub fn place(self, ui: &mut Ui, f: &mut Form, needs: f32) -> Rect {
        let p = ui.colors();
        let ink = if self.on { p.text } else { p.text3 };
        let beside = self.column + needs <= f.w;
        let r = if beside {
            f.row(32.0)
        } else {
            let r = f.row(20.0);
            f.space(-4.0);
            r
        };
        let width = if beside { self.column - self.indent } else { r.w - self.indent };
        ui.text(self.text, rect(r.x + self.indent, r.y, width, r.h), Font::Body, ink, LEFT);
        let (r, left) = if beside { (r, self.column) } else { (f.row(32.0), self.indent) };
        rect(r.x + left, r.y, r.w - left, r.h)
    }
}

/// What a list needs to show its longest line.
pub fn list_width<'a>(ui: &Ui, names: impl Iterator<Item = &'a str>) -> f32 {
    (names.map(|s| ui.c.text_width(s, Font::Body)).fold(0.0, f32::max) + 56.0).ceil()
}

#[cfg(test)]
mod tests {
    use super::*;
    use flatline_core::settings::GsyncSaved;

    fn status(live: &Live, c: &Config, hz: f64, missing: bool) -> String {
        let tweaks = live.gsync.as_ref().map(|v| v.tweaks).unwrap_or_default();
        Gsync::default().status(live, c, &tweaks, hz, missing, false)
    }

    #[test]
    fn status_says_where_doubling_starts_and_what_waits() {
        let mut live = Live { gsync: Some(vrr::Values::default()), ..Live::default() };
        let mut c = Config::default();
        c.set.vrr_min_hz = 48;
        let text = status(&live, &c, 144.0, false);
        assert_eq!(
            text,
            "Your display: 144 Hz, G-SYNC from 48 Hz (Settings > Display).\nFrame doubling starts below:\n\
             • NVIDIA default: 52.5 FPS\n• Only when needed: 48 FPS"
        );
        c.set.gsync = Some(GsyncSaved { choice: [Some(1); 5], pending: true, changed_at: 1 });
        assert!(status(&live, &c, 0.0, false).starts_with("Saved. To use it now"));
        assert!(status(&live, &c, 0.0, true).contains("Apply again puts them back."));
        live.gsync = Some(vrr::Values { others: vec!["a = 1 (b)".into(), "c = 2 (d)".into()], ..Default::default() });
        assert!(status(&live, &c, 0.0, false).ends_with("\n\nAlso changed outside Flatline: a = 1 (b); c = 2 (d)."));
    }

    #[test]
    fn without_a_card_the_kept_values_are_told() {
        let mut live = Live::default();
        let say = |live: &Live, kept| {
            Gsync::default().status(live, &Config::default(), &Tweaks::default(), 144.0, false, kept)
        };
        assert_eq!(say(&live, true), "Reading the driver settings…");
        live.limiter.driver = Driver::Missing("none".into());
        assert_eq!(say(&live, false), "No NVIDIA graphics card found. These settings need one.");
        assert!(say(&live, true).ends_with(KEPT));
    }

    #[test]
    fn a_question_to_the_driver_ends_with_its_answer() {
        let wait = Wait { on: true, error: "old".into(), since: 1000 };
        assert_eq!(wait.answer(false, "", 2000), None);
        assert_eq!(wait.answer(false, "old", 2000), None);
        assert_eq!(wait.answer(true, "old", 2000), Some(Ok(())));
        assert_eq!(wait.answer(false, "new", 2000), Some(Err("new".into())));
        // The same refusal again.
        assert_eq!(wait.answer(false, "old", 7000), Some(Err("old".into())));
        assert!(matches!(wait.answer(false, "", 40_000), Some(Err(_))));
    }

    #[test]
    fn present_method_says_what_can_be_done() {
        let mut live = Live::default();
        assert!(present_text(None, false, &live).ends_with("checking…"));
        assert!(present_text(Some(0), false, &live).ends_with("Or check the box below, and Flatline sets it for you."));
        assert!(present_text(Some(PRESENT_LAYERED), true, &live).contains("set by Flatline"));
        live.present_method = Some(Err("Refused.".into()));
        assert!(present_text(Some(0), false, &live).ends_with("\nRefused."));
        live.limiter.driver = Driver::Missing("none".into());
        assert_eq!(present_text(None, false, &live), gsync::present_method_status(None));
    }

    #[test]
    fn flicker_apps_have_names_and_a_summary() {
        assert_eq!(app_name("msedge.exe"), "Microsoft Edge");
        assert_eq!(app_name("spotify.exe"), "Spotify");
        assert_eq!(app_name(""), "");
        let apps = ["discord.exe".to_owned(), "spotify.exe".to_owned()];
        let fixed = BTreeSet::from(apps.clone());
        assert_eq!(flicker_status(&apps, &fixed, false, ""), "Fixed refresh is on for: Discord, Spotify.");
        let none = BTreeSet::new();
        let busy = "No apps are set to fixed refresh.\nSaving to the NVIDIA driver…";
        assert_eq!(flicker_status(&apps, &none, true, "Done."), busy);
        assert_eq!(flicker_status(&apps, &none, false, "Done."), "No apps are set to fixed refresh.\nDone.");
    }
}
