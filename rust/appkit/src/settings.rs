//! Keeps the settings file safe: it is replaced only by a complete new one, a file that can't be read is kept
//! under another name, and the optional copy outside the app folder never gets worse than it was.

use std::fs;
use std::io;
use std::path::{Path, PathBuf};
use std::time::{Duration, SystemTime};

use crate::fsx::{self, ReadError};

/// Larger files are not ours.
const MAX: usize = 4 << 20;

pub enum Loaded {
    /// No file yet: use defaults.
    Missing,
    /// Empty, cut off or not ours. It is kept under another name when settings are saved again.
    Damaged,
    /// There, but Windows wouldn't let us read it.
    Unreadable,
    Text(String),
}

/// Reads and writes one settings file.
pub struct Store {
    file: PathBuf,
    copy: Option<PathBuf>,
    valid: fn(&str) -> bool,
    last: String,
    /// The last look for changes found a file that can't be used.
    seen_trouble: bool,
    copy_failed: bool,
}

impl Store {
    /// `copy`: folder that holds a copy, or None. `valid`: whether a text can be this app's settings; blank texts
    /// never are.
    pub fn new(file: PathBuf, copy: Option<PathBuf>, valid: fn(&str) -> bool) -> Store {
        Store { file, copy, valid, last: String::new(), copy_failed: false, seen_trouble: false }
    }

    pub fn file(&self) -> &Path {
        &self.file
    }

    fn read(&self, path: &Path) -> Loaded {
        match fsx::read_limited(path, MAX) {
            Err(ReadError::Missing) => Loaded::Missing,
            Err(ReadError::TooLarge) => Loaded::Damaged,
            Err(ReadError::Io(_)) => Loaded::Unreadable,
            Ok(b) => {
                let t = fsx::decode_text(&b);
                // A power cut can leave a file of only zeros.
                if is_blank(&t) || !(self.valid)(&t) { Loaded::Damaged } else { Loaded::Text(t) }
            }
        }
    }

    /// Waits up to a second for another program that holds the file.
    pub fn load(&mut self) -> Loaded {
        let mut l = self.read(&self.file);
        for _ in 0..10 {
            if !matches!(l, Loaded::Unreadable) {
                break;
            }
            std::thread::sleep(Duration::from_millis(100));
            l = self.read(&self.file);
        }
        self.seen_trouble = false;
        if let Loaded::Text(t) = &l {
            let before = std::mem::replace(&mut self.last, t.clone());
            _ = self.update_copy(false, &before);
        }
        l
    }

    /// The text of the file when it changed since the last load or save, for example in Notepad.
    pub fn changed(&mut self) -> Option<Loaded> {
        let l = self.read(&self.file);
        self.seen_trouble = matches!(l, Loaded::Unreadable | Loaded::Damaged);
        match l {
            Loaded::Text(t) if t != self.last => {
                let before = std::mem::replace(&mut self.last, t.clone());
                _ = self.update_copy(false, &before);
                Some(Loaded::Text(t))
            }
            // The same, or an editor that is still writing.
            _ => None,
        }
    }

    /// Whether the file is there but can't be used: another program holds it, or it isn't a settings file (any more).
    /// The settings in use stay. An editor can cause this for a moment, so tell the user only when it lasts.
    /// Also true when that was so in the last [`Store::changed`] and is over now: ask that one again a moment later.
    pub fn trouble(&self) -> bool {
        self.seen_trouble || matches!(self.read(&self.file), Loaded::Unreadable | Loaded::Damaged)
    }

    pub fn save(&mut self, text: &str) -> io::Result<()> {
        if is_blank(text) || !(self.valid)(text) {
            return Err(io::Error::from(io::ErrorKind::InvalidData));
        }
        // What stands there now may be newer than the last look, for example from Notepad.
        self.replace(&self.file, text)?;
        let before = std::mem::replace(&mut self.last, text.into());
        self.seen_trouble = false;
        // The settings are saved; `copy_failed` tells about the copy.
        _ = self.update_copy(true, &before);
        Ok(())
    }

    /// Writes `text`. A file that is there and holds something else than `last` stays under another name.
    fn replace(&self, file: &Path, text: &str) -> io::Result<()> {
        let what = match self.read(file) {
            Loaded::Unreadable => return Err(io::Error::from(io::ErrorKind::PermissionDenied)),
            Loaded::Text(t) if t != self.last && t != text => "previous",
            Loaded::Damaged if !fsx::is_empty(file)? => "unreadable",
            _ => return fsx::write_replace(file, text.as_bytes()),
        };
        write_beside(file, what, text.as_bytes())
    }

    /// Goes on with a text that isn't in the file, for example the one of the copy.
    pub(crate) fn adopt(&mut self, text: &str) {
        self.last = text.into();
    }

    /// The last try to update the copy failed, for example because its drive is gone. Worth telling the user.
    pub fn copy_failed(&self) -> bool {
        self.copy_failed
    }

    fn copy_file(&self) -> Option<PathBuf> {
        Some(self.copy.as_ref()?.join(self.file.file_name()?))
    }

    /// Settings in the copy, when it holds good ones.
    pub fn from_copy(&self) -> Option<String> {
        match self.read(&self.copy_file()?) {
            Loaded::Text(t) => Some(t),
            _ => None,
        }
    }

    /// Brings the copy up to date. At a load (`saved` false) a newer copy with other settings is left alone. `before`:
    /// the settings until now. A copy with other ones missed some changes, or the settings here started over while it
    /// couldn't be reached: it stays under another name.
    fn update_copy(&mut self, saved: bool, before: &str) -> io::Result<()> {
        self.copy_failed = false;
        let (Some(dir), Some(to)) = (&self.copy, self.copy_file()) else {
            return Ok(());
        };
        let there = self.read(&to);
        if let Loaded::Text(t) = &there
            && (*t == self.last || (!saved && newer(&to, &self.file)))
        {
            return Ok(());
        }
        let new = self.last.as_bytes();
        let made = fs::create_dir_all(dir).and_then(|()| match there {
            Loaded::Unreadable => Err(io::ErrorKind::PermissionDenied.into()),
            Loaded::Text(t) if t != before => write_beside(&to, "previous", new),
            Loaded::Damaged if !fsx::is_empty(&to)? => write_beside(&to, "unreadable", new),
            _ => fsx::write_replace(&to, new),
        });
        self.copy_failed = made.is_err();
        made
    }

    /// Changes where the copy is kept. Settings someone already has there are kept as "settings (previous)". When the
    /// copy can't be written there, everything stays as it was.
    pub fn set_copy(&mut self, dir: Option<PathBuf>) -> io::Result<()> {
        let was = std::mem::replace(&mut self.copy, dir);
        // Without settings here there is nothing to copy yet, and what is there must stay.
        let done = if self.last.is_empty() { Ok(()) } else { self.update_copy(true, "") };
        if done.is_err() {
            self.copy = was;
            self.copy_failed = false;
        }
        done
    }
    /// The settings are in this place already: only the next changes go there.
    pub(crate) fn copy_moved(&mut self, dir: Option<PathBuf>) {
        if self.copy != dir {
            self.copy = dir;
            self.copy_failed = false;
        }
    }
}

fn is_blank(t: &str) -> bool {
    t.chars().all(|c| c.is_whitespace() || c == '\0' || c == '\u{FEFF}')
}

fn newer(a: &Path, b: &Path) -> bool {
    let time = |p| fs::metadata(p).and_then(|m| m.modified()).unwrap_or(SystemTime::UNIX_EPOCH);
    time(a).duration_since(time(b)).is_ok_and(|d| d > Duration::from_secs(2))
}

/// `settings (what).ini`, or with a number when that is taken.
pub fn side_name(file: &Path, what: &str, n: u32) -> PathBuf {
    let stem = file.file_stem().unwrap_or_default().to_string_lossy();
    let ext = file.extension().map(|e| format!(".{}", e.to_string_lossy())).unwrap_or_default();
    let n = if n < 2 { String::new() } else { format!(" {n}") };
    file.with_file_name(format!("{stem} ({what}{n}){ext}"))
}

/// How many numbered files of one kind are kept. Then the oldest one goes.
pub const SIDE_FILES: u32 = 20;

/// Moves a file out of the way, to [`side_name`], so nothing the user wrote is lost.
pub fn set_aside(file: &Path, what: &str) -> io::Result<()> {
    aside(file, what).map(|_| ())
}

/// Writes a file and keeps the one that was there under another name. When that fails, it is back in its place.
pub(crate) fn write_beside(file: &Path, what: &str, data: &[u8]) -> io::Result<()> {
    let kept = aside(file, what)?;
    fsx::write_replace(file, data).inspect_err(|_| {
        if let Some(k) = kept {
            _ = fsx::retry(5, || fs::rename(&k, file));
        }
    })
}

/// Answers the new name.
fn aside(file: &Path, what: &str) -> io::Result<Option<PathBuf>> {
    if fs::symlink_metadata(file).is_err() {
        return Ok(None);
    }
    let all: Vec<PathBuf> = (1..=SIDE_FILES).map(|n| side_name(file, what, n)).collect();
    let time = |p: &&PathBuf| fs::metadata(p).and_then(|m| m.modified()).unwrap_or(SystemTime::now());
    let free = all.iter().find(|p| fs::symlink_metadata(p).is_err());
    let to = free.or_else(|| all.iter().min_by_key(time)).ok_or(io::ErrorKind::NotFound)?;
    fsx::make_writable(to)?;
    fsx::retry(5, || fs::rename(file, to))?;
    Ok(Some(to.clone()))
}

// ---- "name = value" files ----

/// Splits a line of a settings file. None for blank lines, comments (; or #), [sections] and lines without "=".
pub fn split_line(line: &str) -> Option<(&str, &str)> {
    let l = line.trim();
    if l.is_empty() || l.starts_with([';', '#', '[']) {
        return None;
    }
    let (k, v) = l.split_once('=')?;
    Some((k.trim(), v.trim()))
}

/// Rewrites the line `mine` picks by its name and leaves every other line as it is, comments and mistakes included.
/// Of several such lines the last one counts when the file is read, so that one is changed and the others go.
pub fn set_line(text: &str, mine: impl Fn(&str) -> bool, name: &str, value: &str) -> String {
    let is_mine = |l: &str| split_line(l).is_some_and(|(k, _)| mine(k));
    let last = text.split_inclusive('\n').enumerate().filter(|(_, l)| is_mine(l)).map(|(i, _)| i).last();
    let mut out = String::with_capacity(text.len() + 64);
    for (i, l) in text.split_inclusive('\n').enumerate() {
        if Some(i) == last {
            out += &format!("{name} = {value}\r\n");
        } else if !is_mine(l) {
            out += l;
        }
    }
    if last.is_none() {
        if !out.is_empty() && !out.ends_with('\n') {
            out += "\r\n";
        }
        out += &format!("{name} = {value}\r\n");
    }
    out
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::fsx::{test_dir, test_rng};

    fn any(_: &str) -> bool {
        true
    }
    fn text(l: Loaded) -> Option<String> {
        if let Loaded::Text(t) = l { Some(t) } else { None }
    }

    #[test]
    fn a_blank_file_never_reaches_the_copy() {
        let d = test_dir("blank");
        let (f, c) = (d.join("settings.ini"), d.join("App Settings"));
        let mut s = Store::new(f.clone(), Some(c.clone()), any);
        s.save("a = 1\r\n").unwrap();
        assert_eq!(fs::read_to_string(c.join("settings.ini")).unwrap(), "a = 1\r\n");
        for bad in [&b""[..], b"\0\0\0\0", b" \r\n", b"\xEF\xBB\xBF"] {
            fs::write(&f, bad).unwrap();
            assert!(matches!(s.load(), Loaded::Damaged));
            assert_eq!(s.from_copy().as_deref(), Some("a = 1\r\n"));
        }
        assert!(s.save("").is_err());
        assert!(s.save("\r\n").is_err());
        fsx::remove_work_folder(&d);
    }

    #[test]
    fn a_file_that_became_unusable_is_never_lost() {
        let d = test_dir("unusable");
        let f = d.join("settings.json");
        let mut s = Store::new(f.clone(), None, |t| crate::json::Json::parse(t).is_ok());
        s.save("{}").unwrap();
        // Too large, not settings, held by another program.
        fs::write(&f, "x".repeat(MAX + 1)).unwrap();
        assert!(s.changed().is_none() && s.trouble());
        s.save("{\"a\": 1}").unwrap();
        assert_eq!(fs::metadata(d.join("settings (unreadable).json")).unwrap().len(), MAX as u64 + 1);
        assert!(!s.trouble());
        use std::os::windows::fs::OpenOptionsExt;
        let held = fs::OpenOptions::new().read(true).share_mode(0).open(&f).unwrap();
        assert!(s.trouble() && s.save("{}").is_err());
        // Held while the app starts: it doesn't know these settings, so it may not replace them either.
        let mut late = Store::new(f.clone(), None, |t| crate::json::Json::parse(t).is_ok());
        assert!(matches!(late.load(), Loaded::Unreadable));
        drop(held);
        assert_eq!(fs::read_to_string(&f).unwrap(), "{\"a\": 1}");
        late.save("{}").unwrap();
        assert_eq!(fs::read_to_string(d.join("settings (previous).json")).unwrap(), "{\"a\": 1}");
        fsx::remove_work_folder(&d);
    }

    #[test]
    fn a_damaged_file_is_kept_when_settings_are_saved_again() {
        let d = test_dir("damaged");
        let f = d.join("settings.json");
        let mut s = Store::new(f.clone(), None, |t| crate::json::Json::parse(t).is_ok());
        for (n, name) in [(1, "settings (unreadable).json"), (2, "settings (unreadable 2).json")] {
            let bad = format!("{{\"cut\": {n}");
            fs::write(&f, &bad).unwrap();
            assert!(matches!(s.load(), Loaded::Damaged));
            s.save("{}").unwrap();
            assert_eq!(fs::read_to_string(d.join(name)).unwrap(), bad);
            assert_eq!(text(s.load()).as_deref(), Some("{}"));
        }
        fsx::remove_work_folder(&d);
    }

    #[test]
    fn a_copy_that_was_away_keeps_its_settings() {
        let d = test_dir("away");
        let (f, c, away) = (d.join("settings.ini"), d.join("App Settings"), d.join("away"));
        let mut s = Store::new(f.clone(), Some(c.clone()), any);
        for t in ["a = 1\n", "a = 2\n", "a = 3\n"] {
            s.save(t).unwrap();
        }
        assert_eq!(fs::read_dir(&c).unwrap().count(), 1, "nothing is kept while the copy is up to date");
        for restart in [false, true] {
            let good = fs::read_to_string(&f).unwrap();
            fs::rename(&c, &away).unwrap();
            fs::write(&c, "no drive").unwrap();
            fs::remove_file(&f).unwrap();
            let mut s = Store::new(f.clone(), Some(c.clone()), any);
            assert!(matches!(s.load(), Loaded::Missing) && s.from_copy().is_none());
            s.save(&format!("defaults {restart}")).unwrap();
            assert!(s.copy_failed());
            fs::remove_file(&c).unwrap();
            fs::rename(&away, &c).unwrap();
            let past = SystemTime::now() - Duration::from_secs(60);
            fs::File::options().write(true).open(c.join("settings.ini")).unwrap().set_modified(past).unwrap();
            if restart {
                s = Store::new(f.clone(), Some(c.clone()), any);
                s.load();
            } else {
                s.save("more").unwrap();
            }
            let n = if restart { "settings (previous 2).ini" } else { "settings (previous).ini" };
            assert_eq!(fs::read_to_string(c.join(n)).unwrap(), good);
            assert_eq!(fs::read(c.join("settings.ini")).unwrap(), fs::read(&f).unwrap());
        }
        fsx::remove_work_folder(&d);
    }

    #[test]
    fn a_new_copy_place_never_loses_what_is_there() {
        let d = test_dir("new-place");
        let (f, c) = (d.join("settings.ini"), d.join("App Settings"));
        fs::create_dir(&c).unwrap();
        // From a newer version of the app, for example.
        fs::write(c.join("settings.ini"), "v9").unwrap();
        let mut s = Store::new(f.clone(), None, |t| !t.contains("v9"));
        s.save("a = 1").unwrap();
        s.set_copy(Some(c.clone())).unwrap();
        assert_eq!(fs::read_to_string(c.join("settings (unreadable).ini")).unwrap(), "v9");
        // Settings that can't be read right now: the copy stays as it is.
        fs::write(&f, "\0\0").unwrap();
        let mut s = Store::new(f.clone(), None, any);
        assert!(matches!(s.load(), Loaded::Damaged));
        s.set_copy(Some(c.clone())).unwrap();
        assert_eq!(fs::read_to_string(c.join("settings.ini")).unwrap(), "a = 1");
        // A new file that can't be written brings the old one back.
        fs::create_dir(c.join("settings.ini.tmp")).unwrap();
        assert!(write_beside(&c.join("settings.ini"), "previous", b"b").is_err());
        assert_eq!(fs::read_to_string(c.join("settings.ini")).unwrap(), "a = 1");
        fsx::remove_work_folder(&d);
    }

    #[test]
    fn a_newer_copy_is_not_replaced_by_loading_an_old_file() {
        let d = test_dir("older");
        let (f, c) = (d.join("settings.ini"), d.join("App Settings"));
        fs::create_dir(&c).unwrap();
        fs::write(&f, "old = 1\n").unwrap();
        let past = SystemTime::now() - Duration::from_secs(3600);
        fs::File::options().write(true).open(&f).unwrap().set_modified(past).unwrap();
        fs::write(c.join("settings.ini"), "new = 1\n").unwrap();
        let mut s = Store::new(f, Some(c), any);
        assert!(text(s.load()).is_some());
        assert_eq!(s.from_copy().as_deref(), Some("new = 1\n"));
        s.save("newest = 1\n").unwrap();
        assert_eq!(s.from_copy().as_deref(), Some("newest = 1\n"));
        fsx::remove_work_folder(&d);
    }

    #[test]
    fn a_new_copy_folder_keeps_what_was_there() {
        let d = test_dir("previous");
        let c = d.join("App Settings");
        fs::create_dir(&c).unwrap();
        fs::write(c.join("settings.ini"), "theirs = 1\n").unwrap();
        let mut s = Store::new(d.join("settings.ini"), None, any);
        s.save("mine = 1\n").unwrap();
        s.set_copy(Some(c.clone())).unwrap();
        assert_eq!(fs::read_to_string(c.join("settings (previous).ini")).unwrap(), "theirs = 1\n");
        assert_eq!(s.from_copy().as_deref(), Some("mine = 1\n"));
        // A place where no folder can be made: said at once, and the old copy goes on.
        fs::write(d.join("file"), "x").unwrap();
        assert!(s.set_copy(Some(d.join("file").join("App Settings"))).is_err());
        assert!(!s.copy_failed());
        assert_eq!(s.from_copy().as_deref(), Some("mine = 1\n"));
        fsx::remove_work_folder(&d);
    }

    #[test]
    fn a_change_not_seen_yet_is_kept_when_the_app_saves() {
        let d = test_dir("unseen");
        let f = d.join("settings.ini");
        let mut s = Store::new(f.clone(), None, any);
        s.save("a = 1\n").unwrap();
        s.save("a = 2\n").unwrap();
        assert!(!d.join("settings (previous).ini").exists());
        // Also when all numbers are taken: then the oldest goes.
        for n in 0..SIDE_FILES + 2 {
            fs::write(&f, format!("from outside = {n}\n")).unwrap();
            s.save("a = 3\n").unwrap();
            std::thread::sleep(Duration::from_millis(20));
        }
        let mut kept: Vec<_> =
            (1..=SIDE_FILES).map(|n| fs::read_to_string(side_name(&f, "previous", n)).unwrap()).collect();
        kept.sort_by_key(|t| t.trim_start_matches("from outside = ").trim().parse::<u32>().unwrap());
        assert_eq!((kept[0].trim(), kept[19].trim()), ("from outside = 2", "from outside = 21"));
        assert_eq!(fs::read_to_string(&f).unwrap(), "a = 3\n");
        fsx::remove_work_folder(&d);
    }

    #[test]
    fn changes_from_outside_are_seen_once() {
        let d = test_dir("outside");
        let f = d.join("settings.ini");
        let mut s = Store::new(f.clone(), None, any);
        s.save("a = 1\n").unwrap();
        assert!(s.changed().is_none());
        fs::write(&f, "a = 2\n").unwrap();
        assert_eq!(s.changed().and_then(text).as_deref(), Some("a = 2\n"));
        assert!(s.changed().is_none());
        fs::write(&f, "").unwrap();
        assert!(s.changed().is_none());
        // The editor finishes between the two questions: the app is told to look again.
        fs::write(&f, "a = 3\n").unwrap();
        assert!(s.trouble());
        assert_eq!(s.changed().and_then(text).as_deref(), Some("a = 3\n"));
        assert!(!s.trouble());
        fsx::remove_work_folder(&d);
    }

    #[test]
    fn set_line_keeps_the_rest() {
        let t = "; note\r\nBack = X\r\nbad line\r\nTheme=Dark\r\nback = Y";
        let is_back = |k: &str| k.eq_ignore_ascii_case("back");
        assert_eq!(set_line(t, is_back, "Back", "Z"), "; note\r\nbad line\r\nTheme=Dark\r\nBack = Z\r\n");
        assert_eq!(set_line("a", |k| k == "b", "b", "1"), "a\r\nb = 1\r\n");
        assert_eq!(set_line("", |k| k == "b", "b", "1"), "b = 1\r\n");
    }

    #[test]
    fn random_files_never_panic() {
        let d = test_dir("random");
        let f = d.join("settings.ini");
        let mut r = test_rng(7);
        let good = b"; c\r\nBack = Ctrl+C, Wait 100\r\nTheme = Dark\r\n".to_vec();
        for _ in 0..300 {
            let mut b = good.clone();
            b.truncate(r() as usize % (b.len() + 1));
            for _ in 0..r() % 4 {
                if !b.is_empty() {
                    let i = r() as usize % b.len();
                    b[i] = r() as u8;
                }
            }
            fs::write(&f, &b).unwrap();
            let mut s = Store::new(f.clone(), None, any);
            if let Loaded::Text(t) = s.load() {
                set_line(&t, |k| k == "Theme", "Theme", "Light");
            }
        }
        fsx::remove_work_folder(&d);
    }
}
