//! Everything the app keeps lives in `Data` next to its exe. Outside that folder there are only things the user
//! agreed to: a copy of the settings, and the startup entry. Uninstall takes back all of it, file by file.

use std::fs;
use std::path::{Path, PathBuf};

use windows::Win32::Foundation::HWND;
use windows::Win32::UI::WindowsAndMessaging::{SW_HIDE, ShowWindow};

use crate::AppInfo;
use crate::dialog::{self, CANCEL, Dialog, OK};
use crate::fsx;
use crate::settings::{self, Loaded, SIDE_FILES, Store, side_name};
use crate::sys;
use crate::theme::{self, Mode};
use crate::ui::Kind;
use crate::update;
use crate::window;

const RUN: &str = "Software\\Microsoft\\Windows\\CurrentVersion\\Run";
/// Where Windows notes that the user switched a startup entry off in Settings or Task Manager. Only read here: that
/// choice is Windows' to change.
const RUN_STATE: &str = "Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\StartupApproved\\Run";
const COPY_NOTE: &str = "backup.txt";
/// Shows that a folder named Data belongs to this app and not to another program.
const OWNER_NOTE: &str = "about this folder.txt";
const RUN_NOTE: &str = "startup.txt";
/// Commands every app's hidden window understands.
pub const CMD_EXIT: u32 = 105;

/// What the shared start needs from the app.
#[derive(Clone, Copy)]
pub struct Hooks {
    /// Whether a text can be this app's settings.
    pub valid: fn(&str) -> bool,
    /// Theme and text size in the settings, so the first question already has the right look.
    pub look: fn(&str) -> (Mode, u32),
    /// Uninstall, after the user agreed: undo what the app changed outside its folder. An error text stops it.
    pub revert: fn(&Home) -> Result<(), String>,
}

/// The app's folder.
pub struct Home {
    pub info: &'static AppInfo,
    pub exe: PathBuf,
    pub dir: PathBuf,
    pub data: PathBuf,
    /// Folder with the copy of the settings.
    pub copy: Option<PathBuf>,
    hooks: Hooks,
    restored: Option<PathBuf>,
    /// Keeps a second copy from starting for as long as this lives.
    single: Option<sys::SingleInstance>,
}

/// Result of [`start`]. Keep `home` until the app ends: it holds the lock against a second start.
pub struct Started {
    pub home: Home,
    pub store: Store,
    /// The settings, or None: write defaults with [`Store::save`].
    pub settings: Option<String>,
    /// Started by Windows at sign-in: stay in the tray and ask nothing.
    pub autostart: bool,
    /// Just updated.
    pub updated: bool,
    /// Folder the settings were restored from in this first run, for files an older version kept next to them.
    pub restored: Option<PathBuf>,
}

/// First thing in `main`: handles the command line, a second start, the first-run questions and the settings file.
/// None: nothing more to do, end the program.
pub fn start(info: &'static AppInfo, hooks: Hooks) -> Option<Started> {
    sys::only_windows_dlls();
    let args: Vec<String> = std::env::args_os().skip(1).map(|a| a.to_string_lossy().into_owned()).collect();
    let has = |a: &str| args.iter().any(|x| x.eq_ignore_ascii_case(a));
    let mut home = Home::new(info, sys::exe_path(), hooks);
    crate::crash::install(info.title(), home.data.clone());
    home.read_copy_note();
    let mut store = home.store();
    if let Loaded::Text(t) = store.load() {
        let (mode, size) = (hooks.look)(&t);
        theme::set(mode, size);
    } else {
        theme::set(Mode::Dark, 100);
    }
    theme::apply_to_menus();

    if has("--uninstall") {
        // The question comes first: after Cancel a running copy goes on as before.
        home.remove(None, true);
        return None;
    }
    let (autostart, updated) = (has("/autostart"), has("/updated"));
    let Some(single) = sys::SingleInstance::take(&info.mutex(), if updated { 10_000 } else { 0 }) else {
        window::wake_running(info);
        return None;
    };
    home.single = Some(single);
    if !home.prepare(autostart) {
        return None;
    }
    update::clean_up(info, &home.dir, &home.data, &home.exe_name());
    let mut store = home.store();
    let settings = home.load_settings(&mut store, autostart);
    if let Some(t) = &settings {
        let (mode, size) = (hooks.look)(t);
        theme::set(mode, size);
    }
    home.sync_autostart();
    let restored = home.restored.take();
    Some(Started { restored, home, store, settings, autostart, updated })
}

impl Home {
    pub fn new(info: &'static AppInfo, exe: PathBuf, hooks: Hooks) -> Home {
        let dir = exe.parent().map(Path::to_path_buf).unwrap_or_default();
        Home { info, data: dir.join("Data"), dir, exe, copy: None, hooks, restored: None, single: None }
    }

    /// The user may have renamed the exe.
    pub(crate) fn exe_name(&self) -> String {
        self.exe.file_name().map_or_else(|| self.info.exe(), |n| n.to_string_lossy().into_owned())
    }
    fn settings_file(&self) -> PathBuf {
        self.data.join(self.info.settings_file)
    }
    fn store(&self) -> Store {
        Store::new(self.settings_file(), self.copy.clone(), self.hooks.valid)
    }
    fn tell(&self, owner: Option<HWND>, heading: &str, text: &str) {
        dialog::info(owner, self.info.name, heading, text);
    }

    /// Makes `Data` and asks the first-run questions. False: the folder can't be used.
    fn prepare(&mut self, quiet: bool) -> bool {
        let there = self.data.is_dir();
        let fresh = !there || fs::read_dir(&self.data).is_ok_and(|mut d| d.next().is_none());
        if !fresh && !self.is_our_data() {
            if !quiet {
                let text = format!(
                    "{} keeps its settings in a folder named Data next to it, and the one here belongs to another \
                     program:\n{}\n\nMove {} to a folder of its own and start it again.",
                    self.info.name,
                    self.data.display(),
                    self.info.exe()
                );
                self.tell(None, "This folder is used by another program", &text);
            }
            return false;
        }
        if (!there && fs::create_dir(&self.data).is_err()) || !can_write(&self.data) {
            if !there {
                fsx::remove_if_empty(&self.data);
            }
            if !quiet {
                let text = format!(
                    "{} can't write to this folder:\n{}\n\nMove it somewhere writable, such as Documents, and start it again.",
                    self.info.name,
                    self.dir.display()
                );
                self.tell(None, "This folder is read-only", &text);
            }
            return false;
        }
        let note = self.data.join(OWNER_NOTE);
        if !note.exists() {
            _ = fs::write(&note, self.owner_note());
        }
        if fresh && !quiet {
            let from_copy = self.ask_restore();
            if !from_copy {
                self.ask_copy(None);
            }
        }
        true
    }

    fn owner_note(&self) -> String {
        format!("Settings and data of {}. Uninstall in the app removes them.\r\n", self.info.id)
    }

    /// Never use, change or later delete another program's files because its folder has the same name.
    fn is_our_data(&self) -> bool {
        // An app this one can take settings from has a Data folder that looks the same: when it lives here, it's its.
        let shared = self.info.import_from.iter().any(|n| self.dir.join(format!("{n}.exe")).is_file());
        fsx::holds_text(&self.data.join(OWNER_NOTE), &self.owner_note())
            || (!shared && self.good_settings(&self.data).is_some())
    }

    /// Loads the settings; offers the copy when the file is gone or damaged.
    fn load_settings(&self, store: &mut Store, quiet: bool) -> Option<String> {
        let problem = match store.load() {
            Loaded::Text(t) => return Some(t),
            Loaded::Missing => "The settings file is gone.",
            Loaded::Damaged => {
                "The settings file is empty or damaged. It is kept as a separate file in the Data folder."
            }
            Loaded::Unreadable => "Windows can't open the settings file. Another program may be using it.",
        };
        let copy = store.from_copy()?;
        // Unattended: use the copy's settings for now without asking. Nothing on the disk changes.
        if !quiet {
            let d = Dialog::new(self.info.name, "Use the saved copy of your settings?", problem)
                .choice(OK, "Use the saved copy", &self.copy_text(), Kind::Normal)
                .choice(CANCEL, "Start with default settings", "The copy is kept.", Kind::Normal)
                .default(OK);
            if d.show(None).id != OK {
                // The defaults must not replace the only good copy.
                if let Some(c) = store.file().file_name().and_then(|n| Some(self.copy.as_ref()?.join(n))) {
                    _ = settings::set_aside(&c, "previous");
                }
                return None;
            }
            _ = store.save(&copy);
        }
        Some(copy)
    }

    fn copy_text(&self) -> String {
        self.copy.as_ref().map(|c| format!("In {}", c.display())).unwrap_or_default()
    }

    // ---- first run ----

    /// Folders that may hold settings of this app, or of `import_from` apps (never written to).
    fn saved_places(&self) -> Vec<PathBuf> {
        let names = std::iter::once(self.info.id).chain(self.info.import_from.iter().copied());
        let mut out = Vec::new();
        for n in names {
            for base in [sys::appdata(), sys::documents()].into_iter().flatten() {
                out.push(base.join(format!("{n} Settings")));
            }
        }
        // An older or renamed copy unzipped next to this one.
        if let Some(parent) = self.dir.parent() {
            for n in self.info.import_from {
                out.push(parent.join(n).join("Data"));
            }
        }
        out.retain(|d| self.good_settings(d).is_some());
        out
    }

    fn good_settings(&self, dir: &Path) -> Option<String> {
        match Store::new(dir.join(self.info.settings_file), None, self.hooks.valid).load() {
            Loaded::Text(t) => Some(t),
            _ => None,
        }
    }

    /// Finds settings in a folder the user picked: there, or in the folders this app and its relatives make. The
    /// source is only read.
    pub fn find_settings(&self, picked: &Path) -> Option<(PathBuf, String)> {
        let mut dirs = vec![picked.to_path_buf(), picked.join("Data")];
        for n in std::iter::once(self.info.id).chain(self.info.import_from.iter().copied()) {
            dirs.push(picked.join(format!("{n} Settings")));
            dirs.push(picked.join(n).join("Data"));
        }
        dirs.into_iter().find_map(|d| self.good_settings(&d).map(|t| (d, t)))
    }

    /// True when settings were restored from this app's own copy, which then stays the copy.
    fn ask_restore(&mut self) -> bool {
        let found = self.saved_places();
        let text = if found.is_empty() {
            "Restore settings from an earlier copy, or start fresh."
        } else {
            "Saved settings found. Restore them, pick another folder, or start fresh."
        };
        let (browse, fresh) = (100 + found.len() as i32, 101 + found.len() as i32);
        let mut d = Dialog::new(self.info.name, "Restore saved settings?", text);
        for (i, dir) in found.iter().enumerate() {
            let detail = format!("Saved earlier in {}", dir.display());
            d = d.choice(100 + i as i32, "Restore my settings", &detail, Kind::Normal);
        }
        let file = self.info.settings_file;
        d = d
            .choice(browse, "Restore from a folder...", &format!("Choose the folder with {file}"), Kind::Normal)
            .choice(fresh, "Start fresh", "Use the default settings", Kind::Normal)
            .default(if found.is_empty() { fresh } else { 100 })
            .cancel(fresh);
        let id = d.show(None).id;
        if id == fresh {
            return false;
        }
        let picked = if id == browse {
            let title = format!("Choose the folder with {file}");
            sys::pick_folder(None, &title).and_then(|p| {
                let f = self.find_settings(&p);
                if f.is_none() {
                    self.tell(None, "No saved settings found", &format!("No {file} there. Starting with defaults."));
                }
                f
            })
        } else {
            found.get((id - 100) as usize).and_then(|d| Some((d.clone(), self.good_settings(d)?)))
        };
        let Some((dir, text)) = picked else {
            return false;
        };
        if fsx::write_replace(&self.settings_file(), text.as_bytes()).is_err() {
            return false;
        }
        if let Err(e) = self.copy_extras(&dir, &self.data) {
            self.tell(
                None,
                "Not everything was restored",
                &format!("Some files are still in:\n{}\n{e}", dir.display()),
            );
        }
        self.restored = Some(dir.clone());
        // Only a folder this app made itself goes on as its copy.
        let own = self.is_copy_folder(&dir);
        if own {
            self.write_copy_note(Some(dir));
        }
        own
    }

    /// Asks where to keep a copy of the settings. Also for a button in the app.
    pub fn ask_copy(&mut self, owner: Option<HWND>) {
        let own = sys::appdata().map(|a| a.join(self.info.copy_folder()));
        let mut d = Dialog::new(
            self.info.name,
            "Keep a copy of your settings outside this folder?",
            "Updated whenever settings change. Restore it later in a new copy.",
        );
        if let Some(o) = &own {
            let detail = format!("Survives deleting this folder. Saved in {}", o.display());
            d = d.choice(100, "Keep a copy in my user folder (recommended)", &detail, Kind::Normal);
        }
        let d = d
            .choice(101, "Keep a copy in a folder I choose...", "An app folder is created inside.", Kind::Normal)
            .choice(
                102,
                "No copy (default)",
                "Everything stays here. Deleting the folder removes the app.",
                Kind::Normal,
            )
            .default(102)
            .cancel(CANCEL);
        let to = match d.show(owner).id {
            100 => own,
            101 => self.pick_copy_folder(owner, "Choose where to keep the copy. An app folder is created inside."),
            // What is in the old copy stays there; it is only no longer updated.
            102 => return self.write_copy_note(None),
            _ => None,
        };
        let Some(to) = to else { return };
        // Settings from another time are there: they stay, under another name.
        let mut s = self.store();
        s.load();
        match s.set_copy(Some(to.clone())) {
            Ok(()) => {
                if let Err(e) = self.start_extras(&to) {
                    self.tell(owner, "The copy isn't complete", &format!("{}\n{e}", to.display()));
                }
                self.write_copy_note(Some(to));
            }
            Err(_) => self.tell(owner, "Couldn't keep a copy there", &format!("{}", to.display())),
        }
    }

    // ---- where the copy is ----

    /// A folder inside the app's own would go together with the app.
    fn is_inside(&self, dir: &Path) -> bool {
        let full = |p: &Path| fs::canonicalize(p).unwrap_or(p.into()).to_string_lossy().to_lowercase();
        Path::new(&full(dir)).starts_with(full(&self.dir))
    }
    /// Asks for a folder outside the app's own. None: canceled.
    fn pick_copy_folder(&self, owner: Option<HWND>, title: &str) -> Option<PathBuf> {
        loop {
            let to = sys::pick_folder(owner, title)?;
            if !self.is_inside(&to) {
                return Some(to.join(self.info.copy_folder()));
            }
            let text = format!("{}\n\nIt is in the app's own folder and would be deleted with it.", to.display());
            let ask = Dialog::new(self.info.name, "Choose a folder outside the app's", &text)
                .button(CANCEL, "Cancel", Kind::Normal)
                .button(100, "Choose another folder", Kind::Primary);
            if ask.show(owner).id != 100 {
                return None;
            }
        }
    }

    fn is_copy_folder(&self, dir: &Path) -> bool {
        let ours = self.info.copy_folder();
        dir.is_absolute() && dir.file_name().is_some_and(|n| n.eq_ignore_ascii_case(&ours))
    }

    /// `backup.txt` is a text file anyone can change, so a folder with another name is not believed.
    fn read_copy_note(&mut self) {
        let text = fsx::read_limited(&self.data.join(COPY_NOTE), 64 << 10).map(|b| fsx::decode_text(&b));
        self.copy = text.ok().and_then(|t| {
            let path = t.lines().filter_map(settings::split_line).find(|(k, _)| *k == "Path")?.1;
            Some(PathBuf::from(path)).filter(|p| self.is_copy_folder(p))
        });
    }

    fn write_copy_note(&mut self, dir: Option<PathBuf>) {
        let note = self.data.join(COPY_NOTE);
        match &dir {
            Some(d) => {
                let text = format!(
                    "A copy of {} is kept in this folder each time settings change.\r\nDelete this file to stop that. \
                     Uninstall removes the copy if you pick \"delete everything\".\r\n\r\nPath = {}\r\n",
                    self.info.settings_file,
                    d.display()
                );
                _ = fsx::write_replace(&note, text.as_bytes());
            }
            None => _ = fsx::delete_file(&note),
        }
        self.copy = dir;
    }

    // ---- Start with Windows ----

    fn run_exe(&self) -> Option<PathBuf> {
        let v = sys::reg_text(RUN, self.info.id)?;
        let exe = match v.strip_prefix('"') {
            Some(rest) => rest.split('"').next().unwrap_or(""),
            None => v.split(" /").next().unwrap_or(""),
        };
        Some(exe.into())
    }
    fn is_me(&self, exe: &Path) -> bool {
        exe.as_os_str().eq_ignore_ascii_case(self.exe.as_os_str())
    }

    /// Whether Windows starts this copy at sign-in. Off too when it was switched off in Windows Settings.
    pub fn autostart(&self) -> bool {
        !self.off_in_windows() && self.run_exe().is_some_and(|e| self.is_me(&e))
    }
    fn off_in_windows(&self) -> bool {
        sys::reg_first_byte(RUN_STATE, self.info.id).is_some_and(|b| b & 1 == 1)
    }

    pub fn set_autostart(&self, on: bool) -> bool {
        let note = self.data.join(RUN_NOTE);
        if !on {
            if self.run_exe().is_some_and(|e| self.is_me(&e)) {
                sys::reg_delete(RUN, self.info.id);
            }
            // Uninstall may run where Data is another program's.
            if fsx::holds_text(&note, "Start with Windows is on") {
                _ = fsx::delete_file(&note);
            }
            return true;
        }
        let command = format!("\"{}\" /autostart", self.exe.display());
        if !sys::reg_set_text(RUN, self.info.id, &command) {
            return false;
        }
        let text = format!(
            "Start with Windows is on. This is the only change made outside this folder:\r\n  \
             Registry value: HKEY_CURRENT_USER\\{RUN}\\{}\r\n  Command: {command}\r\nTurn it off in the app, in \
             Windows Settings > Apps > Startup, or with Uninstall.\r\n",
            self.info.id
        );
        _ = fsx::write_replace(&note, text.as_bytes());
        true
    }

    /// For the switch: turns it off at once, asks before turning it on.
    pub fn toggle_autostart(&self, owner: Option<HWND>) {
        if self.autostart() {
            self.set_autostart(false);
            return;
        }
        let name = self.info.name;
        if !self.run_exe().is_some_and(|e| self.is_me(&e)) {
            let text = format!(
                "Adds {name} to the apps Windows starts at sign-in. It is the only change made outside this folder. \
                 Turn it off here, in Windows Settings > Apps > Startup, or with Uninstall.\n\nKeep the folder on this \
                 PC's own drive so it is there at sign-in."
            );
            let yes = Dialog::new(name, "Start with Windows?", &text)
                .button(CANCEL, "Cancel", Kind::Normal)
                .button(100, "Start with Windows", Kind::Primary)
                .show(owner);
            if yes.id != 100 {
                return;
            }
            if !self.set_autostart(true) {
                let why = "Windows refused the change. A policy on this PC may block it.";
                self.tell(owner, "Couldn't turn it on", why);
                return;
            }
        }
        if self.off_in_windows() {
            let text = format!(
                "{name} was turned off in Windows Settings or Task Manager, and only Windows can turn it back on. Open \
                 the Startup page in Windows Settings and switch {name} on."
            );
            let open = Dialog::new(name, "Turned off in Windows", &text)
                .button(CANCEL, "Cancel", Kind::Normal)
                .button(100, "Open Windows Settings", Kind::Primary)
                .show(owner);
            if open.id == 100 {
                sys::open("ms-settings:startupapps");
            }
        }
    }

    /// At every start: follows a moved folder and removes the entry of a deleted one.
    fn sync_autostart(&self) {
        let noted = self.data.join(RUN_NOTE).is_file();
        match self.run_exe() {
            None if noted => _ = fsx::delete_file(&self.data.join(RUN_NOTE)),
            None => {}
            Some(e) if self.is_me(&e) => {
                if !noted {
                    let blocked = !self.autostart();
                    if !blocked {
                        self.set_autostart(true);
                    }
                }
            }
            // Noted here, but it points to a file that is gone: this folder was moved.
            Some(e) if !e.exists() => {
                if noted {
                    self.set_autostart(true);
                } else {
                    sys::reg_delete(RUN, self.info.id);
                }
            }
            Some(_) => {}
        }
    }

    // ---- uninstall ----

    /// Every file the app may have made, by exact name. `data_too`: the Data folder is this app's.
    fn own_files(&self, data_too: bool) -> Vec<PathBuf> {
        let mut out = if data_too { self.own_data_files() } else { Vec::new() };
        for (name, text) in self.info.shipped {
            // Programs are not here: they may be in use, see `programs`.
            let p = self.dir.join(name);
            if fsx::holds_text(&p, text) {
                out.push(p);
            }
        }
        out.retain(|p| fs::symlink_metadata(p).is_ok());
        out
    }

    fn own_data_files(&self) -> Vec<PathBuf> {
        let file = self.settings_file();
        let mut out = vec![file.clone(), fsx::with_suffix(&file, ".tmp")];
        for what in ["unreadable", "previous"] {
            out.extend((1..=SIDE_FILES).map(|n| side_name(&file, what, n)));
        }
        for f in [OWNER_NOTE, COPY_NOTE, RUN_NOTE, crate::crash::FILE, update::FILE, "write-test.tmp"] {
            out.push(self.data.join(f));
            out.push(self.data.join(format!("{f}.tmp")));
        }
        for f in self.info.data_files.iter().map(|f| Pattern::new(f)) {
            out.extend(matching(&self.data, f.files));
            out.extend(matching(&self.data, &format!("{}.tmp", f.files)));
        }
        out
    }

    /// Asks, then removes the app. True: it is gone (the exe goes as soon as the program ends). Then exit at once and
    /// save nothing more.
    pub fn uninstall(&self, owner: Option<HWND>) -> bool {
        self.remove(owner, false)
    }

    /// `other_copy`: this program was started only to uninstall, and the app may be running.
    fn remove(&self, owner: Option<HWND>, other_copy: bool) -> bool {
        let name = self.info.name;
        // `--uninstall` can run in a folder where the app never started because Data is another program's.
        let our_data = self.is_our_data();
        let copy = self.copy.as_ref().filter(|_| our_data);
        let have = our_data && self.settings_file().is_file();
        let text = format!("Removes {name}, its settings, its startup entry and its files.");
        let mut d = Dialog::new(name, "Uninstall?", &text);
        d = if have {
            // Files with a name of their own are named, so nobody deletes them by accident.
            let mut names: Vec<&str> = vec!["settings"];
            for p in self.extras().filter(|p| !p.name.is_empty()) {
                if !names.contains(&p.name) && !matching(&self.data, p.files).is_empty() {
                    names.push(p.name);
                }
            }
            let keep = format!("Uninstall and keep my {}", and(&names));
            let gone = match names.len() {
                1 => "Also deletes the outside settings copy, if any.".to_string(),
                _ => format!("Also deletes your {}, here and in the outside copy, if any.", and(&names[1..])),
            };
            d.choice(100, &keep, "Saved to a folder you choose. Restore them later.", Kind::Normal).choice(
                101,
                "Uninstall and delete everything",
                &gone,
                Kind::Danger,
            )
        } else {
            d.button(101, "Uninstall", Kind::Danger)
        };
        let keep = match d.button(CANCEL, "Cancel", Kind::Normal).default(CANCEL).show(owner).id {
            100 => true,
            101 => false,
            _ => return false,
        };

        let mut kept = None;
        if keep {
            let to = match copy.filter(|c| !self.is_inside(c)) {
                Some(c) => Some(c.clone()),
                None => {
                    self.pick_copy_folder(owner, "Choose where to keep your settings. An app folder is created inside.")
                }
            };
            let Some(to) = to else { return false };
            if other_copy && !self.close_running(owner) {
                return false;
            }
            if let Err(e) = self.keep_settings(&to) {
                let text = format!("Couldn't save the settings to:\n{}\n{e}\n\nNothing was removed.", to.display());
                self.tell(owner, "Saving settings failed", &text);
                return false;
            }
            kept = Some(to);
        }

        if other_copy && !self.close_running(owner) {
            return false;
        }
        if let Err(why) = (self.hooks.revert)(self) {
            self.tell(owner, "Nothing was removed", &why);
            return false;
        }
        if let Some(to) = &kept
            && let Err(e) = self.keep_changes(to)
        {
            let text = format!("Couldn't save the settings to:\n{}\n{e}\n\nNothing was removed.", to.display());
            self.tell(owner, "Saving settings failed", &text);
            return false;
        }
        // Nothing to click any more while the files go and the last message shows.
        let owner = owner.and_then(|w| {
            // SAFETY: the app's own window.
            unsafe { _ = ShowWindow(w, SW_HIDE) };
            None
        });
        // A download that still runs would write into the folder that is being removed.
        update::stop();
        self.set_autostart(false);
        let mut left = Vec::new();
        // Files in the folder of the copy that aren't the app's.
        let mut others = false;
        // Without settings here there was no question about the copy, which may be the only good one: it stays.
        if !have {
            kept = copy.filter(|c| self.good_settings(c).is_some()).cloned();
        } else if !keep && let Some(c) = copy {
            left = self.delete_copy(c);
            others = c.is_dir();
        }
        left.extend(self.delete_files(owner, our_data));

        let mut text = match &kept {
            Some(k) => format!("Your settings are kept in:\n{}", k.display()),
            None if others => {
                let c = copy.map(|c| c.display().to_string()).unwrap_or_default();
                format!("Your settings are deleted. Other files are still in the folder of the copy:\n{c}")
            }
            None => "Nothing was kept.".to_string(),
        };
        let heading = if left.is_empty() {
            format!("{name} has been removed")
        } else {
            text += "\n\nThese files are still there. Delete them yourself when no program uses them:";
            left.iter().for_each(|p| text += &format!("\n{}", p.display()));
            format!("{name} is removed, except for some files")
        };
        self.tell(owner, &heading, &text);
        self.delete_exe();
        true
    }

    // ---- files that belong to the settings: `data_files` that start with "+" ----

    fn extras(&self) -> impl Iterator<Item = Pattern> {
        self.info.data_files.iter().map(|f| Pattern::new(f)).filter(|p| p.extra)
    }

    /// Copies them from one folder to another. Files there that are the same or newer stay.
    fn copy_extras(&self, from: &Path, to: &Path) -> std::io::Result<()> {
        for f in self.extras() {
            for p in matching(from, f.files) {
                if let Ok(rel) = p.strip_prefix(from) {
                    copy_if_newer(&p, &to.join(rel), false)?;
                }
            }
        }
        Ok(())
    }
    /// The first time in a copy folder: files of this kind that are there already, from another time or another PC, are
    /// kept under another name, like the settings.
    fn start_extras(&self, to: &Path) -> std::io::Result<()> {
        if self.copy.as_deref() != Some(to) {
            for p in self.extras().flat_map(|f| matching(to, f.files)) {
                let Ok(old) = fs::read(&p) else { continue };
                let rel = p.strip_prefix(to).unwrap_or(&p);
                let aside = p.file_stem().is_some_and(|n| n.to_string_lossy().contains(" (previous"));
                if !aside && fs::read(self.data.join(rel)).ok() != Some(old) {
                    settings::set_aside(&p, "previous")?;
                }
            }
        }
        self.copy_extras(&self.data, to)
    }
    /// What the app changed since [`Home::keep_settings`], for example by its `revert`.
    fn keep_changes(&self, to: &Path) -> std::io::Result<()> {
        if self.good_settings(&self.data).is_some() {
            let (data, file) = (fs::read(self.settings_file())?, to.join(self.info.settings_file));
            if fs::read(&file).ok().as_ref() != Some(&data) {
                fsx::write_replace(&file, &data)?;
            }
        }
        self.copy_extras(&self.data, to)
    }
    /// Deletes the app's files in the settings copy. Returns the ones that couldn't be deleted.
    fn delete_copy(&self, c: &Path) -> Vec<PathBuf> {
        let f = c.join(self.info.settings_file);
        let extras: Vec<PathBuf> = self.extras().flat_map(|f| matching(c, f.files)).collect();
        let side = |f: &PathBuf, what| (1..=SIDE_FILES).map(|n| side_name(f, what, n)).collect::<Vec<_>>();
        let mut all = [side(&f, "previous"), side(&f, "unreadable")].concat();
        extras.iter().for_each(|p| all.extend(side(p, "previous")));
        all.push(f);
        all.extend(extras.iter().cloned());
        all.retain(|p| fsx::delete_file(p).is_err());
        for p in &extras {
            p.parent().map(fsx::remove_if_empty);
        }
        fsx::remove_if_empty(c);
        all
    }
    /// Call after writing such a file (name relative to `Data`), so the settings copy has it too. False when that
    /// failed.
    pub fn extra_changed(&self, name: &str) -> bool {
        let Some(c) = &self.copy else { return true };
        copy_if_newer(&self.data.join(name), &c.join(name), false).is_ok()
    }
    /// Deletes such a file (name relative to `Data`), also from the settings copy.
    pub fn delete_extra(&self, name: &str) -> std::io::Result<()> {
        if let Some(c) = &self.copy {
            fsx::delete_file(&c.join(name))?;
        }
        fsx::delete_file(&self.data.join(name))
    }

    /// Before the originals go: copies the settings file as it is, even one this version can't read. Files that are
    /// there already and differ stay too, under another name.
    fn keep_settings(&self, to: &Path) -> std::io::Result<()> {
        let file = to.join(self.info.settings_file);
        let data = fs::read(self.settings_file())?;
        fs::create_dir_all(to)?;
        if self.good_settings(&self.data).is_none() && self.good_settings(to).is_some() {
            // Never put a damaged file in place of a good one.
            let free = (1..=SIDE_FILES).map(|n| side_name(&file, "unreadable", n)).find(|p| !p.exists());
            fsx::write_replace(&free.ok_or(std::io::ErrorKind::AlreadyExists)?, &data)?;
        } else {
            if fs::read(&file).is_ok_and(|old| old != data) {
                settings::set_aside(&file, "previous")?;
            }
            fsx::write_replace(&file, &data)?;
        }
        for f in self.extras() {
            for p in matching(&self.data, f.files) {
                if let Ok(rel) = p.strip_prefix(&self.data) {
                    copy_if_newer(&p, &to.join(rel), true)?;
                }
            }
        }
        Ok(())
    }

    /// Files next to the exe that are ours by their name alone. Another program may still use one; what can't be
    /// deleted now is left to the hidden command line.
    fn programs(&self) -> impl Iterator<Item = &'static str> {
        self.info.shipped.iter().filter(|s| s.1.is_empty()).map(|s| s.0)
    }

    /// Deletes the app's own files and returns the ones the user chose to skip.
    fn delete_files(&self, owner: Option<HWND>, our_data: bool) -> Vec<PathBuf> {
        let mut left = Vec::new();
        if our_data {
            fsx::remove_work_folder(&self.data.join(update::FOLDER));
        }
        for p in self.own_files(our_data) {
            while fsx::delete_file(&p).is_err() {
                let text = format!("{}\n\nIt may be in use. Close it and try again.", p.display());
                let d = Dialog::new(self.info.name, "Couldn't delete a file", &text)
                    .button(CANCEL, "Skip this file", Kind::Normal)
                    .button(100, "Try again", Kind::Primary);
                if d.show(owner).id != 100 {
                    left.push(p.clone());
                    break;
                }
            }
        }
        for f in self.info.data_files.iter().filter(|_| our_data) {
            let mut folder = Path::new(Pattern::new(f).files).parent();
            while let Some(d) = folder.filter(|d| !d.as_os_str().is_empty()) {
                fsx::remove_if_empty(&self.data.join(d));
                folder = d.parent();
            }
        }
        for name in self.programs() {
            _ = fsx::delete_file(&self.dir.join(name));
        }
        left
    }

    /// Ends another running copy of this app. False, and the user is told: it is still open, for example because it
    /// shows a question.
    fn close_running(&self, owner: Option<HWND>) -> bool {
        let class = self.info.tray_class();
        if let Some(h) = sys::find_window(&class) {
            sys::post(h, windows::Win32::UI::WindowsAndMessaging::WM_COMMAND, CMD_EXIT as usize, 0);
        }
        loop {
            // One that doesn't answer is still finishing its work, which may take a while. One that answers and stays
            // has a question open.
            let (mut idle, mut busy) = (0, 0);
            while idle < 50 && busy < 240 {
                let Some(h) = sys::find_window(&class) else { return true };
                if sys::answers(h, 500) {
                    idle += 1
                } else {
                    busy += 1
                }
                std::thread::sleep(std::time::Duration::from_millis(100));
            }
            let text = format!(
                "Close {} first. If you don't see its window, look for its icon next to the clock.",
                self.info.name
            );
            let ask = Dialog::new(self.info.name, "Still running", &text)
                .button(CANCEL, "Don't uninstall", Kind::Normal)
                .button(100, "Try again", Kind::Primary);
            if ask.show(owner).id != 100 {
                return false;
            }
        }
    }

    /// A program can't delete itself while it runs: a hidden command line waits for it to end, deletes the exe and
    /// then the folders if they are empty (`rd` without `/s`). The paths travel as variables that are filled in
    /// after the line is read, so signs such as % and & in a folder name mean nothing.
    fn delete_exe(&self) {
        // Programs that are still in use: once more every 10 seconds for 10 minutes. Their names are part of this
        // app, not input.
        let later: String = self
            .programs()
            .filter(|n| self.dir.join(n).exists())
            .map(|n| {
                let file = format!("\"!APP_DIR!\\{n}\"");
                format!("(for /l %i in (1,1,60) do @if exist {file} (del /f /q {file} >nul 2>&1 & if exist {file} ping -n 11 127.0.0.1 >nul)) & ")
            })
            .collect();
        let line = format!(
            "/d /v:on /s /c \"ping -n 3 127.0.0.1 >nul & del /f /q \"!APP_EXE!\" >nul 2>&1 & \
             (if exist \"!APP_EXE!\" (ping -n 6 127.0.0.1 >nul & del /f /q \"!APP_EXE!\" >nul 2>&1)) & {later}\
             rd \"!APP_DATA!\" >nul 2>&1 & rd \"!APP_DIR!\" >nul 2>&1\""
        );
        let Some(system) = sys::system_folder() else {
            return;
        };
        let env: [(&str, &Path); 3] = [("APP_EXE", &self.exe), ("APP_DATA", &self.data), ("APP_DIR", &self.dir)];
        _ = sys::start(&system.join("cmd.exe"), &line, &env, true, Some(&system));
    }
}

/// An entry of `data_files`: `+folder\start*.ext|name`.
struct Pattern {
    /// Goes along with the settings copy.
    extra: bool,
    files: &'static str,
    /// What people call these files, for the uninstall question.
    name: &'static str,
}

impl Pattern {
    fn new(entry: &'static str) -> Pattern {
        let (files, name) = entry.split_once('|').unwrap_or((entry, ""));
        let extra = files.starts_with('+');
        Pattern { extra, files: files.trim_start_matches('+'), name }
    }
}

/// "a", "a and b", "a, b and c"
fn and(parts: &[&str]) -> String {
    match parts {
        [] => String::new(),
        [a] => a.to_string(),
        [head @ .., last] => format!("{} and {last}", head.join(", ")),
    }
}

/// The file with this name in `base`, or for `folder\\*.ext` and `folder\\start*.ext` the files of that kind, with that
/// start, in the folder. No links.
fn matching(base: &Path, pattern: &str) -> Vec<PathBuf> {
    let Some((start, ext)) = pattern.split_once("*.") else { return vec![base.join(pattern)] };
    let (folder, start) = start.rsplit_once('\\').unwrap_or(("", start));
    let start = start.to_lowercase();
    let dir = base.join(folder);
    if fsx::is_link(&dir) {
        return Vec::new();
    }
    let ext = format!(".{}", ext.to_lowercase());
    let of_kind = |p: &PathBuf| {
        let name = p.file_name().map(|n| n.to_string_lossy().to_lowercase());
        let ours = |n: String| {
            n.starts_with(&start)
                && (ext == ".*" || n.len() >= start.len() + ext.len() && n.ends_with(&ext) && n != ext)
        };
        name.is_some_and(ours) && p.is_file() && !fsx::is_link(p)
    };
    fs::read_dir(&dir).into_iter().flatten().map_while(Result::ok).map(|e| e.path()).filter(of_kind).collect()
}

/// Copies one file as a whole: the new one is complete before it takes its place. A missing or empty source and a newer
/// target are left alone; anything else that goes wrong is an error, because the original may be deleted next.
/// `both`: a target with something else in it is kept under another name instead, so neither is lost.
fn copy_if_newer(from: &Path, to: &Path, both: bool) -> std::io::Result<()> {
    let info = match fs::metadata(from) {
        Err(e) if e.kind() == std::io::ErrorKind::NotFound => return Ok(()),
        r => r?,
    };
    if info.len() == 0 {
        return Ok(());
    }
    if let Ok(old) = fs::metadata(to) {
        // Windows keeps the time of a copied file, so the same time and size is the same file.
        let (new_time, old_time) = (info.modified()?, old.modified()?);
        if old_time == new_time && old.len() == info.len() {
            return Ok(());
        }
        if both {
            if old.len() == info.len() && fs::read(to)? == fs::read(from)? {
                return Ok(());
            }
            settings::set_aside(to, "previous")?;
        } else if old_time > new_time {
            return Ok(());
        }
    }
    let dir = to.parent().unwrap_or(to);
    if fsx::is_link(dir) {
        return Err(std::io::Error::other(format!("{} is a link", dir.display())));
    }
    fs::create_dir_all(dir)?;
    let part = fsx::with_suffix(to, ".tmp");
    let done = fs::copy(from, &part).and_then(|_| {
        if fs::metadata(&part)?.len() != info.len() {
            return Err(std::io::Error::other("the copy is not complete"));
        }
        // The read-only mark is copied too.
        fsx::make_writable(&part)?;
        fs::OpenOptions::new().write(true).open(&part)?.sync_all()?;
        fsx::make_writable(to)?;
        fs::rename(&part, to)
    });
    if done.is_err() {
        _ = fsx::delete_file(&part);
    }
    done
}

fn can_write(dir: &Path) -> bool {
    let t = dir.join("write-test.tmp");
    let ok = fs::write(&t, b"x").is_ok();
    _ = fsx::delete_file(&t);
    ok
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::fsx::test_dir;

    static INFO: AppInfo = AppInfo {
        name: "Test app (preview)",
        id: "Appkit-Test",
        version: "1.0.0",
        settings_file: "settings.ini",
        data_files: &["cache.bin", "profiles\\*.json", "+Apps\\*.txt"],
        shipped: &[("README.txt", "Test app readme"), ("LICENSE.txt", "Test license"), ("appkit_test.dll", "")],
        import_from: &["Old Test"],
        update_repo: "",
        update_branch: "",
    };
    const HOOKS: Hooks = Hooks { valid: |_| true, look: |_| (Mode::Dark, 100), revert: |_| Ok(()) };

    fn home(d: &Path) -> Home {
        let mut h = Home::new(&INFO, d.join("app").join("Appkit-Test.exe"), HOOKS);
        fs::create_dir_all(&h.data).unwrap();
        h.read_copy_note();
        h
    }

    #[test]
    fn uninstall_deletes_only_its_own_files() {
        let d = test_dir("own-files");
        let h = home(&d);
        let (data, app) = (h.data.clone(), h.dir.clone());
        fs::create_dir(data.join("profiles")).unwrap();
        fs::create_dir_all(data.join("update").join("x")).unwrap();
        let own = [
            data.join("settings.ini"),
            data.join("settings (unreadable 2).ini"),
            data.join("cache.bin"),
            data.join("profiles\\a.json"),
            data.join("update\\x\\new.exe"),
            app.join("LICENSE.txt"),
        ];
        let theirs = [
            data.join("notes.txt"),
            data.join("settings (mine).ini"),
            data.join("profiles\\photo.png"),
            app.join("README.txt"),
            app.join("settings.ini"),
            app.join("portable.txt"),
        ];
        own.iter().for_each(|p| fs::write(p, "Test license").unwrap());
        theirs.iter().for_each(|p| fs::write(p, "someone else's").unwrap());
        // The same names in a Data folder of another program stay.
        assert!(!h.own_files(false).iter().any(|p| p.starts_with(&data)));
        assert!(h.delete_files(None, true).is_empty());
        own.iter().for_each(|p| assert!(!p.exists(), "{p:?}"));
        theirs.iter().for_each(|p| assert!(p.exists(), "{p:?}"));
        fsx::remove_work_folder(&d);
    }

    #[test]
    fn a_pattern_with_a_start_leaves_other_files() {
        let d = test_dir("patterns");
        fs::create_dir(d.join("backups")).unwrap();
        for n in ["App-1.zip", "app-2.ZIP", "App-.zip", "App-1.txt", "App.zip", "mine.zip", ".zip"] {
            fs::write(d.join("backups").join(n), "x").unwrap();
        }
        let found = |p: &str| {
            let mut v: Vec<String> =
                matching(&d, p).iter().map(|p| p.file_name().unwrap().to_string_lossy().into_owned()).collect();
            v.sort();
            v
        };
        assert_eq!(found("backups\\App-*.zip"), ["App-.zip", "App-1.zip", "app-2.ZIP"]);
        assert_eq!(found("backups\\*.zip"), ["App-.zip", "App-1.zip", "App.zip", "app-2.ZIP", "mine.zip"]);
        assert_eq!(found("backups\\App-*.*").len(), 4);
        assert!(found("App-*.zip").is_empty());
        assert_eq!(found("App-1.zip"), ["App-1.zip"], "a plain name is taken as it is");
        fsx::remove_work_folder(&d);
    }

    #[test]
    fn no_copy_turns_the_copy_off_and_esc_does_not() {
        use windows::Win32::UI::WindowsAndMessaging::WM_COMMAND;
        let d = test_dir("copy-off");
        let mut h = home(&d);
        fs::write(h.settings_file(), "a = 1").unwrap();
        let c = d.join(INFO.copy_folder());
        h.write_copy_note(Some(c.clone()));
        for (answer, on) in [(CANCEL, true), (102, false)] {
            let user = std::thread::spawn(move || {
                let (class, title) = (crate::sys::Wide::new("TDialog"), crate::sys::Wide::new(INFO.name));
                for _ in 0..200 {
                    std::thread::sleep(std::time::Duration::from_millis(50));
                    // SAFETY: the texts outlive the call.
                    let w = unsafe { windows::Win32::UI::WindowsAndMessaging::FindWindowW(class.p(), title.p()) };
                    if let Ok(w) = w {
                        std::thread::sleep(std::time::Duration::from_millis(200));
                        _ = sys::post(w, WM_COMMAND, answer as usize, 0);
                        return;
                    }
                }
            });
            h.ask_copy(None);
            user.join().unwrap();
            assert_eq!((h.copy.is_some(), h.data.join(COPY_NOTE).exists()), (on, on));
        }
        assert!(h.is_inside(&h.dir) && h.is_inside(&h.data) && !h.is_inside(&d) && !h.is_inside(&c));
        assert!(!h.is_inside(&d.join("app two")), "a folder whose name only starts the same");
        fsx::remove_work_folder(&d);
    }

    #[test]
    fn a_new_copy_folder_keeps_files_that_were_there() {
        let d = test_dir("copy-extras");
        let mut h = home(&d);
        let c = d.join(INFO.copy_folder());
        for (base, name, text) in [
            (&h.data, "a", "mine"),
            (&h.data, "same", "both"),
            (&c, "a", "theirs"),
            (&c, "same", "both"),
            (&c, "b", "only theirs"),
        ] {
            fs::create_dir_all(base.join("Apps")).unwrap();
            fs::write(base.join("Apps").join(format!("{name}.txt")), text).unwrap();
        }
        let read = |n: &str| fs::read_to_string(c.join("Apps").join(n)).unwrap_or_default();
        h.start_extras(&c).unwrap();
        assert_eq!((read("a.txt"), read("a (previous).txt")), ("mine".into(), "theirs".into()));
        assert_eq!((read("same.txt"), read("same (previous).txt")), ("both".into(), "".into()));
        // One the app writes later doesn't replace theirs either.
        h.copy = Some(c.clone());
        fs::write(h.data.join("Apps\\b.txt"), "mine").unwrap();
        assert!(h.extra_changed("Apps\\b.txt"));
        assert_eq!((read("b.txt"), read("b (previous).txt")), ("mine".into(), "only theirs".into()));
        // The same folder again: these are ours now.
        h.start_extras(&c).unwrap();
        assert_eq!(fs::read_dir(c.join("Apps")).unwrap().count(), 5);
        // What `revert` changes after the settings were kept goes along, without another copy of what was there.
        fs::write(h.settings_file(), "a = 1").unwrap();
        h.keep_settings(&c).unwrap();
        fs::write(h.settings_file(), "a = 2").unwrap();
        let past = std::time::SystemTime::now() + std::time::Duration::from_secs(5);
        fs::write(h.data.join("Apps\\a.txt"), "put back").unwrap();
        fs::File::options().write(true).open(h.data.join("Apps\\a.txt")).unwrap().set_modified(past).unwrap();
        h.keep_changes(&c).unwrap();
        assert_eq!(read("a.txt"), "put back");
        assert_eq!(fs::read_to_string(c.join("settings.ini")).unwrap(), "a = 2");
        assert!(!c.join("settings (previous).ini").exists());
        // Delete everything: all of the app's, also files kept under another name; nothing else.
        fs::write(c.join("settings (unreadable).ini"), "x").unwrap();
        fs::write(c.join("notes.txt"), "mine").unwrap();
        assert!(h.delete_copy(&c).is_empty());
        let left: Vec<_> = fs::read_dir(&c).unwrap().map(|e| e.unwrap().file_name()).collect();
        assert_eq!(left, ["notes.txt"]);
        fsx::remove_work_folder(&d);
    }

    #[test]
    fn a_data_folder_of_another_program_is_refused() {
        let d = test_dir("foreign");
        let hooks = Hooks { valid: |t| t.contains("ours"), ..HOOKS };
        let mut h = Home { hooks, ..home(&d) };
        fs::write(h.data.join("settings.ini"), "theirs = 1").unwrap();
        assert!(!h.prepare(true));
        assert_eq!(fs::read_dir(&h.data).unwrap().count(), 1);
        // Settings of an earlier version, without the note.
        fs::write(h.data.join("settings.ini"), "ours = 1").unwrap();
        assert!(h.prepare(true) && h.data.join(OWNER_NOTE).is_file());
        // The app it can take settings from lives here: Data is that app's, unless our note is in it.
        fs::remove_file(h.data.join(OWNER_NOTE)).unwrap();
        fs::write(h.dir.join("Old Test.exe"), "").unwrap();
        assert!(!h.prepare(true));
        fs::remove_file(h.dir.join("Old Test.exe")).unwrap();
        assert!(h.prepare(true));
        // Damaged later: still ours.
        fs::write(h.data.join("settings.ini"), "").unwrap();
        assert!(h.prepare(true));
        fsx::remove_work_folder(&d);
    }

    #[test]
    fn the_copy_folder_must_have_our_name() {
        let d = test_dir("copy-note");
        let h = home(&d);
        for (path, ok) in [
            (d.join("Appkit-Test Settings").display().to_string(), true),
            (d.join("appkit-test settings").display().to_string(), true),
            (d.join("Documents").display().to_string(), false),
            ("Appkit-Test Settings".into(), false),
            ("C:\\".into(), false),
            ("..".into(), false),
        ] {
            fs::write(h.data.join(COPY_NOTE), format!("note\r\n\r\nPath = {path}\r\n")).unwrap();
            assert_eq!(home(&d).copy.is_some(), ok, "{path}");
        }
        fsx::remove_work_folder(&d);
    }

    #[test]
    fn finds_settings_and_never_changes_them() {
        let d = test_dir("find");
        let h = home(&d);
        let old = d.join("picked").join("Old Test").join("Data");
        fs::create_dir_all(&old).unwrap();
        fs::write(old.join("settings.ini"), "a = 1\n").unwrap();
        let before = fs::metadata(old.join("settings.ini")).unwrap().modified().unwrap();
        let (dir, text) = h.find_settings(&d.join("picked")).unwrap();
        assert_eq!((dir, text.as_str()), (old.clone(), "a = 1\n"));
        assert_eq!(fs::metadata(old.join("settings.ini")).unwrap().modified().unwrap(), before);
        fs::write(old.join("settings.ini"), "\0\0").unwrap();
        assert!(h.find_settings(&d.join("picked")).is_none());
        fsx::remove_work_folder(&d);
    }

    #[test]
    fn a_file_that_cant_be_copied_stops_the_uninstall() {
        use std::os::windows::fs::OpenOptionsExt;
        let d = test_dir("extras-fail");
        let h = home(&d);
        fs::create_dir_all(h.data.join("Apps")).unwrap();
        fs::write(h.data.join("settings.ini"), "a=1").unwrap();
        // Larger than a settings file may be.
        fs::write(h.data.join("Apps\\big.txt"), vec![b'x'; 5 << 20]).unwrap();
        h.keep_settings(&d.join("to")).unwrap();
        assert_eq!(fs::metadata(d.join("to\\Apps\\big.txt")).unwrap().len(), 5 << 20);
        assert!(!d.join("to\\Apps\\big.txt.tmp").exists());
        fs::write(h.data.join("Apps\\locked.txt"), "1").unwrap();
        let held = fs::OpenOptions::new().read(true).share_mode(0).open(h.data.join("Apps\\locked.txt")).unwrap();
        assert!(h.keep_settings(&d.join("to")).is_err());
        drop(held);
    }

    #[test]
    fn names_for_people() {
        let p = Pattern::new("+backups\\*.zip|safety copies");
        assert!(p.extra && p.files == "backups\\*.zip" && p.name == "safety copies");
        assert!(!Pattern::new("cache.bin").extra);
        assert_eq!(and(&["settings"]), "settings");
        assert_eq!(and(&["settings", "a", "b"]), "settings, a and b");
    }

    #[test]
    fn files_that_belong_to_the_settings_go_along() {
        let d = test_dir("extras");
        let mut h = home(&d);
        let copy = d.join("Appkit-Test Settings");
        fs::create_dir_all(h.data.join("Apps")).unwrap();
        for (n, t) in [("settings.ini", "a=1"), ("Apps\\g.txt", "1"), ("Apps\\g.bin", "no"), ("cache.bin", "no")] {
            fs::write(h.data.join(n), t).unwrap();
        }
        h.keep_settings(&copy).unwrap();
        assert_eq!(fs::read(copy.join("Apps\\g.txt")).unwrap(), b"1");
        assert!(!copy.join("Apps\\g.bin").exists() && !copy.join("cache.bin").exists());
        h.copy = Some(copy.clone());
        fs::write(h.data.join("Apps\\h.txt"), "2").unwrap();
        assert!(h.extra_changed("Apps\\h.txt"));
        assert_eq!(fs::read(copy.join("Apps\\h.txt")).unwrap(), b"2");
        // An emptied file never replaces the good copy.
        fs::write(h.data.join("Apps\\g.txt"), "").unwrap();
        assert!(h.extra_changed("Apps\\g.txt"));
        assert_eq!(fs::read(copy.join("Apps\\g.txt")).unwrap(), b"1");
        h.delete_extra("Apps\\h.txt").unwrap();
        assert!(!copy.join("Apps\\h.txt").exists() && !h.data.join("Apps\\h.txt").exists());
    }

    #[test]
    fn keeping_settings_does_not_replace_other_ones() {
        let d = test_dir("keep");
        let h = home(&d);
        let to = d.join("Appkit-Test Settings");
        fs::create_dir(&to).unwrap();
        fs::write(h.settings_file(), "mine").unwrap();
        fs::write(to.join("settings.ini"), "older").unwrap();
        h.keep_settings(&to).unwrap();
        assert_eq!(fs::read_to_string(to.join("settings.ini")).unwrap(), "mine");
        assert_eq!(fs::read_to_string(to.join("settings (previous).ini")).unwrap(), "older");
        // A damaged file doesn't take the place of a good one.
        fs::write(h.settings_file(), "\0\0").unwrap();
        h.keep_settings(&to).unwrap();
        assert_eq!(fs::read_to_string(to.join("settings.ini")).unwrap(), "mine");
        assert_eq!(fs::read(to.join("settings (unreadable).ini")).unwrap(), b"\0\0");
        // Other files: both versions stay, and a read-only one is no problem.
        fs::create_dir_all(h.data.join("Apps")).unwrap();
        fs::create_dir_all(to.join("Apps")).unwrap();
        fs::write(h.data.join("Apps\\g.txt"), "here").unwrap();
        fs::write(to.join("Apps\\g.txt"), "there").unwrap();
        let mut ro = fs::metadata(h.data.join("Apps\\g.txt")).unwrap().permissions();
        ro.set_readonly(true);
        fs::set_permissions(h.data.join("Apps\\g.txt"), ro).unwrap();
        h.keep_settings(&to).unwrap();
        assert_eq!(fs::read_to_string(to.join("Apps\\g.txt")).unwrap(), "here");
        assert_eq!(fs::read_to_string(to.join("Apps\\g (previous).txt")).unwrap(), "there");
        fsx::remove_work_folder(&d);
    }

    #[test]
    fn start_with_windows_follows_the_folder() {
        let d = test_dir("autostart");
        let h = home(&d);
        sys::reg_delete(RUN, INFO.id);
        assert!(!h.autostart());
        h.set_autostart(true);
        assert!(h.autostart() && h.data.join(RUN_NOTE).is_file());
        // The folder moved: same Data, another place.
        let moved = Home { exe: d.join("elsewhere").join("Appkit-Test.exe"), ..home(&d) };
        assert!(!moved.autostart());
        moved.sync_autostart();
        assert!(moved.autostart());
        moved.set_autostart(false);
        assert!(sys::reg_text(RUN, INFO.id).is_none() && !h.data.join(RUN_NOTE).exists());
        // An entry of another copy that still exists is left alone.
        let other = d.join("other.exe");
        fs::write(&other, "x").unwrap();
        sys::reg_set_text(RUN, INFO.id, &format!("\"{}\" /autostart", other.display()));
        h.sync_autostart();
        h.set_autostart(false);
        assert!(sys::reg_text(RUN, INFO.id).is_some());
        fs::remove_file(&other).unwrap();
        h.sync_autostart();
        assert!(sys::reg_text(RUN, INFO.id).is_none());
        fsx::remove_work_folder(&d);
    }
}
