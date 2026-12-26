//! Everything the app keeps lives in `Data` next to its exe. Outside that folder there are only things the user
//! agreed to: a copy of the settings, and the startup entry. Uninstall takes back all of it, file by file.

use std::fs;
use std::path::{Path, PathBuf};

use windows::Win32::Foundation::HWND;
use windows::Win32::UI::WindowsAndMessaging::{SW_HIDE, ShowWindow};

use crate::AppInfo;
use crate::crash;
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
// Texts only our files with these names have. Another program that shares the folder may use the names too.
const OWNER_MARK: &str = "Uninstall in the app removes them.";
/// In the same file until the first-run questions are answered.
const FIRST_RUN: &str = "The questions of the first start are still to come.";
const COPY_MARK: &str = "is kept in this folder each";
const RUN_MARK: &str = "Start with Windows is on";
/// Commands every app's hidden window understands.
pub const CMD_EXIT: u32 = 105;

/// What the shared start needs from the app.
#[derive(Clone, Copy)]
pub struct Hooks {
    /// Whether a text can be this app's settings.
    pub valid: fn(&str) -> bool,
    /// Theme and text size in the settings, so the first question already has the right look.
    pub look: fn(&str) -> (Mode, u32),
    /// Uninstall, after the user agreed: undo what the app changed outside its folder. An error text stops it. Not
    /// called when `Data` is another program's: the app never ran in this folder then.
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
    crash::install(info.title(), home.data.clone());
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
        home.update_copied_extras();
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
        let fresh = !there || self.data_holds_only(&[self.test_file().into()]);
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
        if (!there && fs::create_dir(&self.data).is_err()) || !can_write(&self.data.join(self.test_file())) {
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
        // A start by Windows asks nothing, and the PC can go off while a question is open: then the next start asks.
        let note = self.data.join(OWNER_NOTE);
        let first = fresh || fsx::holds_text(&note, FIRST_RUN);
        if fresh || !fsx::holds_text(&note, &self.owner_note()) {
            self.write_owner_note(first);
        }
        if first && !quiet {
            let from_copy = self.ask_restore();
            if !from_copy {
                self.ask_copy(None);
            }
            self.write_owner_note(false);
        }
        true
    }

    fn write_owner_note(&self, first: bool) {
        let note = self.data.join(OWNER_NOTE);
        let more = if first { format!("{FIRST_RUN}\r\n") } else { String::new() };
        if fsx::is_own(&note, OWNER_MARK) {
            _ = fsx::write_replace(&note, (self.owner_note() + &more).as_bytes());
        }
    }

    /// Written and deleted at every start.
    fn test_file(&self) -> String {
        format!("{} write test.tmp", self.info.id)
    }
    fn owner_note(&self) -> String {
        format!("Settings and data of {}. {OWNER_MARK}\r\n", self.info.id)
    }

    /// Never use, change or later delete another program's files because its folder has the same name.
    fn is_our_data(&self) -> bool {
        // An app this one can take settings from has a Data folder that looks the same: when it lives here, it's its.
        let shared = self.info.import_from.iter().any(|n| self.dir.join(format!("{n}.exe")).is_file());
        let note = self.data.join(OWNER_NOTE);
        if fsx::holds_text(&note, &self.owner_note()) || self.noted_copy().is_some() {
            return true;
        }
        // A preview writes the note before anything else, so without one these are the normal version's settings.
        let preview = self.info.version.contains("-rust.") && !note.exists();
        if shared || preview || fsx::holds_text(&note, OWNER_MARK) {
            return false;
        }
        // Without good settings: ours when nothing is there that isn't.
        self.good_settings(&self.data).is_some()
            || (fsx::is_empty(&self.settings_file()).unwrap_or_else(|e| e.kind() == std::io::ErrorKind::NotFound) && {
                let own = self.marked_data_files().into_iter().chain(update::work_folders(self.info, &self.data));
                let mut own: Vec<_> = own.filter_map(|p| Some(p.file_name()?.to_os_string())).collect();
                own.push(self.info.settings_file.into());
                self.data_holds_only(&own)
            })
    }

    /// Whether nothing is in `Data` but these and what Explorer leaves in folders.
    fn data_holds_only(&self, names: &[std::ffi::OsString]) -> bool {
        let ours = |e: std::io::Result<fs::DirEntry>| {
            e.is_ok_and(|e| {
                let name = e.file_name();
                ["desktop.ini", "Thumbs.db"].iter().any(|x| name.eq_ignore_ascii_case(x))
                    || names.iter().any(|x| name.eq_ignore_ascii_case(x))
            })
        };
        fs::read_dir(&self.data).is_ok_and(|mut d| d.all(ours))
    }

    /// Loads the settings. When the file is gone or can't be used, offers the copy or says what happened.
    fn load_settings(&self, store: &mut Store, quiet: bool) -> Option<String> {
        const AGAIN: i32 = 100;
        loop {
            let loaded = store.load();
            let problem = match loaded {
                Loaded::Text(t) => return Some(t),
                Loaded::Missing => "The settings file is gone.",
                Loaded::Damaged => {
                    "The settings file is empty or damaged. It is kept as a separate file in the Data folder."
                }
                Loaded::Unreadable => "Windows can't open the settings file. Another program may be using it.",
            };
            let copy = store.from_copy();
            if let Some(c) = &copy {
                // Unattended: use the copy's settings for now without asking. Nothing on the disk changes.
                if quiet {
                    store.adopt(c);
                    return copy;
                }
                let d = Dialog::new(self.info.name, "Use the saved copy of your settings?", problem)
                    .choice(OK, "Use the saved copy", &self.copy_text(), Kind::Normal)
                    // The store keeps it under another name when the first settings are saved.
                    .choice(CANCEL, "Start with default settings", "The copy is kept.", Kind::Normal)
                    .default(OK);
                if d.show(None).id != OK {
                    return None;
                }
                store.adopt(c);
                _ = store.save(c);
                if let Some(dir) = &self.copy {
                    self.restore_extras(dir);
                }
                return copy;
            }
            if quiet || (matches!(loaded, Loaded::Missing) && self.copy.is_none()) {
                return None;
            }
            let mut text = problem.to_string();
            if let Some(c) = &self.copy {
                text += &format!(
                    "\n\nThe copy can't be used either. If it is on another drive, connect it:\n{}",
                    c.display()
                );
            }
            let kept = if self.copy.is_some() { "What is in the copy is kept." } else { "" };
            let d = Dialog::new(self.info.name, "Your settings can't be loaded", &text)
                .choice(AGAIN, "Try again", "", Kind::Normal)
                .choice(CANCEL, "Start with default settings", kept, Kind::Normal)
                .default(AGAIN);
            if d.show(None).id != AGAIN {
                return None;
            }
        }
    }

    fn copy_text(&self) -> String {
        self.copy.as_ref().map(|c| format!("In {}", c.display())).unwrap_or_default()
    }

    // ---- first run ----

    /// Folders that may hold settings of this app, or of `import_from` apps (never written to). This app's own come
    /// first, and of each kind the ones changed last.
    fn saved_places(&self) -> Vec<PathBuf> {
        let names = std::iter::once(self.info.id).chain(self.info.import_from.iter().copied());
        let bases = [sys::appdata(), sys::documents()];
        let mut out = Vec::new();
        for n in names {
            for base in bases.iter().flatten() {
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
        out.sort_by_key(|d| (!self.is_copy_folder(d), std::cmp::Reverse(self.changed_at(d))));
        out
    }
    fn changed_at(&self, dir: &Path) -> Option<std::time::SystemTime> {
        fs::metadata(dir.join(self.info.settings_file)).and_then(|m| m.modified()).ok()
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
        // After a canceled or a wrong choice the question comes again.
        loop {
            if let Some(own) = self.ask_restore_once() {
                return own;
            }
        }
    }
    fn ask_restore_once(&mut self) -> Option<bool> {
        let found = self.saved_places();
        let text = if found.is_empty() {
            "Restore settings from an earlier copy, or start fresh."
        } else {
            "Saved settings found. Restore them, pick another folder, or start fresh."
        };
        let (browse, fresh) = (100 + found.len() as i32, 101 + found.len() as i32);
        let mut d = Dialog::new(self.info.name, "Restore saved settings?", text);
        for (i, dir) in found.iter().enumerate() {
            let detail = format!("{}, in {}", age(self.changed_at(dir)), dir.display());
            d = d.choice(100 + i as i32, "Restore my settings", &detail, Kind::Normal);
        }
        let file = self.info.settings_file;
        // The app may have run without questions before, started by Windows.
        let go_on = if self.good_settings(&self.data).is_some() {
            ("Go on as it is", "Keep the settings in use now")
        } else {
            ("Start fresh", "Use the default settings")
        };
        d = d
            .choice(browse, "Restore from a folder...", &format!("Choose the folder with {file}"), Kind::Normal)
            .choice(fresh, go_on.0, go_on.1, Kind::Normal)
            .default(if found.is_empty() { fresh } else { 100 })
            .cancel(fresh);
        let id = d.show(None).id;
        if id == fresh {
            return Some(false);
        }
        let picked = if id == browse {
            let title = format!("Choose the folder with {file}");
            sys::pick_folder(None, &title).and_then(|p| {
                let f = self.find_settings(&p);
                if f.is_none() {
                    self.tell(None, "No saved settings found", &format!("There is no usable {file} there."));
                }
                f
            })
        } else {
            found.get((id - 100) as usize).and_then(|d| Some((d.clone(), self.good_settings(d)?)))
        };
        let (dir, text) = picked?;
        if let Err(e) = Store::new(self.settings_file(), None, self.hooks.valid).save(&text) {
            self.tell(None, "The settings couldn't be restored", &format!("{e}"));
            return None;
        }
        self.restore_extras(&dir);
        self.restored = Some(dir.clone());
        // Only a folder this app made itself goes on as its copy.
        let own = self.is_copy_folder(&dir);
        if own && !self.write_copy_note(Some(dir)) {
            self.tell_copy_note(None, "The copy is only updated until the app closes");
        }
        Some(own)
    }
    fn restore_extras(&self, dir: &Path) {
        if let Err(e) = self.copy_extras(dir, &self.data, true, false) {
            let text = format!("Some files are still in:\n{}\n{e}", dir.display());
            self.tell(None, "Not everything was restored", &text);
        }
    }
    fn tell_copy_note(&self, owner: Option<HWND>, heading: &str) {
        self.tell(owner, heading, &format!("Couldn't change {}", self.data.join(COPY_NOTE).display()));
    }

    /// The same question for a button in the app: from then on `store` keeps its copy in the new place.
    pub fn change_copy(&mut self, owner: Option<HWND>, store: &mut Store) {
        self.ask_copy(owner);
        store.copy_moved(self.copy.clone());
    }

    /// Asks where to keep a copy of the settings. With a [`Store`] open, use [`Home::change_copy`]: a store made before
    /// goes on with the old place.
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
            102 => {
                if !self.write_copy_note(None) {
                    self.tell_copy_note(owner, "The copy is only off until the app closes");
                }
                return;
            }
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
                if !self.write_copy_note(Some(to)) {
                    self.tell_copy_note(owner, "The copy is only updated until the app closes");
                }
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
                // The app's folder itself may be picked too.
                return Some(if self.is_copy_folder(&to) { to } else { to.join(self.info.copy_folder()) });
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
        self.copy = self.noted_copy();
    }
    fn noted_copy(&self) -> Option<PathBuf> {
        let b = fsx::read_limited(&self.data.join(COPY_NOTE), 64 << 10).ok()?;
        let t = fsx::decode_text(&b);
        let path = t.lines().filter_map(settings::split_line).find(|(k, _)| *k == "Path")?.1;
        Some(PathBuf::from(path)).filter(|p| self.is_copy_folder(p))
    }

    /// Ours too when someone shortened it to the line with our folder.
    fn copy_note_is_own(&self) -> bool {
        self.noted_copy().is_some() || fsx::is_own(&self.data.join(COPY_NOTE), COPY_MARK)
    }

    /// False when it couldn't be written: the next start then doesn't know about the copy.
    fn write_copy_note(&mut self, dir: Option<PathBuf>) -> bool {
        let note = self.data.join(COPY_NOTE);
        let own = self.copy_note_is_own();
        let done = match &dir {
            Some(d) => {
                let text = format!(
                    "A copy of {} {COPY_MARK} time settings change.\r\nDelete this file to stop that. \
                     Uninstall removes the copy if you pick \"delete everything\".\r\n\r\nPath = {}\r\n",
                    self.info.settings_file,
                    d.display()
                );
                own && fsx::write_replace(&note, text.as_bytes()).is_ok()
            }
            None => !own || fsx::delete_file(&note).is_ok(),
        };
        self.copy = dir;
        done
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
            if fsx::holds_text(&note, RUN_MARK) {
                _ = fsx::delete_file(&note);
            }
            return true;
        }
        let command = format!("\"{}\" /autostart", self.exe.display());
        if !sys::reg_set_text(RUN, self.info.id, &command) {
            return false;
        }
        let text = format!(
            "{RUN_MARK}. This is the only change made outside this folder:\r\n  \
             Registry value: HKEY_CURRENT_USER\\{RUN}\\{}\r\n  Command: {command}\r\nTurn it off in the app, in \
             Windows Settings > Apps > Startup, or with Uninstall.\r\n",
            self.info.id
        );
        if fsx::is_own(&note, RUN_MARK) {
            _ = fsx::write_replace(&note, text.as_bytes());
        }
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
        let noted = fsx::holds_text(&self.data.join(RUN_NOTE), RUN_MARK);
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
            Some(e) if is_gone(&e) => {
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

    /// Files the shared parts make besides the settings, known by their text or by a name nobody else gives.
    fn marked_data_files(&self) -> Vec<PathBuf> {
        let file = self.settings_file();
        let mut out = vec![fsx::with_suffix(&file, ".tmp")];
        for what in ["unreadable", "previous"] {
            out.extend((1..=SIDE_FILES).map(|n| side_name(&file, what, n)));
        }
        for (name, mark) in [
            (OWNER_NOTE, OWNER_MARK),
            (COPY_NOTE, COPY_MARK),
            (RUN_NOTE, RUN_MARK),
            (crash::FILE, crash::MARK),
            (update::FILE, update::MARK),
        ] {
            let all = [self.data.join(name), self.data.join(format!("{name}.tmp"))];
            out.extend(all.into_iter().filter(|p| fsx::is_own(p, mark)));
        }
        if self.copy_note_is_own() && !out.contains(&self.data.join(COPY_NOTE)) {
            out.push(self.data.join(COPY_NOTE));
        }
        if !update::is_own_file(&self.data) {
            out.retain(|p| *p != self.data.join(update::FILE));
        }
        out.push(self.data.join(self.test_file()));
        out
    }

    fn own_data_files(&self) -> Vec<PathBuf> {
        let mut out = self.marked_data_files();
        out.push(self.settings_file());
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
        let extra = |p: Pattern| matching(&self.data, p.files).iter().any(|f| f.is_file());
        let have = our_data && (self.settings_file().is_file() || self.extras().any(extra));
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
        let others_data = !our_data && fs::read_dir(&self.data).is_ok_and(|mut d| d.next().is_some());
        if !others_data && let Err(why) = (self.hooks.revert)(self) {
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
        // The tests of the updater run in the same program.
        if !cfg!(test) {
            update::stop();
        }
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

    /// Copies them from one folder to another, see [`copy_file`]. An error doesn't stop the rest.
    fn copy_extras(&self, from: &Path, to: &Path, leave_newer: bool, both: bool) -> std::io::Result<()> {
        let mut done = Ok(());
        for p in self.extras().flat_map(|f| matching(from, f.files)) {
            // What was there before a copy started isn't restored.
            if to == self.data && is_side_file(&p) {
                continue;
            }
            if let Ok(rel) = p.strip_prefix(from) {
                done = done.and(copy_file(&p, &to.join(rel), leave_newer, both));
            }
        }
        done
    }
    /// At the start: files the copy missed, for example because its drive wasn't there or the app was closed.
    fn update_copied_extras(&self) {
        if let Some(c) = self.copy.as_ref().filter(|c| c.is_dir()) {
            _ = self.copy_extras(&self.data, c, true, true);
        }
    }
    /// The first time in a copy folder: files of this kind that are there already, from another time or another PC, are
    /// kept under another name, like the settings.
    fn start_extras(&self, to: &Path) -> std::io::Result<()> {
        if self.copy.as_deref() != Some(to) {
            for p in self.extras().flat_map(|f| matching(to, f.files)) {
                let Ok(old) = fs::read(&p) else { continue };
                let rel = p.strip_prefix(to).unwrap_or(&p);
                if !is_side_file(&p) && fs::read(self.data.join(rel)).ok() != Some(old) {
                    settings::set_aside(&p, "previous")?;
                }
            }
        }
        self.copy_extras(&self.data, to, true, false)
    }
    /// What the app changed since [`Home::keep_settings`], for example by its `revert`.
    fn keep_changes(&self, to: &Path) -> std::io::Result<()> {
        if self.good_settings(&self.data).is_some() {
            let (data, file) = (fs::read(self.settings_file())?, to.join(self.info.settings_file));
            if fs::read(&file).ok().as_ref() != Some(&data) {
                fsx::write_replace(&file, &data)?;
            }
        }
        self.copy_extras(&self.data, to, false, false)
    }
    /// Deletes the app's files in the settings copy. Returns the ones that couldn't be deleted.
    fn delete_copy(&self, c: &Path) -> Vec<PathBuf> {
        let f = c.join(self.info.settings_file);
        let extras: Vec<PathBuf> = self.extras().flat_map(|f| matching(c, f.files)).collect();
        let side = |f: &PathBuf, what| (1..=SIDE_FILES).map(|n| side_name(f, what, n)).collect::<Vec<_>>();
        let mut all = [side(&f, "previous"), side(&f, "unreadable")].concat();
        extras.iter().for_each(|p| all.extend(side(p, "previous")));
        all.push(fsx::with_suffix(&f, ".tmp"));
        all.extend(self.extras().flat_map(|f| matching(c, &format!("{}.tmp", f.files))));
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
        copy_file(&self.data.join(name), &c.join(name), false, false).is_ok()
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
        fs::create_dir_all(to)?;
        let file = to.join(self.info.settings_file);
        match fs::read(self.settings_file()) {
            // Gone, but there are other files to keep.
            Err(e) if e.kind() == std::io::ErrorKind::NotFound => {}
            Err(e) => return Err(e),
            // Never put a damaged file in place of a good one.
            Ok(data) if self.good_settings(&self.data).is_none() && self.good_settings(to).is_some() => {
                let free = (1..=SIDE_FILES).map(|n| side_name(&file, "unreadable", n)).find(|p| !p.exists());
                fsx::write_replace(&free.ok_or(std::io::ErrorKind::AlreadyExists)?, &data)?;
            }
            Ok(data) => {
                if fs::read(&file).is_ok_and(|old| old != data) {
                    settings::set_aside(&file, "previous")?;
                }
                fsx::write_replace(&file, &data)?;
            }
        }
        self.copy_extras(&self.data, to, false, true)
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
            for work in update::work_folders(self.info, &self.data) {
                fsx::remove_work_folder(&work);
            }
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

/// Kept by [`settings::set_aside`] when a copy started where files were already.
fn is_side_file(p: &Path) -> bool {
    p.file_stem().is_some_and(|n| n.to_string_lossy().contains(" (previous"))
}

/// Whether a program was deleted or moved. On a drive that isn't there now, nobody knows.
fn is_gone(exe: &Path) -> bool {
    matches!(exe.try_exists(), Ok(false)) && exe.ancestors().last().is_some_and(Path::is_dir)
}

fn age(changed: Option<std::time::SystemTime>) -> String {
    match changed.and_then(|t| t.elapsed().ok()).map_or(0, |d| d.as_secs() / 86_400) {
        0 => "Saved in the last 24 hours".into(),
        1 => "Saved 1 day ago".into(),
        n => format!("Saved {n} days ago"),
    }
}

/// Copies one file as a whole: the new one is complete before it takes its place. A missing or empty source is left
/// alone (a file of only zeros, which a power cut can leave, is empty too); anything else that goes wrong is an error,
/// because the original may be deleted next.
/// `leave_newer`: a target with a later time stays. `both`: a target with something else in it is kept under another
/// name, so neither is lost.
fn copy_file(from: &Path, to: &Path, leave_newer: bool, both: bool) -> std::io::Result<()> {
    let info = match fs::metadata(from) {
        Err(e) if e.kind() == std::io::ErrorKind::NotFound => return Ok(()),
        r => r?,
    };
    if fsx::is_empty(from)? {
        return Ok(());
    }
    if let Ok(old) = fs::metadata(to)
        && !fsx::is_empty(to).unwrap_or(false)
    {
        // Windows keeps the time of a copied file, so the same time and size is the same file.
        let (new_time, old_time) = (info.modified()?, old.modified()?);
        if old_time == new_time && old.len() == info.len() {
            return Ok(());
        }
        if leave_newer && old_time > new_time {
            return Ok(());
        }
        if old.len() == info.len() && fs::read(to)? == fs::read(from)? {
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
        // Not before the new one is complete. Here it differs, or is empty.
        if both && !fsx::is_empty(to).unwrap_or(true) {
            settings::set_aside(to, "previous")?;
        }
        fsx::make_writable(to)?;
        fsx::retry(5, || fs::rename(&part, to))
    });
    if done.is_err() {
        _ = fsx::delete_file(&part);
    }
    done
}

fn can_write(test: &Path) -> bool {
    let ok = fs::write(test, b"x").is_ok();
    _ = fsx::delete_file(test);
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
        fs::create_dir_all(data.join("Appkit-Test update").join("x")).unwrap();
        let own = [
            data.join("settings.ini"),
            data.join("settings (unreadable 2).ini"),
            data.join("cache.bin"),
            data.join("profiles\\a.json"),
            data.join("Appkit-Test update\\x\\new.exe"),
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

    /// Tests that show a dialog or use the usual places of a copy run one after the other.
    static DIALOGS: std::sync::Mutex<()> = std::sync::Mutex::new(());

    fn dialog() -> Option<HWND> {
        let (class, title) = (sys::Wide::new("TDialog"), sys::Wide::new(INFO.name));
        // SAFETY: the texts outlive the call.
        unsafe { windows::Win32::UI::WindowsAndMessaging::FindWindowW(class.p(), title.p()) }.ok()
    }

    /// Presses these buttons, one per dialog, as a user would.
    fn answer(ids: &[i32]) -> std::thread::JoinHandle<()> {
        use windows::Win32::UI::WindowsAndMessaging::WM_COMMAND;
        let ids = ids.to_vec();
        std::thread::spawn(move || {
            let mut last = None;
            for (n, id) in ids.iter().enumerate() {
                let mut tries = 0..200;
                let w = loop {
                    assert!(tries.next().is_some(), "dialog {n} didn't come");
                    std::thread::sleep(std::time::Duration::from_millis(50));
                    match dialog() {
                        Some(w) if Some(w) != last => break w,
                        _ => {}
                    }
                };
                std::thread::sleep(std::time::Duration::from_millis(200));
                sys::post(w, WM_COMMAND, *id as usize, 0);
                last = Some(w);
            }
        })
    }
    fn set_time(p: &Path, hours: i64) {
        let by = std::time::Duration::from_secs(hours.unsigned_abs() * 3600);
        let now = std::time::SystemTime::now();
        let t = if hours < 0 { now - by } else { now + by };
        fs::File::options().write(true).open(p).unwrap().set_modified(t).unwrap();
    }

    #[test]
    fn questions_a_quiet_first_start_left_out_come_later() {
        let _one = DIALOGS.lock();
        let d = test_dir("first");
        let mut h = home(&d);
        let note = h.data.join(OWNER_NOTE);
        assert!(h.prepare(true) && fsx::holds_text(&note, FIRST_RUN));
        h.store().save("a = 1").unwrap();
        let fresh = 101 + h.saved_places().len() as i32;
        let user = answer(&[fresh, 102]);
        assert!(h.prepare(false));
        user.join().unwrap();
        assert!(!fsx::holds_text(&note, FIRST_RUN) && fsx::holds_text(&note, OWNER_MARK));
        assert_eq!(fs::read_to_string(h.settings_file()).unwrap(), "a = 1");
        // Answered: nothing is asked any more, this would hang.
        assert!(h.prepare(false));
        fsx::remove_work_folder(&d);
    }

    #[test]
    fn a_wrong_folder_brings_the_first_question_back() {
        let _one = DIALOGS.lock();
        let d = test_dir("wrong");
        let mut h = home(&d);
        let copy = d.join("X").join(INFO.copy_folder());
        fs::create_dir_all(d.join("empty")).unwrap();
        fs::create_dir_all(copy.join("Apps")).unwrap();
        for (n, t) in [("settings.ini", "a = 1"), ("Apps\\g.txt", "1"), ("Apps\\g (previous).txt", "old")] {
            fs::write(copy.join(n), t).unwrap();
        }
        let browse = 100 + h.saved_places().len() as i32;
        // SAFETY: only read by the folder question, which the lock above keeps to this test.
        let pick = |p: &Path| unsafe { std::env::set_var("APPKIT_TEST_PICK", p) };
        pick(&d.join("empty"));
        let user = answer(&[browse, OK]);
        assert_eq!(h.ask_restore_once(), None);
        user.join().unwrap();
        // The folder of the copy itself is fine too, for both questions.
        pick(&copy);
        assert_eq!(h.pick_copy_folder(None, "").as_ref(), Some(&copy));
        let user = answer(&[browse]);
        assert_eq!(h.ask_restore_once(), Some(true));
        user.join().unwrap();
        // SAFETY: as above.
        unsafe { std::env::remove_var("APPKIT_TEST_PICK") };
        assert_eq!(h.copy.as_ref(), Some(&copy));
        assert_eq!(fs::read_to_string(h.settings_file()).unwrap(), "a = 1");
        assert!(h.data.join("Apps\\g.txt").is_file());
        assert!(!h.data.join("Apps\\g (previous).txt").exists(), "what was there before the copy isn't restored");
        fsx::remove_work_folder(&d);
    }

    #[test]
    fn newer_saved_settings_come_first() {
        let _one = DIALOGS.lock();
        let d = test_dir("places");
        let h = home(&d);
        let own = [sys::appdata(), sys::documents()].map(|b| b.unwrap().join(INFO.copy_folder()));
        let other = d.join("Old Test").join("Data");
        for (dir, hours) in [(&own[0], -80), (&own[1], -30), (&other, 0)] {
            fs::create_dir_all(dir).unwrap();
            fs::write(dir.join("settings.ini"), "a = 1").unwrap();
            set_time(&dir.join("settings.ini"), hours);
        }
        assert_eq!(h.saved_places(), [own[1].clone(), own[0].clone(), other]);
        assert_eq!(age(h.changed_at(&own[1])), "Saved 1 day ago");
        assert_eq!(age(h.changed_at(&own[0])), "Saved 3 days ago");
        for o in &own {
            fs::remove_file(o.join("settings.ini")).unwrap();
            fs::remove_dir(o).unwrap();
        }
        fsx::remove_work_folder(&d);
    }

    #[test]
    fn lost_settings_are_told() {
        let _one = DIALOGS.lock();
        let d = test_dir("lost");
        let mut h = home(&d);
        // No copy: said once, then defaults.
        fs::write(h.settings_file(), "\0\0").unwrap();
        let user = answer(&[CANCEL]);
        assert!(h.load_settings(&mut h.store(), false).is_none());
        user.join().unwrap();
        assert!(h.load_settings(&mut h.store(), true).is_none());
        // The drive of the copy comes back while the question is open.
        let (away, c) = (d.join("away"), d.join(INFO.copy_folder()));
        fs::create_dir_all(away.join("Apps")).unwrap();
        fs::write(away.join("settings.ini"), "a = 1").unwrap();
        fs::write(away.join("Apps\\g.txt"), "1").unwrap();
        h.copy = Some(c.clone());
        let user = std::thread::spawn({
            let c = c.clone();
            move || {
                while dialog().is_none() {
                    std::thread::sleep(std::time::Duration::from_millis(20));
                }
                fs::rename(away, c).unwrap();
                answer(&[100, OK]).join().unwrap();
            }
        });
        let got = h.load_settings(&mut h.store(), false);
        user.join().unwrap();
        assert_eq!(got.as_deref(), Some("a = 1"));
        assert!(h.data.join("Apps\\g.txt").is_file(), "its other files come back too");
        assert!(!c.join("settings (previous).ini").exists());
        fsx::remove_work_folder(&d);
    }

    #[test]
    fn a_preview_leaves_the_data_of_the_normal_version_alone() {
        use std::sync::atomic::{AtomicU32, Ordering};
        static PREVIEW: AppInfo = AppInfo { version: "1.0.0-rust.1", import_from: &[], ..INFO };
        static REVERTED: AtomicU32 = AtomicU32::new(0);
        let _one = DIALOGS.lock();
        let revert = |_: &Home| {
            REVERTED.fetch_add(1, Ordering::Relaxed);
            Ok(())
        };
        let d = test_dir("normal");
        let mut h = Home { info: &PREVIEW, hooks: Hooks { revert, ..HOOKS }, ..home(&d) };
        fs::write(h.settings_file(), "a = 1").unwrap();
        fs::write(h.data.join("cache.bin"), "theirs").unwrap();
        assert!(!h.prepare(true));
        let user = answer(&[101, OK]);
        assert!(h.remove(None, true));
        user.join().unwrap();
        assert_eq!(REVERTED.load(Ordering::Relaxed), 0);
        assert_eq!(fs::read_dir(&h.data).unwrap().count(), 2, "nothing of theirs is deleted");
        // A folder of its own is marked before anything else is in it.
        fs::remove_dir_all(&h.data).unwrap();
        assert!(h.prepare(true));
        h.store().save("a = 1").unwrap();
        assert!(h.prepare(true));
        fsx::remove_work_folder(&d);
    }

    #[test]
    fn a_damaged_owner_note_is_written_again() {
        let d = test_dir("note");
        let mut h = home(&d);
        fs::write(h.settings_file(), "a = 1").unwrap();
        fs::write(h.data.join(OWNER_NOTE), [0; 40]).unwrap();
        assert!(h.prepare(true) && fsx::holds_text(&h.data.join(OWNER_NOTE), &h.owner_note()));
        assert!(!fsx::holds_text(&h.data.join(OWNER_NOTE), FIRST_RUN));
        // Without the note and settings: ours as long as nothing else is there.
        fs::remove_file(h.data.join(OWNER_NOTE)).unwrap();
        fs::write(h.settings_file(), "\0\0").unwrap();
        fs::write(h.data.join("desktop.ini"), "[ViewState]").unwrap();
        fs::write(h.data.join("settings (previous).ini"), "a = 1").unwrap();
        fs::write(h.data.join("someone's.txt"), "1").unwrap();
        assert!(!h.prepare(true));
        fs::remove_file(h.data.join("someone's.txt")).unwrap();
        assert!(h.prepare(true));
        // The note about the copy is a sign too.
        h.write_copy_note(Some(d.join(INFO.copy_folder())));
        fs::write(h.data.join(OWNER_NOTE), "").unwrap();
        fs::write(h.settings_file(), "").unwrap();
        assert!(h.prepare(true));
        // Another app of the family.
        fs::write(h.data.join(OWNER_NOTE), format!("Settings and data of Other. {OWNER_MARK}")).unwrap();
        h.write_copy_note(None);
        fs::write(h.settings_file(), "a = 1").unwrap();
        assert!(!h.prepare(true));
        fsx::remove_work_folder(&d);
    }

    #[test]
    fn files_the_copy_missed_are_copied_later() {
        let d = test_dir("missed");
        let mut h = home(&d);
        let c = d.join(INFO.copy_folder());
        h.copy = Some(c.clone());
        fs::create_dir_all(h.data.join("Apps")).unwrap();
        let (here, there) = (h.data.join("Apps\\g.txt"), c.join("Apps\\g.txt"));
        fs::write(&here, "1").unwrap();
        fs::write(&c, "in the way").unwrap();
        assert!(!h.extra_changed("Apps\\g.txt"));
        fs::remove_file(&c).unwrap();
        fs::create_dir(&c).unwrap();
        h.update_copied_extras();
        assert_eq!(fs::read_to_string(&there).unwrap(), "1");
        // One the copy has in another version: both stay. A newer one there wins until the app writes the file again.
        fs::write(&here, "22").unwrap();
        set_time(&here, 1);
        h.update_copied_extras();
        assert_eq!(fs::read_to_string(&there).unwrap(), "22");
        assert_eq!(fs::read_to_string(c.join("Apps\\g (previous).txt")).unwrap(), "1");
        fs::write(&here, "333").unwrap();
        set_time(&here, -1);
        h.update_copied_extras();
        assert_eq!(fs::read_to_string(&there).unwrap(), "22");
        assert!(h.extra_changed("Apps\\g.txt"));
        assert_eq!(fs::read_to_string(&there).unwrap(), "333");
        // One bad file doesn't stop the others.
        for n in ["a", "b", "z"] {
            fs::write(h.data.join(format!("Apps\\{n}.txt")), n).unwrap();
        }
        fs::create_dir_all(c.join("Apps\\b.txt.tmp")).unwrap();
        assert!(h.copy_extras(&h.data, &c, true, true).is_err());
        assert!(c.join("Apps\\a.txt").is_file() && c.join("Apps\\z.txt").is_file());
        fsx::remove_work_folder(&d);
    }

    #[test]
    fn a_program_on_a_missing_drive_is_not_gone() {
        let d = test_dir("gone");
        fs::write(d.join("a.exe"), "").unwrap();
        assert!(!is_gone(&d.join("a.exe")) && is_gone(&d.join("b.exe")) && is_gone(&d.join("no\\b.exe")));
        assert!(!is_gone(Path::new("Q:\\App\\App.exe")));
        fsx::remove_work_folder(&d);
    }

    #[test]
    fn no_copy_turns_the_copy_off_and_esc_does_not() {
        let _one = DIALOGS.lock();
        let d = test_dir("copy-off");
        let mut h = home(&d);
        fs::write(h.settings_file(), "a = 1").unwrap();
        let c = d.join(INFO.copy_folder());
        h.write_copy_note(Some(c.clone()));
        let mut store = h.store();
        store.load();
        for (id, on) in [(CANCEL, true), (102, false)] {
            let user = answer(&[id]);
            h.change_copy(None, &mut store);
            let text = format!("on = {on}");
            store.save(&text).unwrap();
            assert_eq!(fs::read_to_string(c.join(INFO.settings_file)).unwrap() == text, on);
            user.join().unwrap();
            assert_eq!((h.copy.is_some(), h.data.join(COPY_NOTE).exists()), (on, on));
        }
        assert!(h.is_inside(&h.dir) && h.is_inside(&h.data) && !h.is_inside(&d) && !h.is_inside(&c));
        assert!(!h.is_inside(&d.join("app two")), "a folder whose name only starts the same");
        fsx::remove_work_folder(&d);
    }

    #[test]
    fn a_file_of_zeros_counts_as_empty() {
        let d = test_dir("zeros");
        let (a, b) = (d.join("a.txt"), d.join("b.txt"));
        let time = std::time::SystemTime::now();
        let write = |p: &Path, text: &[u8], add: u64| {
            fs::write(p, text).unwrap();
            let f = fs::File::options().write(true).open(p).unwrap();
            f.set_modified(time + std::time::Duration::from_secs(add)).unwrap();
        };
        for both in [false, true] {
            // The good file wins, also over an older one that looks the same from outside or a newer one.
            for later in [0, 9] {
                write(&a, b"good", 0);
                write(&b, &[0; 4], later);
                copy_file(&a, &b, !both, both).unwrap();
                assert_eq!(fs::read(&b).unwrap(), b"good");
            }
            // And is never replaced by zeros.
            write(&a, &[0; 4], 20);
            copy_file(&a, &b, !both, both).unwrap();
            assert_eq!(fs::read(&b).unwrap(), b"good");
        }
        assert!(!d.join("b (previous).txt").exists());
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
    fn files_of_another_program_in_data_stay() {
        let d = test_dir("shared-data");
        let mut h = home(&d);
        fs::write(h.settings_file(), "a = 1").unwrap();
        assert!(h.prepare(true));
        let theirs = [COPY_NOTE, RUN_NOTE, crash::FILE, update::FILE];
        for n in theirs {
            fs::write(h.data.join(n), "[Theirs]\r\nLastCheck = 1\r\n").unwrap();
        }
        assert!(!h.write_copy_note(Some(d.join(INFO.copy_folder()))) && h.write_copy_note(None));
        assert!(h.own_files(true).iter().all(|p| !theirs.iter().any(|n| p.ends_with(n))));
        for n in theirs {
            assert!(fs::read_to_string(h.data.join(n)).unwrap().starts_with("[Theirs]"), "{n}");
            fs::remove_file(h.data.join(n)).unwrap();
        }
        // Ours with these names go.
        assert!(h.write_copy_note(Some(d.join(INFO.copy_folder()))));
        fs::write(h.data.join(crash::FILE), format!("x\r\n{}y\r\n", crash::MARK)).unwrap();
        fs::write(h.data.join(update::FILE), "AutoCheck=1\r\nLastCheck=5\r\n").unwrap();
        fs::write(h.data.join("backup.txt.tmp"), [0; 5]).unwrap();
        let own = h.own_files(true);
        for n in [OWNER_NOTE, COPY_NOTE, "backup.txt.tmp", crash::FILE, update::FILE] {
            assert!(own.contains(&h.data.join(n)), "{n}");
        }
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
        // Without a settings file the others are still kept.
        fs::remove_file(h.settings_file()).unwrap();
        h.keep_settings(&d.join("to")).unwrap();
        assert_eq!(fs::read(d.join("to\\Apps\\h.txt")).unwrap(), b"2");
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
