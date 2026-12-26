//! The window: tabs, tray icon, and saving the settings.

use crate::analyzer_tab::Analyzer;
use crate::engine::{self, Ask};
use crate::gsync_tab::Gsync;
use crate::hdr_tab::Hdr;
use crate::import::{self, Imported};
use crate::overview_tab::CapEdit;
use crate::report::{Reports, Said, TIMER_SAID};
use crate::shared::{self, Config, Shared};
use crate::{autostart, settings_tab};
use appkit::dialog;
use appkit::geom::rect;
use appkit::portable::{CMD_EXIT, Home, Started};
use appkit::settings::Store;
use appkit::theme::Mode;
use appkit::ui::{Id, Kind, Ui};
use appkit::update::{self, State, Updater};
use appkit::window::{App, Event, Host, Item, Raw};
use flatline_core::file;
use flatline_core::other_gpu::tab_label;
use flatline_core::rules::Method;
use flatline_core::settings::ThemeMode;
use std::sync::Arc;
use windows::Win32::Foundation::HWND;
use windows::Win32::System::Diagnostics::Debug::MessageBeep;
use windows::Win32::UI::Input::KeyboardAndMouse::{VK_NEXT, VK_PRIOR};
use windows::Win32::UI::WindowsAndMessaging::MB_ICONWARNING;

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum Tab {
    Overview,
    Overlay,
    Analyzer,
    Gsync,
    Hdr,
    Settings,
}

pub const TABS: [Tab; 6] = [Tab::Overview, Tab::Overlay, Tab::Analyzer, Tab::Gsync, Tab::Hdr, Tab::Settings];
const TAB: Id = 100;

const TIMER_SAVE: u32 = 1;
const TIMER_ASK: u32 = 3;
/// Each second while the G-SYNC tab waits for the driver.
pub const TIMER_DRIVER: u32 = 4;
const SAVE_DELAY_MS: u32 = 500;

const MENU_OPEN: u32 = 1;
const MENU_OVERLAY: u32 = 2;
const MENU_UPDATE: u32 = 3;
const MENU_PAUSE: u32 = 4;
const MENU_REPORT: u32 = 5;
const MENU_NOT_A_GAME: u32 = 6;

pub const DESIGN: (f32, f32) = (500.0, 600.0);
const PAD: f32 = 16.0;

pub struct Flatline {
    pub host: &'static Host,
    pub home: Home,
    pub store: Store,
    pub shared: Arc<Shared>,
    pub updater: Updater,
    pub tab: Tab,
    /// Open sections of the Settings tab.
    pub sections: [bool; settings_tab::SECTIONS.len()],
    pub autostart: bool,
    /// Why the settings couldn't be saved.
    pub save_problem: Option<String>,
    /// The two app lists as they are typed.
    pub lists: [String; 2],
    /// Where the groups on the Overlay tab start.
    pub group_tops: [f32; 6],
    pub cap_edit: CapEdit,
    /// "Check other apps" was pressed: how many answers there had been.
    pub check_asked: Option<u32>,
    pub reports: Reports,
    /// What became of the last report, for the Overview.
    pub said: Said,
    pub analyzer: Analyzer,
    pub gsync: Gsync,
    pub hdr: Hdr,
    /// Uninstalled: nothing may be written any more.
    gone: bool,
    /// The text of the tray icon.
    tip: String,
}

const LEFT_OUT: &str = "The report folder in them is on another computer, so reports go to Reports in Flatline's own \
    folder. You can change that under Reports.";

impl Flatline {
    pub fn new(host: &'static Host, s: Started) -> Self {
        let mut config =
            s.settings.as_deref().map(file::read).map(|(set, rules)| Config { set, rules }).unwrap_or_default();
        if let Some(from) = s.restored.as_deref().and_then(|dir| import::read(dir, "")) {
            // As with Import: caps in files of their own, and not what belongs to the other copy.
            config = Config { set: from.set, rules: from.rules };
            if from.report_folder_left_out {
                dialog::info(None, "Flatline", "Settings restored", LEFT_OUT);
            }
        }
        let shared = Shared::new(config, host.sender());
        let updater = Updater::new(host, &s.home);
        let mut app = Self {
            host,
            shared,
            updater,
            tab: Tab::Overview,
            sections: [false; _],
            autostart: false,
            save_problem: None,
            lists: Default::default(),
            group_tops: [0.0; 6],
            cap_edit: CapEdit::default(),
            check_asked: None,
            reports: Reports::default(),
            said: Said::default(),
            analyzer: Analyzer::default(),
            gsync: Gsync::default(),
            hdr: Hdr::default(),
            gone: false,
            tip: String::new(),
            home: s.home,
            store: s.store,
        };
        if s.settings.is_none() || s.restored.is_some() {
            app.save_now();
        }
        app.open_for_test();
        engine::start(&app.shared, app.home.data.clone());
        app.tray_tip();
        app.look_at_autostart();
        if s.updated && !std::env::args().any(|a| a == "/driver-restarted") {
            host.notify(
                "Flatline is updated",
                &format!("You have version {} now. Your settings are kept.", app.home.info.version),
            );
        }
        if !s.autostart {
            host.show();
        }
        app
    }

    /// Changes settings from the window.
    pub fn change(&self, f: impl FnOnce(&mut Config)) {
        self.shared.edit(f);
    }

    pub fn save_now(&mut self) {
        self.host.timer(TIMER_SAVE, 0, 0);
        if self.gone {
            return;
        }
        let config = self.shared.config();
        self.save_problem = match self.store.save(&file::write(&config.set, &config.rules)) {
            Ok(()) if self.store.copy_failed() => {
                Some("The settings are saved, but the copy outside this folder couldn't be updated.".into())
            }
            Ok(()) => None,
            Err(e) => Some(format!("The settings couldn't be saved: {e}")),
        };
    }

    pub fn import(&mut self, ui: &mut Ui, imported: Imported) {
        let look = look(&imported.set);
        let left_out = imported.report_folder_left_out;
        self.change(|c| (c.set, c.rules) = (imported.set, imported.rules));
        ui.apply_look(look.0, look.1);
        if left_out {
            dialog::info(self.host.main_window(), "Flatline", "Settings imported", LEFT_OUT);
        }
    }

    pub fn uninstall(&mut self, ui: &Ui) {
        self.save_now();
        if self.home.uninstall(ui.host().main_window()) {
            self.gone = true;
            crate::keep_notes();
            ui.host().exit();
        } else {
            // It ends before anything is put back.
            engine::start(&self.shared, self.home.data.clone());
        }
    }

    pub fn beep(&self) {
        // SAFETY: plays a sound.
        unsafe { _ = MessageBeep(MB_ICONWARNING) }
    }

    pub fn remove_caps(&self, owner: Option<HWND>, games: usize) {
        let games = if games == 1 { "1 game".to_owned() } else { format!("{games} games") };
        let text = format!(
            "Flatline puts the NVIDIA profile of {games} back as it was before. Those games are set to Off, so they stay without a cap."
        );
        if dialog::confirm(owner, "Flatline", "Remove all Flatline caps?", &text, "Remove caps", Kind::Danger) {
            self.shared.ask(Ask::RemoveCaps);
        }
    }

    pub fn frame_gen_tip(&self) -> &'static str {
        if self.shared.live().others.no_frame_gen {
            return "Nothing that generates frames was found in this game, so there's nothing to tell apart.";
        }
        "Two rows: the frames the game draws, and the ones added by DLSS, FSR, XeSS, Fluid Motion Frames, Smooth Motion or Lossless Scaling.\nA dash means this game gives no way to tell them apart. That can happen with FSR 3 and Smooth Motion."
    }

    pub fn pc_latency_tip(&self) -> String {
        let (others, tip) = (&self.shared.live().others, flatline_core::latency::Metric::Pc.tip());
        match others.reflex.supported() {
            Some(true) => format!("{tip}\nNVIDIA Reflex found in this game."),
            Some(false) => "NVIDIA Reflex wasn't found in this game, so there's no PC latency to show.".into(),
            None if others.pid != 0 => format!("{tip}\nChecking this game for NVIDIA Reflex…"),
            None => tip.into(),
        }
    }

    fn open_for_test(&mut self) {
        let Ok(open) = std::env::var("FLATLINE_TEST_OPEN") else { return };
        #[cfg(feature = "demo")]
        self.change(|c| c.set.limiter_notice_accepted = true);
        if let Some((tab, section)) = flatline_core::switches::parse_open(&open) {
            self.tab = TABS[tab];
            if let Some(s) = section {
                self.sections[s] = true;
            }
        }
    }

    fn tray_tip(&mut self) {
        let doing = if self.shared.live().paused { "paused" } else { "monitoring" };
        let mut tip = format!("Flatline (Rust preview): {doing}");
        if let Some(version) = self.updater.news() {
            tip += &format!(". Update {version} available (Settings > About)");
        }
        if tip != self.tip {
            self.host.tray_icon(&tip);
            self.tip = tip;
        }
    }

    /// Asks Windows about the startup task, which can take a while.
    fn look_at_autostart(&self) {
        let sender = self.host.sender();
        std::thread::spawn(move || sender.send(shared::AUTOSTART, autostart::check().into()));
    }

    /// The engine measures only what the open tab shows.
    fn say_tab(&self, again: bool) {
        if let Some(window) = self.host.main_window() {
            self.shared.show_tab(window, self.tab, again);
        }
    }

    fn show_menu(&mut self) {
        let set = &self.shared.config().set;
        let mut open = Item::new(MENU_OPEN, "Open Flatline");
        open.main = true;
        let mut check = Item::new(MENU_UPDATE, "Check for updates");
        check.disabled = matches!(self.updater.state(), State::Checking | State::Downloading(_));
        let live = self.shared.live();
        // The game shown now, or the last one.
        let game = live.game.as_ref().map_or(live.limiter.exe.as_str(), |g| &g.exe);
        let mut not = Item::new(
            MENU_NOT_A_GAME,
            &if game.is_empty() { "Not a game".into() } else { format!("Not a game: {game}") },
        );
        not.disabled = game.is_empty();
        let items = [
            open,
            Item::new(MENU_OVERLAY, "Show overlay").checked(set.overlay_shown),
            Item::new(MENU_PAUSE, if live.paused { "Resume monitoring" } else { "Pause monitoring" }),
            Item::new(MENU_REPORT, "Export report"),
            not,
            check,
            Item::line(),
            Item::new(CMD_EXIT, "Exit Flatline"),
        ];
        if let Some(id) = self.host.menu(&items) {
            self.command(id);
        }
    }

    fn command(&mut self, id: u32) {
        match id {
            MENU_OPEN => self.host.show(),
            MENU_OVERLAY => self.change(|c| c.set.overlay_shown ^= true),
            MENU_PAUSE => self.shared.ask(Ask::Pause(!self.shared.live().paused)),
            MENU_REPORT => self.export_report(None),
            MENU_NOT_A_GAME => self.shared.ask(Ask::NotAGame),
            MENU_UPDATE => self.updater.check_and_notify(),
            CMD_EXIT => self.host.exit(),
            _ => {}
        }
    }

    /// The X button: to the tray, with a notice the first time, or out.
    fn close(&mut self) {
        let set = &self.shared.config().set;
        if !set.close_to_tray {
            return self.host.exit();
        }
        self.host.hide();
        if !set.tray_reminder_shown {
            self.host.notify(
                "Flatline is still running",
                "Open it or exit from its icon next to the clock. You can change this in Settings > General.",
            );
            self.change(|c| c.set.tray_reminder_shown = true);
        }
    }
}

impl App for Flatline {
    fn input(&mut self, ui: &mut Ui, raw: Raw) -> bool {
        let Raw::Key { vk, ctrl, shift, alt, .. } = raw else { return false };
        match self.tab {
            Tab::Overlay if alt && !ctrl && !shift => self.move_group(ui.focus(), vk),
            Tab::Overview => self.cap_key(vk),
            Tab::Settings => self.shortcut_key(ui, vk, (ctrl, shift, alt)),
            _ => false,
        }
    }

    fn frame(&mut self, ui: &mut Ui) {
        self.say_tab(false);
        let mut page = ui.bounds().inset_xy(PAD, 0.0);
        page.y = 8.0;
        let tabs = page.take_top(44.0);
        let sync = tab_label(self.shared.live().limiter.other_card);
        let names = ["Overview", "Overlay", "Analyzer", sync, "HDR", "Settings"];
        let dot = self.updater.news().is_some().then_some(Tab::Settings as usize);
        // The first tab's text starts where the page does.
        let tabs = rect(tabs.x - 12.0, tabs.y, tabs.w + 24.0, tabs.h);
        if let Some(i) = ui.tabs(TAB, tabs, &names, self.tab as usize, dot) {
            self.tab = TABS[i];
        }
        ui.divider(0.0, page.y, ui.w);
        page.y += 16.0;
        page.h = ui.h - page.y - 8.0;
        match self.tab {
            Tab::Overlay => self.overlay_tab(ui, page),
            Tab::Settings => self.settings_tab(ui, page),
            Tab::Overview => self.overview_tab(ui, page),
            Tab::Analyzer => self.analyzer_tab(ui, page),
            Tab::Gsync => self.gsync_tab(ui, page),
            Tab::Hdr => self.hdr_tab(ui, page),
        }
    }

    fn event(&mut self, host: &'static Host, event: Event) {
        match event {
            Event::Command(id) => self.command(id),
            Event::TrayClick | Event::SecondStart => host.show(),
            Event::TrayMenu => self.show_menu(),
            Event::Close => self.close(),
            Event::Posted(shared::SETTINGS, _) => {
                host.timer(TIMER_SAVE, SAVE_DELAY_MS, 0);
                host.repaint();
            }
            Event::Posted(shared::NEWS, _) => {
                host.repaint();
                self.tray_tip();
                self.show_check();
                self.show_verified();
                self.report_ready();
                self.gsync_news();
            }
            Event::Posted(update::CHANGED, _) => {
                if self.updater.changed(host) {
                    self.save_now();
                    self.updater.restart(host);
                }
                self.tray_tip();
            }
            Event::Posted(shared::AUTOSTART, on) => {
                self.autostart = on != 0;
                host.repaint();
            }
            Event::Timer(TIMER_SAVE) => self.save_now(),
            Event::Timer(TIMER_DRIVER) => {
                self.gsync_news();
                host.repaint();
            }
            Event::Timer(TIMER_SAID) => {
                host.timer(TIMER_SAID, 0, 0);
                host.repaint();
            }
            // Ctrl+Page Up and Ctrl+Page Down go through the tabs, as in a browser.
            Event::Key { vk, ctrl: true, .. } if vk == VK_NEXT.0 || vk == VK_PRIOR.0 => {
                let step = if vk == VK_NEXT.0 { 1 } else { TABS.len() - 1 };
                self.tab = TABS[(self.tab as usize + step) % TABS.len()];
                host.repaint();
            }
            Event::Activated => {
                self.look_at_autostart();
                self.say_tab(true);
                let set = &self.shared.config().set;
                if set.default_method == Method::Flatline && !set.limiter_notice_accepted {
                    // The question comes after the window has drawn itself.
                    host.timer(TIMER_ASK, 100, 0);
                }
            }
            Event::Timer(TIMER_ASK) => {
                host.timer(TIMER_ASK, 0, 0);
                self.accept_limiter();
            }
            Event::Exit => {
                self.save_now();
                engine::stop();
                // The end of a session can still change a setting.
                self.save_now();
            }
            _ => {}
        }
    }
}

/// Theme and text size from the settings.
pub fn look(set: &flatline_core::settings::Settings) -> (Mode, u32) {
    let mode = match set.theme {
        ThemeMode::Dark => Mode::Dark,
        ThemeMode::Light => Mode::Light,
        ThemeMode::MatchWindows => Mode::Windows,
    };
    (mode, set.text_size as u32)
}
