//! File operations that can't lose data: writes replace a file only once the new one is complete, deletes touch
//! only named files, and links are never followed.

use std::fs::{self, File};
use std::io::{self, Read, Write};
use std::path::{Path, PathBuf};
use std::time::Duration;

#[derive(Debug)]
pub enum ReadError {
    Missing,
    TooLarge,
    Io(io::Error),
}

/// Reads a whole file of at most `max` bytes.
pub fn read_limited(path: &Path, max: usize) -> Result<Vec<u8>, ReadError> {
    let f = File::open(path).map_err(|e| match e.kind() {
        io::ErrorKind::NotFound => ReadError::Missing,
        _ => ReadError::Io(e),
    })?;
    let mut out = Vec::new();
    f.take(max as u64 + 1).read_to_end(&mut out).map_err(ReadError::Io)?;
    if out.len() > max { Err(ReadError::TooLarge) } else { Ok(out) }
}

/// Writes `data` next to `path`, flushes it to the disk, then swaps it in. On any error (a full disk, a locked
/// file) the old file is still there, whole.
pub fn write_replace(path: &Path, data: &[u8]) -> io::Result<()> {
    let tmp = with_suffix(path, ".tmp");
    let written = (|| {
        let mut f = File::create(&tmp)?;
        f.write_all(data)?;
        f.sync_all()
    })();
    let done = written.and_then(|()| {
        make_writable(path)?;
        retry(5, || fs::rename(&tmp, path))
    });
    if done.is_err() {
        _ = fs::remove_file(&tmp);
    }
    done
}

/// Clears the read-only mark of a file, if it is there and has one.
pub fn make_writable(path: &Path) -> io::Result<()> {
    if let Ok(mut p) = fs::metadata(path).map(|m| m.permissions())
        && p.readonly()
    {
        #[allow(clippy::permissions_set_readonly_false)]
        // Windows only: this is just the mark.
        p.set_readonly(false);
        fs::set_permissions(path, p)?;
    }
    Ok(())
}

/// Another program (antivirus, a sync tool) may hold a file for a moment.
pub(crate) fn retry<T>(times: u32, mut f: impl FnMut() -> io::Result<T>) -> io::Result<T> {
    let mut n = 1;
    loop {
        match f() {
            Err(e) if n < times && is_held(&e) => {
                std::thread::sleep(Duration::from_millis(40 * n as u64));
                n += 1;
            }
            r => return r,
        }
    }
}

/// Another program uses the file: access denied, sharing violation, lock violation.
fn is_held(e: &io::Error) -> bool {
    matches!(e.raw_os_error(), Some(5 | 32 | 33))
}

pub fn with_suffix(path: &Path, suffix: &str) -> PathBuf {
    let mut s = path.as_os_str().to_owned();
    s.push(suffix);
    s.into()
}

/// True for a symbolic link or junction. Files and folders in OneDrive have a mark of the same family, but they lead
/// nowhere else, so they don't count.
pub fn is_link(path: &Path) -> bool {
    fs::symlink_metadata(path).is_ok_and(|m| m.file_type().is_symlink())
}

/// Nothing in it, or only zeros, which a power cut can leave.
pub fn is_empty(path: &Path) -> io::Result<bool> {
    let mut f = retry(5, || File::open(path))?;
    let mut part = vec![0; 64 << 10];
    loop {
        match f.read(&mut part)? {
            0 => return Ok(true),
            n if part[..n].iter().any(|&b| b != 0) => return Ok(false),
            _ => {}
        }
    }
}

/// Deletes one file, read-only or not, waiting a moment for programs that hold it. Gone already counts as done.
pub fn delete_file(path: &Path) -> io::Result<()> {
    let Ok(meta) = fs::symlink_metadata(path) else {
        return Ok(());
    };
    if meta.is_dir() {
        return Err(io::Error::from(io::ErrorKind::IsADirectory));
    }
    if !is_link(path) {
        _ = make_writable(path);
    }
    match retry(6, || fs::remove_file(path)) {
        Err(e) if e.kind() == io::ErrorKind::NotFound => Ok(()),
        r => r,
    }
}

/// Removes a folder only when nothing is left in it. True when it is gone.
pub fn remove_if_empty(dir: &Path) -> bool {
    !is_link(dir) && fs::remove_dir(dir).is_ok()
}

/// Deletes a work folder the app made itself, such as `Data\update`. The path must be built from the app's own
/// folder, never from a setting. A link inside is removed as a link; what it points to is not touched.
pub fn remove_work_folder(dir: &Path) {
    if is_link(dir) {
        return;
    }
    let Ok(items) = fs::read_dir(dir) else { return };
    for e in items.map_while(Result::ok) {
        let p = e.path();
        if is_link(&p) {
            _ = fs::remove_dir(&p).or_else(|_| fs::remove_file(&p));
        } else if e.file_type().is_ok_and(|t| t.is_dir()) {
            remove_work_folder(&p);
        } else {
            _ = delete_file(&p);
        }
    }
    _ = fs::remove_dir(dir);
}

/// True when the first 4 KB of the file hold `text`. Used to tell the app's own files from others with the same name.
pub fn holds_text(path: &Path, text: &str) -> bool {
    let mut head = Vec::new();
    let ok = File::open(path).and_then(|f| f.take(4096).read_to_end(&mut head)).is_ok();
    ok && !text.is_empty() && String::from_utf8_lossy(&head).contains(text)
}

/// Whether the app may write or delete this file of its own: it isn't there, is empty, or holds `mark`. Another program
/// that shares the folder may have one with the same name.
pub fn is_own(path: &Path, mark: &str) -> bool {
    match is_empty(path) {
        Err(e) => e.kind() == io::ErrorKind::NotFound,
        Ok(empty) => empty || holds_text(path, mark),
    }
}

/// Text of a file people may have saved with Notepad: UTF-8 with or without a mark, UTF-16 with a mark, or an
/// old single-byte encoding.
pub fn decode_text(b: &[u8]) -> String {
    let wide = |b: &[u8], f: fn([u8; 2]) -> u16| {
        let units: Vec<u16> = b.as_chunks::<2>().0.iter().map(|&c| f(c)).collect();
        String::from_utf16_lossy(&units)
    };
    match b.strip_prefix(b"\xEF\xBB\xBF").unwrap_or(b) {
        [0xFF, 0xFE, rest @ ..] => wide(rest, u16::from_le_bytes),
        [0xFE, 0xFF, rest @ ..] => wide(rest, u16::from_be_bytes),
        b => match std::str::from_utf8(b) {
            Ok(s) => s.to_string(),
            Err(_) => b.iter().map(|&c| c as char).collect(),
        },
    }
}

/// Repeatable random numbers for tests.
#[cfg(test)]
pub fn test_rng(seed: u64) -> impl FnMut() -> u32 {
    let mut s = seed.wrapping_mul(0x9E37_79B9_7F4A_7C15) | 1;
    move || {
        s ^= s << 13;
        s ^= s >> 7;
        s ^= s << 17;
        (s >> 24) as u32
    }
}

/// An empty folder for one test, inside the system's temp folder.
#[cfg(test)]
pub fn test_dir(name: &str) -> PathBuf {
    let d = std::env::temp_dir().join(format!("appkit-test-{}-{name}", std::process::id()));
    remove_work_folder(&d);
    fs::create_dir_all(&d).unwrap();
    d
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn replace_is_all_or_nothing() {
        let d = test_dir("replace");
        let f = d.join("s.ini");
        write_replace(&f, b"one").unwrap();
        write_replace(&f, b"two").unwrap();
        assert_eq!(fs::read(&f).unwrap(), b"two");
        // Make the temporary file impossible to create: the old one must survive.
        fs::create_dir(with_suffix(&f, ".tmp")).unwrap();
        assert!(write_replace(&f, b"three").is_err());
        assert_eq!(fs::read(&f).unwrap(), b"two");
        remove_work_folder(&d);
        assert!(!d.exists());
    }

    #[test]
    fn waits_for_a_program_that_lets_go_soon() {
        use std::os::windows::fs::OpenOptionsExt;
        let d = test_dir("held");
        for delete in [false, true] {
            let f = d.join("a.txt");
            fs::write(&f, "old").unwrap();
            let held = fs::OpenOptions::new().read(true).share_mode(1).open(&f).unwrap();
            let t = std::thread::spawn(move || {
                std::thread::sleep(Duration::from_millis(100));
                drop(held);
            });
            if delete {
                delete_file(&f).unwrap()
            } else {
                write_replace(&f, b"new").unwrap()
            }
            assert_eq!(f.exists(), !delete);
            t.join().unwrap();
        }
        remove_work_folder(&d);
    }

    #[test]
    fn replaces_and_deletes_read_only_files() {
        let d = test_dir("readonly");
        let f = d.join("s.ini");
        fs::write(&f, "old").unwrap();
        let mut p = fs::metadata(&f).unwrap().permissions();
        p.set_readonly(true);
        fs::set_permissions(&f, p.clone()).unwrap();
        write_replace(&f, b"new").unwrap();
        assert_eq!(fs::read(&f).unwrap(), b"new");
        fs::set_permissions(&f, p).unwrap();
        delete_file(&f).unwrap();
        assert!(!f.exists());
        assert!(delete_file(&f).is_ok(), "already gone is fine");
        assert!(delete_file(&d).is_err(), "never a folder");
        remove_work_folder(&d);
    }

    #[test]
    fn reading_has_a_limit() {
        let d = test_dir("limit");
        fs::write(d.join("f"), [7; 100]).unwrap();
        assert_eq!(read_limited(&d.join("f"), 100).unwrap().len(), 100);
        assert!(matches!(read_limited(&d.join("f"), 99), Err(ReadError::TooLarge)));
        assert!(matches!(read_limited(&d.join("none"), 9), Err(ReadError::Missing)));
        remove_work_folder(&d);
    }

    #[test]
    fn a_folder_with_something_in_it_stays() {
        let d = test_dir("keep");
        fs::write(d.join("theirs.txt"), "x").unwrap();
        assert!(!remove_if_empty(&d));
        assert!(d.join("theirs.txt").exists());
        remove_work_folder(&d);
    }

    #[test]
    fn links_are_not_followed() {
        let d = test_dir("links");
        let theirs = d.join("theirs");
        let work = d.join("work");
        fs::create_dir_all(&theirs).unwrap();
        fs::create_dir_all(&work).unwrap();
        fs::write(theirs.join("photo.jpg"), "x").unwrap();
        if std::os::windows::fs::symlink_dir(&theirs, work.join("link")).is_err() || !is_link(&work.join("link")) {
            eprintln!("SKIP: this system can't make links");
        }
        remove_work_folder(&work);
        assert!(theirs.join("photo.jpg").exists());
        remove_work_folder(&d);
    }

    #[test]
    fn notepad_encodings() {
        assert_eq!(decode_text(b"\xEF\xBB\xBFa=\xC3\xA9"), "a=é");
        assert_eq!(decode_text(b"\xFF\xFEa\0=\0"), "a=");
        assert_eq!(decode_text(b"\xFE\xFF\0a"), "a");
        assert_eq!(decode_text(b"a=\xE9"), "a=é");
    }

    #[test]
    fn many_byte_order_marks() {
        assert_eq!(decode_text(b"\xEF\xBB\xBFa"), "a");
        assert!(decode_text(&b"\xEF\xBB\xBF".repeat(1 << 20)).starts_with('\u{FEFF}'));
    }
}
