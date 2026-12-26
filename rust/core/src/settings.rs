//! The app's settings, as the text of Flatline.ini: one `name=value` a line, UTF-8.

use crate::latency::Metric;
use crate::osd::{self, Design, GroupOrder, HwTitle, Mask, Preset, Theme};
use crate::rules::{Method, Pacing};
use crate::text::{items, leading_int, lower, text_size_from};
use crate::{gsync, keys, paths};
use std::fmt::{Display, Write as _};

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum Corner {
    TopLeft,
    TopRight,
    BottomLeft,
    BottomRight,
}

#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum ThemeMode {
    Dark,
    Light,
    MatchWindows,
}

/// What the report shortcut does with a report.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub enum ReportAction {
    Copy,
    Save,
    Both,
}

/// The overlay's look for one item set.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub struct Style {
    /// 8 to 24.
    pub pt: i32,
    /// The background's; text stays opaque.
    pub opacity_pct: i32,
    pub two_columns: bool,
}

/// The GPU power alert and its safeguards. Watts of 0: off.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub struct Power {
    /// The overlay's reading turns yellow, then red, from here.
    pub yellow_w: i32,
    pub red_w: i32,
    pub alert_w: i32,
    pub sound: bool,
    pub overlay_alert: bool,
    /// Seconds over the alert before each step.
    pub alert_delay: i32,
    pub cap: bool,
    pub cap_fps: i32,
    pub cap_delay: i32,
    pub close: bool,
    pub close_delay: i32,
    /// Seconds of warning before the game closes; 0: none.
    pub countdown: i32,
}

/// What Flatline wrote to the driver on the G-SYNC tab. The driver holds the values; these notice a clean driver
/// install that removed them.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub struct GsyncSaved {
    /// Per tweak, the list's choice; None: left as another tool set it.
    pub choice: [Option<usize>; gsync::TWEAKS.len()],
    /// Changed since the driver last started.
    pub pending: bool,
    /// When, as a FILETIME (UTC).
    pub changed_at: u64,
}

/// The window's last place, in physical pixels, and size, in units that survive scaling changes.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub struct WindowPlace {
    pub x: i32,
    pub y: i32,
    pub w: i32,
    pub h: i32,
}

#[derive(Clone, Debug, PartialEq, Eq)]
pub struct Settings {
    pub corner: Corner,
    /// From the screen's edge, 0 to 64.
    pub margin: i32,
    pub items: Mask,
    /// One per `Preset`; `style` gives the one in use.
    pub styles: [Style; 4],
    /// Compact rows, with one column and with two.
    pub compact_one: bool,
    pub compact_two: bool,
    /// The large FPS number in one column, and for the FPS only preset.
    pub fps_large: bool,
    pub fps_only_large: bool,
    pub order: GroupOrder,
    /// Each group's text size in percent, by group number.
    pub group_scale: [i32; 5],
    /// Seconds: 5, 10 or 20.
    pub graph_span: i32,
    pub overlay_shown: bool,
    pub design: Design,
    pub tile_theme: Theme,
    /// Classic's colors. None: its original grays.
    pub classic_theme: Option<Theme>,
    /// Classic: the group cards alone, no panel around them.
    pub cards_only: bool,
    pub hw_title: HwTitle,
    pub brand_colors: bool,
    /// The latency rows picked by hand, one bit per `Metric`; 0: automatic.
    pub latency_rows: u32,
    /// Index into `osd::RATES`.
    pub rate: usize,
    /// Move the overlay a pixel every 3 minutes (OLED care).
    pub oled_shift: bool,
    /// Input and PC latency tracking. Off by default: it costs a little CPU while the mouse moves.
    pub latency_input: bool,
    pub theme: ThemeMode,
    pub text_size: i32,
    pub close_to_tray: bool,
    pub power: Power,
    pub tray_reminder_shown: bool,
    pub render_scale_pct: i32,
    pub vrr_min_hz: i32,
    pub gsync: Option<GsyncSaved>,
    /// The user confirmed the notice that Flatline's own limiter is for single-player games.
    pub limiter_notice_accepted: bool,
    /// For games without a choice: Flatline's own (the driver's where it can't run) or the driver's.
    pub default_method: Method,
    /// What games with anti-cheat use instead of Flatline's own: the driver's cap or the game's limiter.
    pub anti_cheat_method: Method,
    /// Games without a saved rule start at the recommended cap.
    pub cap_new_games: bool,
    /// Low latency cuts extra lag when the GPU is maxed out.
    pub gpu_cut: bool,
    pub pacing: Pacing,
    pub window: Option<WindowPlace>,
    pub overlay_key: String,
    pub report_key: String,
    pub not_a_game_key: String,
    /// Shortcuts that change the cap and pacing of the game in front.
    pub game_keys: bool,
    pub cap_up_key: String,
    pub cap_down_key: String,
    pub cap_toggle_key: String,
    pub pacing_key: String,
    /// Low latency pacing: the NVIDIA driver paces where it can.
    pub driver_pacing: bool,
    /// Apps that got the one-time "New game" hint.
    pub hinted_games: String,
    /// Empty: Reports in Flatline's own folder.
    pub report_folder: String,
    pub report_action: ReportAction,
    /// The export dialog's default button.
    pub report_last_choice: ReportAction,
    /// The user's additions to the built-in "not a game" list, and apps that always are games, which win.
    pub exclusions: String,
    pub always_games: String,
    /// "Apps that flicker": added by the user, and common ones the user removed.
    pub flicker_apps: String,
    pub flicker_hidden: String,
    pub auto_update_check: bool,
    /// Unix time of the last answer; 0: never.
    pub last_update_check: i64,
    /// Lines this version doesn't know, kept as they are.
    pub other: Vec<(String, String)>,
}

impl Default for Settings {
    fn default() -> Self {
        let plain = Style { pt: 14, opacity_pct: 0, two_columns: false };
        let backed = Style { opacity_pct: 70, ..plain };
        Self {
            corner: Corner::BottomRight,
            margin: 24,
            items: Preset::Standard.mask(),
            styles: [plain, plain, backed, backed],
            compact_one: false,
            compact_two: true,
            fps_large: true,
            fps_only_large: false,
            order: osd::DEFAULT_ORDER,
            group_scale: [100; 5],
            graph_span: 10,
            overlay_shown: true,
            design: Design::Classic,
            tile_theme: Theme::Flatline,
            classic_theme: None,
            cards_only: false,
            hw_title: HwTitle::Automatic,
            brand_colors: false,
            latency_rows: 0,
            rate: 0,
            oled_shift: true,
            latency_input: false,
            theme: ThemeMode::Dark,
            text_size: 100,
            close_to_tray: true,
            power: Power {
                yellow_w: 400,
                red_w: 450,
                alert_w: 500,
                sound: true,
                overlay_alert: true,
                alert_delay: 5,
                cap: false,
                cap_fps: 60,
                cap_delay: 10,
                close: false,
                close_delay: 30,
                countdown: 10,
            },
            tray_reminder_shown: false,
            render_scale_pct: 0,
            vrr_min_hz: 48,
            gsync: None,
            limiter_notice_accepted: false,
            default_method: Method::Flatline,
            anti_cheat_method: Method::Driver,
            cap_new_games: true,
            gpu_cut: true,
            pacing: Pacing::Smooth,
            window: None,
            overlay_key: keys::OVERLAY.into(),
            report_key: keys::REPORT.into(),
            not_a_game_key: keys::NOT_A_GAME.into(),
            game_keys: false,
            cap_up_key: keys::CAP_UP.into(),
            cap_down_key: keys::CAP_DOWN.into(),
            cap_toggle_key: keys::CAP_TOGGLE.into(),
            pacing_key: keys::PACING.into(),
            driver_pacing: false,
            hinted_games: String::new(),
            report_folder: String::new(),
            report_action: ReportAction::Copy,
            report_last_choice: ReportAction::Copy,
            exclusions: String::new(),
            always_games: String::new(),
            flicker_apps: String::new(),
            flicker_hidden: String::new(),
            auto_update_check: true,
            last_update_check: 0,
            other: Vec::new(),
        }
    }
}

/// More lines than this are not from Flatline.
const MAX_OTHER: usize = 200;
const CORNERS: [Corner; 4] = [Corner::TopLeft, Corner::TopRight, Corner::BottomLeft, Corner::BottomRight];
const THEME_MODES: [ThemeMode; 3] = [ThemeMode::Dark, ThemeMode::Light, ThemeMode::MatchWindows];
const REPORT_ACTIONS: [ReportAction; 3] = [ReportAction::Copy, ReportAction::Save, ReportAction::Both];

/// A value as it is read: each kind of setting takes what fits and leaves its default otherwise.
struct Value<'a>(&'a str);

impl Value<'_> {
    fn number(&self) -> Option<i32> {
        leading_int(self.0)?.try_into().ok()
    }

    fn into_range(self, slot: &mut i32, low: i32, high: i32) {
        if let Some(n) = self.number() {
            *slot = n.clamp(low, high);
        }
    }

    fn into_flag(self, slot: &mut bool) {
        if let Some(n) = self.number() {
            *slot = n != 0;
        }
    }

    /// An index into `all`, held inside it.
    fn into_choice<T: Copy>(self, slot: &mut T, all: &[T]) {
        if let Some(n) = self.number() {
            *slot = all[n.clamp(0, all.len() as i32 - 1) as usize];
        }
    }
}

/// `prefix` and one digit below `count`: "groupscale3" is 3.
fn indexed(key: &str, prefix: &str, count: usize) -> Option<usize> {
    match key.strip_prefix(prefix)?.as_bytes() {
        [digit @ b'0'..=b'9'] => Some(usize::from(digit - b'0')).filter(|i| *i < count),
        _ => None,
    }
}

impl Settings {
    pub fn read(text: &str) -> Self {
        let mut s = Self::default();
        let mut gsync = GsyncSaved { choice: [Some(0); 5], pending: false, changed_at: 0 };
        let mut gsync_seen = false;
        let (mut items_version, mut gsync_list) = (0, 0);
        let mut window = WindowPlace { x: 0, y: 0, w: 0, h: 0 };
        let mut window_seen = false;
        // Up to 2.04 the two app lists could go on over the next lines.
        let mut list = None;
        for line in text.split(['\n', '\r']) {
            let Some((name, text)) = line.split_once('=') else {
                let more: Option<&mut String> = match list {
                    Some(false) => Some(&mut s.exclusions),
                    Some(true) => Some(&mut s.always_games),
                    None => None,
                };
                if let Some(more) = more.filter(|_| !line.trim().is_empty()) {
                    *more += ", ";
                    *more += line.trim();
                }
                continue;
            };
            let (key, text) = (lower(name.trim()), text.trim());
            list = match key.as_str() {
                "exclusions" => Some(false),
                "alwaysgames" => Some(true),
                _ => None,
            };
            let v = Value(text);
            match key.as_str() {
                "corner" => v.into_choice(&mut s.corner, &CORNERS),
                "overlaymargin" => v.into_range(&mut s.margin, 0, 64),
                "overlayitems" => s.items = text.parse().unwrap_or(s.items) & osd::ALL_ITEMS,
                "overlayitemsversion" => items_version = v.number().unwrap_or(0),
                "compactone" => v.into_flag(&mut s.compact_one),
                "compacttwo" => v.into_flag(&mut s.compact_two),
                "fpslarge" => v.into_flag(&mut s.fps_large),
                "fpsonlylarge" => v.into_flag(&mut s.fps_only_large),
                "overlayorder" => s.order = osd::parse_order(text),
                "graphspan" => {
                    s.graph_span = match v.number() {
                        None => s.graph_span,
                        Some(..=5) => 5,
                        Some(20..) => 20,
                        Some(_) => 10,
                    }
                }
                "overlayshown" => v.into_flag(&mut s.overlay_shown),
                "overlaydesign" => v.into_choice(&mut s.design, &[Design::Classic, Design::Tiles]),
                "overlaytheme" => v.into_choice(&mut s.tile_theme, &Theme::ALL),
                "classictheme" => {
                    if let Some(n) = v.number() {
                        let last = Theme::ALL.len();
                        s.classic_theme =
                            n.clamp(0, last as i32).checked_sub(1).and_then(|i| Theme::ALL.get(i as usize).copied());
                    }
                }
                "cardsonly" => v.into_flag(&mut s.cards_only),
                "hwtitle" => v.into_choice(&mut s.hw_title, &HwTitle::ALL),
                "brandcolors" => v.into_flag(&mut s.brand_colors),
                "latencyshow" => {
                    if let Some(n) = v.number() {
                        s.latency_rows = n as u32 & ((1 << Metric::ALL.len()) - 1);
                    }
                }
                "overlayrate" => {
                    if let Some(n) = v.number() {
                        s.rate = n.clamp(0, osd::RATES.len() as i32 - 1) as usize;
                    }
                }
                "oledshift" => v.into_flag(&mut s.oled_shift),
                "latencyinput" => v.into_flag(&mut s.latency_input),
                "theme" => v.into_choice(&mut s.theme, &THEME_MODES),
                "textsize" => s.text_size = v.number().map_or(s.text_size, text_size_from),
                "closetotray" => v.into_flag(&mut s.close_to_tray),
                "poweryelloww" => v.into_range(&mut s.power.yellow_w, 0, 1000),
                "powerredw" => v.into_range(&mut s.power.red_w, 0, 1000),
                "poweralertw" => v.into_range(&mut s.power.alert_w, 0, 1000),
                "powersound" => v.into_flag(&mut s.power.sound),
                "poweroverlayalert" => v.into_flag(&mut s.power.overlay_alert),
                "poweralertdelay" => v.into_range(&mut s.power.alert_delay, 1, 600),
                "powercapguard" => v.into_flag(&mut s.power.cap),
                "powercapfps" => v.into_range(&mut s.power.cap_fps, 20, 240),
                "powercapdelay" => v.into_range(&mut s.power.cap_delay, 1, 600),
                "powercloseguard" => v.into_flag(&mut s.power.close),
                "powerclosedelay" => v.into_range(&mut s.power.close_delay, 1, 600),
                "powercountdown" => v.into_range(&mut s.power.countdown, 0, 600),
                "trayremindershown" => v.into_flag(&mut s.tray_reminder_shown),
                "knownrenderscalepercent" => v.into_range(&mut s.render_scale_pct, 0, 100),
                "vrrminhz" => v.into_range(&mut s.vrr_min_hz, 30, 90),
                "gsynclist" => gsync_list = v.number().unwrap_or(0),
                "gsyncpending" => v.into_flag(&mut gsync.pending),
                "gsyncchangedat" => gsync.changed_at = text.parse().unwrap_or(0),
                "liveconsent" => v.into_flag(&mut s.limiter_notice_accepted),
                "defaultengine" => {
                    if let Some(n) = v.number() {
                        s.default_method = if n <= 1 { Method::Driver } else { Method::Flatline };
                    }
                }
                "anticheatengine" => {
                    if let Some(n) = v.number() {
                        s.anti_cheat_method = if n == 3 { Method::Game } else { Method::Driver };
                    }
                }
                "capnewgames" => v.into_flag(&mut s.cap_new_games),
                "gpucut" => v.into_flag(&mut s.gpu_cut),
                "pacingpoint" => v.into_choice(&mut s.pacing, &[Pacing::Smooth, Pacing::LowLatency]),
                "appx" => {
                    window_seen |= v.number().is_some();
                    v.into_range(&mut window.x, i32::MIN, i32::MAX);
                }
                "appy" => v.into_range(&mut window.y, i32::MIN, i32::MAX),
                "appw" => v.into_range(&mut window.w, 0, 10000),
                "apph" => v.into_range(&mut window.h, 0, 10000),
                "hotkey" => s.overlay_key = text.into(),
                "reporthotkey" => s.report_key = text.into(),
                "notgamehotkey" => s.not_a_game_key = text.into(),
                "ingamekeys.on" => v.into_flag(&mut s.game_keys),
                "ingamekeys.capup" => s.cap_up_key = no_key(text),
                "ingamekeys.capdown" => s.cap_down_key = no_key(text),
                "ingamekeys.captoggle" => s.cap_toggle_key = no_key(text),
                "ingamekeys.pacing" => s.pacing_key = no_key(text),
                "driverpacing.on" => v.into_flag(&mut s.driver_pacing),
                "hintedgames" => s.hinted_games = text.into(),
                "reportfolder" => s.report_folder = text.into(),
                "reportgameaction" => v.into_choice(&mut s.report_action, &REPORT_ACTIONS),
                "reportlastchoice" => v.into_choice(&mut s.report_last_choice, &REPORT_ACTIONS),
                "exclusions" => s.exclusions = text.into(),
                "alwaysgames" => s.always_games = text.into(),
                "flickerapps" => s.flicker_apps = text.into(),
                "flickerhidden" => s.flicker_hidden = text.into(),
                "autoupdatecheck" => v.into_flag(&mut s.auto_update_check),
                "lastupdatecheck" => s.last_update_check = leading_int(text).unwrap_or(0).max(0),
                // The style in use, once more, and versions of defaults that every file has by now.
                "overlaypt" | "overlayopacitypct" | "overlaylayout" | "darkmode" | "limiterdefaults"
                | "shortcutdefaults" => {}
                _ => {
                    if let Some(i) = indexed(&key, "overlaystyle", s.styles.len()) {
                        s.styles[i] = read_style(text, s.styles[i]);
                    } else if let Some(i) = indexed(&key, "groupscale", s.group_scale.len()) {
                        if let Some(n) = v.number() {
                            let step = osd::GROUP_SCALE_STEP;
                            s.group_scale[i] =
                                (n / step * step).clamp(*osd::GROUP_SCALE.start(), *osd::GROUP_SCALE.end());
                        }
                    } else if let Some(i) = indexed(&key, "gsync", gsync.choice.len()) {
                        if let Some(n) = v.number() {
                            let last = gsync::TWEAKS[i].choices.len() as i32 - 1;
                            gsync.choice[i] = usize::try_from(n.min(last)).ok();
                            gsync_seen = true;
                        }
                    } else {
                        keep_other(&mut s.other, &key, text, MAX_OTHER);
                    }
                }
            }
        }
        // Lists from an older version number their entries in another way: those start over.
        if items_version != ITEMS_VERSION {
            s.items = Self::default().items;
        }
        s.gsync = (gsync_seen && gsync_list == gsync::LIST_VERSION).then_some(gsync);
        s.window = (window_seen && window.w > 0 && window.h > 0).then_some(window);
        s
    }

    /// Settings that came from another copy of Flatline or from a folder the user picked. A report folder on another
    /// computer stays out, unless it is the one in use already: opening it signs Windows in there. True when it did.
    pub fn read_from_elsewhere(text: &str, report_folder_in_use: &str) -> (Self, bool) {
        let mut s = Self::read(text);
        let folder = &s.report_folder;
        let left_out = !(folder.is_empty() || paths::is_local(folder) || paths::is_same(folder, report_folder_in_use));
        if left_out {
            s.report_folder.clear();
        }
        s.other.clear();
        // What that copy did to the driver is not this one's doing.
        s.gsync = None;
        (s, left_out)
    }

    pub fn write(&self) -> String {
        let mut out = String::with_capacity(4096);
        let mut line = |key: &dyn Display, value: &dyn Display| {
            let _ = writeln!(out, "{key}={value}");
        };
        let number = |on: bool| i32::from(on);
        line(&"corner", &(self.corner as i32));
        line(&"overlayMargin", &self.margin);
        line(&"overlayItems", &self.items);
        line(&"overlayItemsVersion", &ITEMS_VERSION);
        line(&"compactOne", &number(self.compact_one));
        line(&"compactTwo", &number(self.compact_two));
        line(&"fpsLarge", &number(self.fps_large));
        line(&"fpsOnlyLarge", &number(self.fps_only_large));
        line(&"overlayOrder", &osd::format_order(&self.order));
        line(&"graphSpan", &self.graph_span);
        line(&"overlayShown", &number(self.overlay_shown));
        line(&"overlayDesign", &(self.design as i32));
        line(&"overlayTheme", &(self.tile_theme as i32));
        line(&"classicTheme", &self.classic_theme.map_or(0, |theme| theme as i32 + 1));
        line(&"cardsOnly", &number(self.cards_only));
        line(&"hwTitle", &(self.hw_title as i32));
        line(&"brandColors", &number(self.brand_colors));
        line(&"latencyShow", &self.latency_rows);
        for (i, scale) in self.group_scale.iter().enumerate() {
            line(&format_args!("groupScale{i}"), scale);
        }
        line(&"overlayRate", &self.rate);
        line(&"oledShift", &number(self.oled_shift));
        line(&"latencyInput", &number(self.latency_input));
        line(&"theme", &(self.theme as i32));
        line(&"textSize", &self.text_size);
        line(&"closeToTray", &number(self.close_to_tray));
        let power = &self.power;
        line(&"powerYellowW", &power.yellow_w);
        line(&"powerRedW", &power.red_w);
        line(&"powerAlertW", &power.alert_w);
        line(&"powerSound", &number(power.sound));
        line(&"powerOverlayAlert", &number(power.overlay_alert));
        line(&"powerAlertDelay", &power.alert_delay);
        line(&"powerCapGuard", &number(power.cap));
        line(&"powerCapFps", &power.cap_fps);
        line(&"powerCapDelay", &power.cap_delay);
        line(&"powerCloseGuard", &number(power.close));
        line(&"powerCloseDelay", &power.close_delay);
        line(&"powerCountdown", &power.countdown);
        line(&"trayReminderShown", &number(self.tray_reminder_shown));
        line(&"knownRenderScalePercent", &self.render_scale_pct);
        line(&"vrrMinHz", &self.vrr_min_hz);
        if let Some(gsync) = &self.gsync {
            for (i, choice) in gsync.choice.iter().enumerate() {
                line(&format_args!("gsync{i}"), &choice.map_or(-1, |c| c as i32));
            }
            line(&"gsyncList", &gsync::LIST_VERSION);
            line(&"gsyncPending", &number(gsync.pending));
            line(&"gsyncChangedAt", &gsync.changed_at);
        }
        line(&"liveConsent", &number(self.limiter_notice_accepted));
        line(&"defaultEngine", &if self.default_method == Method::Driver { 1 } else { 2 });
        line(&"antiCheatEngine", &if self.anti_cheat_method == Method::Game { 3 } else { 1 });
        line(&"capNewGames", &number(self.cap_new_games));
        line(&"gpuCut", &number(self.gpu_cut));
        line(&"pacingPoint", &number(self.pacing == Pacing::LowLatency));
        for (i, style) in self.styles.iter().enumerate() {
            let columns = number(style.two_columns);
            line(&format_args!("overlayStyle{i}"), &format_args!("{},{},{columns}", style.pt, style.opacity_pct));
        }
        if let Some(window) = &self.window {
            line(&"appX", &window.x);
            line(&"appY", &window.y);
            line(&"appW", &window.w);
            line(&"appH", &window.h);
        }
        for (key, value) in [
            ("hotkey", &self.overlay_key),
            ("reportHotkey", &self.report_key),
            ("notGameHotkey", &self.not_a_game_key),
            ("reportFolder", &self.report_folder),
        ] {
            line(&key, &value.replace(['\r', '\n'], " ").trim());
        }
        for (key, value) in [
            ("ingamekeys.capup", &self.cap_up_key),
            ("ingamekeys.capdown", &self.cap_down_key),
            ("ingamekeys.captoggle", &self.cap_toggle_key),
            ("ingamekeys.pacing", &self.pacing_key),
        ] {
            line(&key, &if value.trim().is_empty() { "none" } else { value.trim() });
        }
        // One line in the file, however the user split it.
        for (key, list) in [
            ("hintedGames", &self.hinted_games),
            ("exclusions", &self.exclusions),
            ("alwaysGames", &self.always_games),
            ("flickerApps", &self.flicker_apps),
            ("flickerHidden", &self.flicker_hidden),
        ] {
            line(&key, &items(list).collect::<Vec<_>>().join(", "));
        }
        line(&"reportGameAction", &(self.report_action as i32));
        line(&"reportLastChoice", &(self.report_last_choice as i32));
        line(&"ingamekeys.on", &number(self.game_keys));
        line(&"driverpacing.on", &number(self.driver_pacing));
        line(&"autoUpdateCheck", &number(self.auto_update_check));
        line(&"lastUpdateCheck", &self.last_update_check);
        for (key, value) in &self.other {
            line(key, value);
        }
        out
    }

    pub fn preset(&self) -> Preset {
        Preset::of(self.items)
    }

    /// The look of the item set shown now.
    pub fn style(&self) -> Style {
        self.styles[self.preset() as usize]
    }

    pub fn style_mut(&mut self) -> &mut Style {
        &mut self.styles[self.preset() as usize]
    }

    /// The FPS only preset keeps its own FPS size; the others share one.
    pub fn fps_large_mut(&mut self) -> &mut bool {
        if self.preset() == Preset::FpsOnly { &mut self.fps_only_large } else { &mut self.fps_large }
    }
}

/// A game shortcut turned off is written as "none": no text would be its default.
fn no_key(text: &str) -> String {
    if text == "none" { String::new() } else { text.into() }
}

/// The overlay items' numbering (see `osd::Item`).
const ITEMS_VERSION: i32 = 4;

/// "14,70,0": size, background, columns. What is missing or not a number stays as it was.
fn read_style(text: &str, was: Style) -> Style {
    let mut numbers = text.split(',').map(|part| leading_int(part).and_then(|n| i32::try_from(n).ok()));
    let mut next = |was: i32| numbers.next().flatten().unwrap_or(was);
    Style {
        pt: next(was.pt).clamp(8, 24),
        opacity_pct: (next(was.opacity_pct) / 5 * 5).clamp(0, 100),
        two_columns: next(was.two_columns.into()) > 0,
    }
}

/// Keeps a line this version doesn't know, up to `max` of them; a repeated name keeps its last value, as reading does.
pub(crate) fn keep_other(other: &mut Vec<(String, String)>, key: &str, value: &str, max: usize) {
    if let Some(known) = other.iter_mut().find(|(k, _)| k == key) {
        known.1 = value.into();
    } else if !key.is_empty() && other.len() < max {
        other.push((key.into(), value.into()));
    }
}
