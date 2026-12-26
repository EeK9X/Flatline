//! The program itself, used from outside like a person would, in folders of its own under the temporary folder.

use appkit::dialog::{CANCEL, OK};
use appkit::portable::CMD_EXIT;
use appkit::sys::Wide;
use appkit::window::{WM_TEST_PRESS, WM_TEST_QUERY, query};
use std::collections::BTreeMap;
use std::fs;
use std::io::{Read, Write};
use std::net::TcpListener;
use std::path::{Path, PathBuf};
use std::process::{Child, Command};
use std::sync::atomic::{AtomicUsize, Ordering};
use std::sync::{Arc, Mutex, MutexGuard};
use std::thread::sleep;
use std::time::{Duration, Instant};
use windows::Win32::Foundation::{HWND, LPARAM, WPARAM};
use windows::Win32::System::DataExchange::{CloseClipboard, GetClipboardData, OpenClipboard};
use windows::Win32::System::Memory::{GlobalLock, GlobalUnlock};
use windows::Win32::UI::Input::KeyboardAndMouse::VK_NEXT;
use windows::Win32::UI::WindowsAndMessaging::*;

const TAB: usize = 100;
const TABS: usize = 6;
const SETTINGS: usize = 105;
const SECTION: usize = 700;
const THEME_LIGHT: usize = 711;
const TEXT_SIZE: usize = 713;
const TO_TRAY: usize = 720;
const IMPORT: usize = 723;
const UNINSTALL: usize = 725;
const GAME_KEYS: usize = 741;
const UPDATE: usize = 785;
const FROM_ZIP: usize = 786;
const NO_COPY: i32 = 102;
const KEEP: i32 = 100;
const DELETE: i32 = 101;

/// One program at a time: a second start only wakes the first.
fn alone() -> MutexGuard<'static, ()> {
    static ONE: Mutex<()> = Mutex::new(());
    ONE.lock().unwrap_or_else(|e| e.into_inner())
}

/// The built program: Cargo's, or the one beside this test on GitHub.
fn built() -> PathBuf {
    let beside = std::env::current_exe().unwrap().with_file_name("Flatline-Rust.exe");
    if beside.is_file() { beside } else { env!("CARGO_BIN_EXE_Flatline-Rust").into() }
}

fn wait<T>(what: &str, mut f: impl FnMut() -> Option<T>) -> T {
    let start = Instant::now();
    while start.elapsed() < Duration::from_secs(20) {
        if let Some(v) = f() {
            return v;
        }
        sleep(Duration::from_millis(30));
    }
    panic!("waited too long for {what}");
}

fn window(class: &str) -> Option<HWND> {
    let class = Wide::new(class);
    // SAFETY: the name outlives the call.
    unsafe { FindWindowW(class.p(), None) }.ok()
}
fn send(h: HWND, msg: u32, wp: usize) -> isize {
    // SAFETY: a message without pointers.
    unsafe { SendMessageW(h, msg, Some(WPARAM(wp)), None).0 }
}
fn post(h: HWND, msg: u32, wp: usize) {
    // SAFETY: a message without pointers.
    unsafe { PostMessageW(Some(h), msg, WPARAM(wp), LPARAM(0)) }.unwrap();
}
fn shown(h: HWND) -> bool {
    // SAFETY: only reads.
    unsafe { IsWindowVisible(h) }.as_bool()
}

/// A new folder with the program in it, inside one with a name that has spaces and other letters. (Wine knows only plain
/// letters when Linux runs without a language.)
fn folder(name: &str) -> PathBuf {
    let of =
        |test| std::env::temp_dir().join(format!("Flatline {test} & {name} {}\\Flatline-Rust", std::process::id()));
    let dir = [of("tést"), of("test")].into_iter().find(|dir| {
        _ = fs::remove_dir_all(dir.parent().unwrap());
        fs::create_dir_all(dir).is_ok()
    });
    let dir = dir.unwrap();
    fs::copy(built(), dir.join("Flatline-Rust.exe")).unwrap();
    for (name, text) in [
        ("LICENSE.txt", "GNU GENERAL PUBLIC LICENSE"),
        ("README.txt", "Flatline (Rust preview)"),
        ("THIRD-PARTY.txt", "Third-party software in this app"),
    ] {
        fs::write(dir.join(name), text).unwrap();
    }
    dir
}

/// Every file under a folder with what is in it.
fn files(dir: &Path) -> BTreeMap<PathBuf, Vec<u8>> {
    let mut out = BTreeMap::new();
    for e in fs::read_dir(dir).into_iter().flatten().flatten() {
        let p = e.path();
        if p.is_dir() {
            out.extend(files(&p));
        } else {
            out.insert(p.clone(), fs::read(&p).unwrap_or_default());
        }
    }
    out
}

struct App {
    child: Child,
    dir: PathBuf,
}

impl App {
    fn start(dir: &Path, env: &[(&str, &str)]) -> App {
        let child = Self::run(dir, env);
        let app = App { child, dir: dir.into() };
        if !dir.join("Data").exists() {
            // Start fresh, no copy elsewhere, and the limiter may load into games.
            for id in [CANCEL, NO_COPY, OK] {
                answer(wait("a first question", || window("TDialog")), id);
            }
            wait("the answer to be saved", || app.settings().contains("liveConsent=1").then_some(()));
        }
        wait("the window", || window("Flatline-Rust.Main").filter(|h| shown(*h)));
        app
    }
    fn run(dir: &Path, env: &[(&str, &str)]) -> Child {
        let mut c = Command::new(dir.join("Flatline-Rust.exe"));
        c.current_dir(dir).env("APPKIT_TEST_NO_AUTO_CHECK", "1");
        for (k, v) in env {
            if *k == "APPKIT_TEST_UPDATE_SERVER" {
                c.env_remove("APPKIT_TEST_NO_AUTO_CHECK");
            }
            c.env(k, v);
        }
        c.spawn().unwrap()
    }
    fn main(&self) -> HWND {
        window("Flatline-Rust.Main").expect("the window is there")
    }
    /// Scrolls down until a control shows.
    fn find(&self, id: usize) {
        for _ in 0..20 {
            if self.query(query::DRAWN + id) == 1 {
                return;
            }
            self.page_down();
        }
        panic!("control {id} isn't on the page");
    }
    fn page_down(&self) {
        send(self.main(), WM_KEYDOWN, VK_NEXT.0 as usize);
        send(self.main(), WM_TEST_PRESS, 9999); // draws
    }
    fn press(&self, id: usize) {
        self.find(id);
        assert_eq!(send(self.main(), WM_TEST_PRESS, id), 1, "control {id} can be pressed");
    }
    /// For a control that opens a question: it answers only once that is closed.
    fn ask(&self, id: usize) -> HWND {
        self.find(id);
        post(self.main(), WM_TEST_PRESS, id);
        wait("the question", || window("TDialog"))
    }
    fn query(&self, what: usize) -> isize {
        send(self.main(), WM_TEST_QUERY, what)
    }
    fn settings(&self) -> String {
        String::from_utf8_lossy(&fs::read(self.dir.join("Data").join("Flatline.ini")).unwrap_or_default()).into()
    }
    /// Nothing cut off or outside the page, from its top to its end.
    fn look_through(&self, page: &str) {
        let mut before = -1;
        loop {
            assert_eq!(self.query(query::CLIPPED), 0, "cut-off text on {page}");
            assert_eq!(self.query(query::OUTSIDE), 0, "a control outside the window on {page}");
            assert_eq!(self.query(query::DUPLICATE_IDS), 0, "one number for two controls on {page}");
            let at = self.query(query::SCROLL);
            if at == before {
                return;
            }
            before = at;
            self.page_down();
        }
    }
    fn exit(mut self) {
        send(window("Flatline-Rust.Tray").unwrap(), WM_COMMAND, CMD_EXIT as usize);
        self.ended();
    }
    fn ended(&mut self) {
        let status = wait("the end of the program", || self.child.try_wait().unwrap());
        assert!(status.success(), "{status}");
        wait("its windows to go", || window("Flatline-Rust.Tray").is_none().then_some(()));
    }
}

impl Drop for App {
    fn drop(&mut self) {
        _ = self.child.kill();
        // After a failed test, one that started itself again.
        if let Some(tray) = window("Flatline-Rust.Tray") {
            _ = send(tray, WM_COMMAND, CMD_EXIT as usize);
        }
    }
}

fn answer(dialog: HWND, id: i32) {
    assert_eq!(send(dialog, WM_TEST_QUERY, query::CLIPPED), 0, "cut-off text in a question");
    post(dialog, WM_COMMAND, id as usize);
    wait("the question to close", || (window("TDialog") != Some(dialog)).then_some(()));
}

#[test]
fn every_tab_at_every_text_size_and_what_is_changed_stays() {
    let _alone = alone();
    let dir = folder("use");
    let app = App::start(&dir, &[]);
    assert_eq!(app.query(query::DARK), 1);
    assert_eq!(app.query(query::TEXT_SIZE), 100);
    for size in [0, 4, 2] {
        app.press(SETTINGS);
        app.press(SECTION);
        app.press(TEXT_SIZE + size);
        app.press(SECTION);
        for tab in 0..TABS {
            app.press(TAB + tab);
            app.look_through(&format!("tab {tab} at size {size}"));
        }
        for section in 0..8 {
            app.press(SECTION + section);
            app.look_through(&format!("section {section} at size {size}"));
            app.press(SECTION + section);
        }
    }
    app.press(SECTION);
    app.press(THEME_LIGHT);
    assert_eq!(app.query(query::DARK), 0);
    app.press(SECTION + 1);
    let before = app.settings();
    app.press(GAME_KEYS);
    wait("the settings to be saved", || (app.settings() != before).then_some(()));

    // The X button leaves it in the tray; starting it again brings the window back.
    send(app.main(), WM_CLOSE, 0);
    assert!(!shown(app.main()));
    let mut second = App::run(&dir, &[]);
    assert!(wait("the second start to end", || second.try_wait().unwrap()).success());
    wait("the window", || shown(app.main()).then_some(()));
    // Start with Windows doesn't.
    send(app.main(), WM_CLOSE, 0);
    let mut second = Command::new(dir.join("Flatline-Rust.exe")).arg("/autostart").spawn().unwrap();
    assert!(wait("the start with Windows to end", || second.try_wait().unwrap()).success());
    sleep(Duration::from_millis(500));
    assert!(!shown(app.main()));
    app.exit();

    // Windows shuts down right after a change.
    let app = App::start(&dir, &[]);
    app.press(SETTINGS);
    app.press(SECTION);
    let before = app.settings();
    app.press(TO_TRAY);
    send(window("Flatline-Rust.Tray").unwrap(), WM_ENDSESSION, 1);
    assert_ne!(app.settings(), before);
    let mut app = app;
    post(app.main(), WM_CLOSE, 0);
    app.ended();

    let kept = app.settings();
    let app = App::start(&dir, &[("FLATLINE_TEST_OPEN", "settings/shortcuts")]);
    assert_eq!(app.query(query::DARK), 0);
    app.press(TAB);
    app.exit();
    assert_eq!(fs::read_to_string(dir.join("Data").join("Flatline.ini")).unwrap(), kept);
    fs::remove_dir_all(dir.parent().unwrap()).unwrap();
}

#[test]
fn settings_of_the_normal_version_come_in_and_its_folder_stays_as_it_is() {
    let _alone = alone();
    let dir = folder("import");
    let normal = dir.with_file_name("Flatline");
    fs::create_dir_all(normal.join("Data").join("Apps")).unwrap();
    fs::write(normal.join("Flatline.exe"), "the normal version").unwrap();
    fs::write(
        normal.join("Data").join("Flatline.ini"),
        "overlayItemsVersion=4\r\ntextSize=125\r\ntheme=1\r\nliveConsent=1\r\n",
    )
    .unwrap();
    fs::write(normal.join("Data").join("Apps").join("game.exe.ini"), "exe=game.exe\r\nmode=manual\r\nfps=117\r\n")
        .unwrap();
    let before = files(&normal);
    let pick = normal.to_string_lossy().into_owned();
    let app = App::start(&dir, &[("APPKIT_TEST_PICK", &pick), ("FLATLINE_TEST_OPEN", "settings/general")]);
    let own = app.settings();
    answer(app.ask(IMPORT), CANCEL);
    sleep(Duration::from_millis(700));
    assert_eq!(app.settings(), own);
    answer(app.ask(IMPORT), OK);
    wait("the text size of the other one", || (app.query(query::TEXT_SIZE) == 125).then_some(()));
    wait("the game's cap to be saved", || app.settings().contains("fps=117").then_some(()));
    app.exit();
    assert_eq!(files(&normal), before);
    fs::remove_dir_all(dir.parent().unwrap()).unwrap();
}

#[test]
fn settings_restored_at_the_first_start_bring_the_games_along() {
    let _alone = alone();
    let dir = folder("restore");
    let normal = dir.with_file_name("Flatline");
    fs::create_dir_all(normal.join("Data").join("Apps")).unwrap();
    fs::write(
        normal.join("Data").join("Flatline.ini"),
        "overlayItemsVersion=4\r\ntextSize=125\r\nliveConsent=1\r\nreportFolder=\\\\server\\share\r\n",
    )
    .unwrap();
    fs::write(normal.join("Data").join("Apps").join("game.exe.ini"), "exe=game.exe\r\nmode=manual\r\nfps=117\r\n")
        .unwrap();
    let before = files(&normal);
    let pick = normal.to_string_lossy().into_owned();
    let app = App { child: App::run(&dir, &[("APPKIT_TEST_PICK", &pick)]), dir: dir.clone() };
    // From a folder, no copy elsewhere, and the report folder that was left out.
    for id in [100, NO_COPY, OK] {
        answer(wait("a first question", || window("TDialog")), id);
    }
    wait("the window", || window("Flatline-Rust.Main").filter(|h| shown(*h)));
    assert_eq!(app.query(query::TEXT_SIZE), 125);
    let settings = app.settings();
    assert!(settings.contains("[game.exe]") && settings.contains("fps=117"), "{settings}");
    assert!(!settings.contains("server"), "{settings}");
    app.exit();
    assert_eq!(files(&normal), before);
    fs::remove_dir_all(dir.parent().unwrap()).unwrap();
}

/// The text on the clipboard; None: none, or another program holds it.
fn clipboard() -> Option<String> {
    const TEXT: u32 = 13;
    // SAFETY: the text ends in a zero and stays while the clipboard is open.
    unsafe {
        OpenClipboard(None).ok()?;
        let text = GetClipboardData(TEXT).ok().and_then(|data| {
            let data = windows::Win32::Foundation::HGLOBAL(data.0);
            let text = windows::core::PCWSTR(GlobalLock(data) as *const u16);
            let read = (!text.is_null()).then(|| text.to_string().ok()).flatten();
            _ = GlobalUnlock(data);
            read
        });
        _ = CloseClipboard();
        text
    }
}

#[test]
fn a_report_from_the_tray_reaches_the_clipboard() {
    const REPORT_KEY: usize = 5;
    let _alone = alone();
    let dir = folder("tray");
    App::start(&dir, &[]).exit();
    // As Windows starts it at sign-in: no window yet.
    let child = Command::new(dir.join("Flatline-Rust.exe"))
        .arg("/autostart")
        .current_dir(&dir)
        .env("APPKIT_TEST_NO_AUTO_CHECK", "1")
        .spawn()
        .unwrap();
    let app = App { child, dir: dir.clone() };
    let engine = wait("the engine", || window("FlatlineRustEngine"));
    wait("the icon", || window("Flatline-Rust.Tray"));
    assert!(window("Flatline-Rust.Main").is_none());
    appkit::sys::copy_to_clipboard(engine, "before");
    wait("the clipboard", || clipboard().filter(|text| text == "before"));
    post(engine, WM_HOTKEY, REPORT_KEY);
    wait("the report", || clipboard().filter(|text| text.starts_with("Flatline report")));
    app.exit();
    fs::remove_dir_all(dir.parent().unwrap()).unwrap();
}

#[test]
fn uninstall_takes_only_its_own_files() {
    let _alone = alone();
    let dir = folder("uninstall");
    let top = dir.parent().unwrap().to_path_buf();
    let normal = dir.with_file_name("Flatline");
    fs::create_dir_all(normal.join("Data")).unwrap();
    fs::write(normal.join("Data").join("Flatline.ini"), "overlayItemsVersion=4\r\n").unwrap();
    let mine = [
        dir.join("my notes.txt"),
        dir.join("game.old"),
        dir.join("Data").join("my own.txt"),
        dir.join("Data").join("Verify").join("mine.csv"),
        dir.join("Reports").join("mine.txt"),
    ];
    let kept = top.join("Kept");
    let pick = kept.to_string_lossy().into_owned();
    let env = [("APPKIT_TEST_PICK", pick.as_str()), ("FLATLINE_TEST_OPEN", "settings/general")];
    let mut app = App::start(&dir, &env);

    for f in &mine {
        fs::create_dir_all(f.parent().unwrap()).unwrap();
        fs::write(f, "mine").unwrap();
    }

    // Cancel changes nothing.
    let before = files(&top);
    answer(app.ask(UNINSTALL), CANCEL);
    sleep(Duration::from_millis(700));
    assert_eq!(files(&top), before);

    answer(app.ask(UNINSTALL), KEEP);
    answer(wait("the last message", || window("TDialog")), OK);
    app.ended();
    let left = wait("the program's file to go", || {
        let left = files(&top);
        (!left.contains_key(&dir.join("Flatline-Rust.exe"))).then_some(left)
    });
    for f in &mine {
        assert_eq!(left.get(f).map(Vec::as_slice), Some(b"mine".as_slice()), "{} stays", f.display());
    }
    assert!(left.contains_key(&normal.join("Data").join("Flatline.ini")));
    let settings = left.keys().find(|p| p.starts_with(&kept) && p.ends_with("Flatline.ini"));
    assert!(settings.is_some(), "the settings are kept: {:?}", left.keys());
    let more: Vec<_> = left.keys().filter(|p| p.starts_with(&dir) && !mine.contains(p)).collect();
    assert!(more.is_empty(), "left behind: {more:?}");

    // Driver values that can't be put back, here for want of an NVIDIA card: their note stays, and works later.
    fs::remove_dir_all(&dir).unwrap();
    let dir = folder("uninstall later");
    for _ in 0..2 {
        let note = dir.join("Data").join("fixed-refresh-backup.ini");
        let text = "chrome.exe|Google Chrome|0|0|0|0\n";
        let mut app = App::start(&dir, &[("FLATLINE_TEST_OPEN", "settings/general")]);
        fs::write(&note, text).unwrap();
        answer(app.ask(UNINSTALL), DELETE);
        answer(wait("the question about the driver", || window("TDialog")), OK);
        answer(wait("the last message", || window("TDialog")), OK);
        app.ended();
        wait("the program's file to go", || (!dir.join("Flatline-Rust.exe").exists()).then_some(()));
        let left: Vec<_> = files(&dir).into_keys().map(|p| p.file_name().unwrap().to_owned()).collect();
        assert_eq!(left, ["about this folder.txt", "fixed-refresh-backup.ini"]);
        assert_eq!(fs::read_to_string(&note).unwrap(), text);
        fs::copy(built(), dir.join("Flatline-Rust.exe")).unwrap();
    }
    _ = fs::remove_dir_all(dir.parent().unwrap());

    // The same with nothing of the user's: the folder goes too.
    let dir = folder("uninstall all");
    let mut app = App::start(&dir, &[("FLATLINE_TEST_OPEN", "settings/general")]);
    fs::create_dir(dir.join("Reports")).unwrap();
    fs::write(dir.join("Reports").join("Flatline-Rust-report-1.txt"), "x").unwrap();
    answer(app.ask(UNINSTALL), DELETE);
    answer(wait("the question about the report", || window("TDialog")), OK);
    answer(wait("the last message", || window("TDialog")), OK);
    app.ended();
    wait("the folder to go", || (!dir.exists()).then_some(()));
    _ = fs::remove_dir_all(dir.parent().unwrap());
    fs::remove_dir_all(top).unwrap();
}

/// A zip with files as they are, not compressed.
fn zip(files: &[(&str, &[u8])]) -> Vec<u8> {
    fn crc(data: &[u8]) -> u32 {
        !data.iter().fold(!0u32, |c, b| {
            (0..8).fold(c ^ *b as u32, |c, _| if c & 1 != 0 { (c >> 1) ^ 0xEDB8_8320 } else { c >> 1 })
        })
    }
    let (mut out, mut list) = (Vec::new(), Vec::new());
    for (name, data) in files {
        let at = out.len() as u32;
        let mut same = vec![20, 0, 0, 0, 0, 0, 0, 0, 33, 0];
        same.extend(crc(data).to_le_bytes());
        same.extend((data.len() as u32).to_le_bytes());
        same.extend((data.len() as u32).to_le_bytes());
        same.extend((name.len() as u16).to_le_bytes());
        same.extend([0, 0]);
        out.extend(b"PK\x03\x04");
        out.extend(&same);
        out.extend(name.as_bytes());
        out.extend(*data);
        list.extend(b"PK\x01\x02\x14\x00");
        list.extend(&same);
        list.extend([0; 10]);
        list.extend(at.to_le_bytes());
        list.extend(name.as_bytes());
    }
    let (at, count) = (out.len() as u32, files.len() as u16);
    out.extend(&list);
    out.extend(b"PK\x05\x06\0\0\0\0");
    out.extend(count.to_le_bytes());
    out.extend(count.to_le_bytes());
    out.extend((list.len() as u32).to_le_bytes());
    out.extend(at.to_le_bytes());
    out.extend([0, 0]);
    out
}

/// Answers like GitHub: `latest.json` offers version 99 with a checksum that doesn't fit its zip.
fn server() -> (String, Arc<AtomicUsize>) {
    let listener = TcpListener::bind("127.0.0.1:0").unwrap();
    let at = format!("http://{}", listener.local_addr().unwrap());
    let asked = Arc::new(AtomicUsize::new(0));
    let count = asked.clone();
    std::thread::spawn(move || {
        for s in listener.incoming() {
            let Ok(mut s) = s else { continue };
            let mut request = [0; 4096];
            let n = s.read(&mut request).unwrap_or(0);
            let latest = String::from_utf8_lossy(&request[..n]).contains("latest.json");
            count.fetch_add(latest as usize, Ordering::SeqCst);
            let body = if latest {
                let sum = "0".repeat(64);
                format!(
                    r#"{{"version":"99.0.0","notes":"New","zip":"Flatline-Rust-99.0.0-portable.zip","sha256":"{sum}"}}"#
                )
            } else {
                "not the promised file".into()
            };
            let head = format!("HTTP/1.1 200 OK\r\nContent-Length: {}\r\nConnection: close\r\n\r\n", body.len());
            _ = s.write_all((head + &body).as_bytes());
        }
    });
    (at, asked)
}

#[test]
fn updates_are_checked_once_a_day_and_a_damaged_one_changes_nothing() {
    let _alone = alone();
    let dir = folder("update");
    let (at, asked) = server();
    let env = [
        ("APPKIT_TEST_UPDATE_SERVER", at.as_str()),
        ("APPKIT_TEST_AUTO_CHECK_DELAY_MS", "100"),
        ("FLATLINE_TEST_OPEN", "settings/about"),
    ];
    let app = App::start(&dir, &env);
    wait("the check at the start", || (asked.load(Ordering::SeqCst) > 0).then_some(()));
    sleep(Duration::from_millis(1000));
    let before = files(&dir);
    // It only says so. The button then downloads, and the checksum doesn't fit.
    app.press(UPDATE);
    sleep(Duration::from_millis(2000));
    assert!(shown(app.main()), "it goes on running");
    assert_eq!(app.query(query::CLIPPED), 0);
    assert_eq!(files(&dir), before);
    app.exit();

    // The same day: no second check.
    let n = asked.load(Ordering::SeqCst);
    let app = App::start(&dir, &env);
    sleep(Duration::from_millis(1500));
    assert_eq!(asked.load(Ordering::SeqCst), n);
    app.exit();
    fs::remove_dir_all(dir.parent().unwrap()).unwrap();
}

#[test]
fn a_downloaded_zip_is_installed_and_settings_and_own_files_stay() {
    let _alone = alone();
    let dir = folder("zip");
    let top = dir.parent().unwrap().to_path_buf();
    let exe = fs::read(built()).unwrap();
    let new = zip(&[
        ("Flatline-Rust/Flatline-Rust.exe", &exe),
        ("Flatline-Rust/README.txt", b"Flatline, the new one"),
        ("Flatline-Rust/my notes.txt", b"from the zip"),
    ]);
    let file = top.join("new.zip");
    fs::write(&file, new).unwrap();
    fs::write(dir.join("my notes.txt"), "mine").unwrap();
    let pick = file.to_string_lossy().into_owned();
    let mut app = App::start(&dir, &[("APPKIT_TEST_PICK", &pick), ("FLATLINE_TEST_OPEN", "settings/about")]);
    let settings = app.settings();
    answer(app.ask(FROM_ZIP), OK);
    assert!(wait("the old one to end", || app.child.try_wait().unwrap()).success());
    wait("the new one", || window("Flatline-Rust.Main").filter(|h| shown(*h)));
    assert_eq!(fs::read(dir.join("README.txt")).unwrap(), b"Flatline, the new one");
    assert_eq!(fs::read(dir.join("my notes.txt")).unwrap(), b"mine");
    assert_eq!(app.settings(), settings);
    send(window("Flatline-Rust.Tray").unwrap(), WM_COMMAND, CMD_EXIT as usize);
    wait("its windows to go", || window("Flatline-Rust.Tray").is_none().then_some(()));
    wait("the folder to be free", || fs::remove_dir_all(&top).ok());
}
