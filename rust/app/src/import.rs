//! Settings and game rules from another Flatline folder: the normal version's or a kept copy. The folder is only read.

use appkit::ui::Kind;
use appkit::{dialog, fsx, sys};
use flatline_core::file;
use flatline_core::rules::{Rule, Rules};
use flatline_core::settings::Settings;
use std::path::{Path, PathBuf};
use windows::Win32::Foundation::HWND;

const FILE: &str = "Flatline.ini";
const MAX_FILE: usize = 4 << 20;
const MAX_GAMES: usize = 5000;

pub struct Imported {
    pub set: Settings,
    pub rules: Rules,
    /// A report folder on another computer that was left out.
    pub report_folder_left_out: bool,
    pub from: PathBuf,
}

/// Asks for the folder, then whether to replace the settings.
pub fn ask(owner: Option<HWND>, report_folder: &str) -> Option<Imported> {
    let picked = sys::pick_folder(owner, "Choose your Flatline folder, or a folder with Flatline.ini")?;
    let Some(found) = read(&picked, report_folder) else {
        dialog::info(
            owner,
            "Flatline",
            "No Flatline settings found",
            "Choose the folder Flatline.exe is in, or one with a file named Flatline.ini.",
        );
        return None;
    };
    let games = found.rules.iter().count();
    let games = if games == 1 { "1 game".into() } else { format!("{games} games") };
    let text = format!(
        "From {}: Flatline's settings and choices for {games}.\n\nThey replace what this preview has now. The folder you picked isn't changed.",
        found.from.display()
    );
    dialog::confirm(owner, "Flatline", "Import these settings?", &text, "Import", Kind::Primary).then_some(found)
}

/// Looks in the folder itself and in the ones each version keeps its settings in.
pub fn read(picked: &Path, report_folder: &str) -> Option<Imported> {
    ["", "Profiles", "Data", "Flatline Settings", "Flatline-Rust Settings"].iter().find_map(|sub| {
        let folder = picked.join(sub);
        let text = text_of(&folder.join(FILE))?;
        if !file::is_ours(&text) {
            return None;
        }
        let (set, report_folder_left_out) = Settings::read_from_elsewhere(&text, report_folder);
        let (_, mut rules) = file::read(&text);
        // The normal version keeps one file per game.
        for entry in std::fs::read_dir(folder.join("Apps")).into_iter().flatten().flatten().take(MAX_GAMES) {
            let path = entry.path();
            if path.extension().is_some_and(|e| e.eq_ignore_ascii_case("ini"))
                && let Some((exe, rule)) = text_of(&path).as_deref().and_then(Rule::read)
            {
                rules.set(&exe, rule);
            }
        }
        Some(Imported { set, rules, report_folder_left_out, from: folder })
    })
}

fn text_of(path: &Path) -> Option<String> {
    let bytes = fsx::read_limited(path, MAX_FILE).ok()?;
    // Up to 2.04 a letter was one byte and 2.05 writes UTF-8, so a file can have lines of both.
    Some(if bytes.starts_with(&[0xFF, 0xFE]) || bytes.starts_with(&[0xFE, 0xFF]) {
        fsx::decode_text(&bytes)
    } else {
        bytes.split_inclusive(|b| *b == b'\n').map(fsx::decode_text).collect()
    })
}

#[cfg(test)]
mod tests {
    use super::*;
    use std::fs;

    #[test]
    fn reads_the_normal_versions_folder_and_changes_nothing() {
        let dir = std::env::temp_dir().join(format!("flatline-import-{}", std::process::id()));
        let apps = dir.join("Profiles\\Apps");
        fs::create_dir_all(&apps).unwrap();
        fs::write(dir.join("Profiles\\Flatline.ini"), "overlayItemsVersion=4\r\nmargin=32\r\ntheme=1\r\n").unwrap();
        fs::write(apps.join("game.exe.ini"), "exe=game.exe\r\nmode=manual\r\nfps=117\r\n").unwrap();
        fs::write(apps.join("notes.txt"), "exe=other.exe\r\nmode=manual\r\n").unwrap();
        fs::write(apps.join("broken.ini"), [0xFF, 0xFE, 0, 0xD8, 0]).unwrap();
        let shot = || {
            let mut all: Vec<_> = [dir.join("Profiles"), apps.clone()]
                .iter()
                .flat_map(|d| fs::read_dir(d).unwrap().flatten())
                .filter(|e| e.path().is_file())
                .map(|e| (e.path(), fs::read(e.path()).unwrap(), e.metadata().unwrap().modified().unwrap()))
                .collect();
            all.sort();
            all
        };
        let old = [&b"overlayItems=1\nreportFolder=C:\\Jo\xE3o\nhotkey=\xC3\xA7\nexclusions=a.exe\r\nb.exe\n\nc.exe\nalwaysGames=d.exe\n"[..], b"e.exe\n"].concat();
        fs::write(apps.join("Flatline.ini"), &old).unwrap();
        let lists = read(&apps, "").unwrap().set;
        assert_eq!((lists.report_folder.as_str(), lists.overlay_key.as_str()), ("C:\\Jo\u{e3}o", "\u{e7}"));
        assert_eq!((lists.exclusions.as_str(), lists.always_games.as_str()), ("a.exe, b.exe, c.exe", "d.exe, e.exe"));
        fs::remove_file(apps.join("Flatline.ini")).unwrap();
        let before = shot();
        let got = read(&dir, "").unwrap();
        assert_eq!(got.rules.iter().count(), 1);
        assert_eq!(got.rules.get("game.exe").unwrap().fps, 117);
        assert_eq!(shot(), before);
        assert!(read(&apps, "").is_none());
        fs::remove_dir_all(&dir).unwrap();
    }
}
