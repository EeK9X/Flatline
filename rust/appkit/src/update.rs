//! Updates from a public GitHub repo: looks for a newer version, downloads it, checks it, and swaps the files.
//!
//! Nothing is installed unless its SHA-256 matches, the whole zip is good and the new exe has the promised version.
//! Files are swapped by renaming; when one step fails, all of it is undone and the old version goes on.

use std::fs;
use std::io;
use std::path::{Path, PathBuf};
use std::sync::atomic::{AtomicBool, Ordering::Relaxed};
use std::sync::{Arc, Mutex, MutexGuard};
use std::time::Duration;

use windows::Win32::Foundation::HWND;

use crate::canvas::{Font, LEFT};
use crate::dialog::{self, Dialog};
use crate::fsx::ReadError;
use crate::geom::{Rect, rect};
use crate::json::Json;
use crate::net::{self, NetError};
use crate::portable::Home;
use crate::settings::split_line;
use crate::ui::{Id, Kind, RESERVED_IDS, Ui};
use crate::version;
use crate::window::{Host, Sender};
use crate::zip::{self, Limits};
use crate::{AppInfo, fsx, sys};

/// Name of the work folder until 0.4.8. Another program that shares `Data` may have one too.
const EARLIER_FOLDER: &str = "update";
/// Work folder inside `Data`: `new` holds the files to install, `old` the ones they replaced.
fn work_folder(info: &AppInfo, data: &Path) -> PathBuf {
    data.join(format!("{} update", info.id))
}
/// File in `Data` with the switch and the time of the last check.
pub const FILE: &str = "update.ini";
pub(crate) const MARK: &str = "AutoCheck=";
/// [`crate::window::Event::Posted`] with this: call [`Updater::changed`].
pub const CHANGED: u32 = RESERVED_IDS;

const DAY: u64 = 24 * 60 * 60;
/// The check at the start waits this long, so it never slows the start.
const START_DELAY_MS: u64 = 10_000;
/// Marks a swap that hasn't finished.
const SWAPPING: &str = "swapping";

/// For the app's own tests: `http://127.0.0.1:<port>` instead of GitHub; nothing else is accepted.
const TEST_SERVER: &str = "APPKIT_TEST_UPDATE_SERVER";
const TEST_DELAY: &str = "APPKIT_TEST_AUTO_CHECK_DELAY_MS";
const TEST_NO_AUTO: &str = "APPKIT_TEST_NO_AUTO_CHECK";

/// Set when the app is being removed: a download must not write anything any more.
static STOP: AtomicBool = AtomicBool::new(false);
/// Held while files are written.
static DISK: Mutex<()> = Mutex::new(());

fn lock<T>(m: &Mutex<T>) -> MutexGuard<'_, T> {
    m.lock().unwrap_or_else(|e| e.into_inner())
}

/// Stops a running check or download and waits until it writes no more. Uninstall calls this.
pub fn stop() {
    STOP.store(true, Relaxed);
    drop(lock(&DISK));
}

/// What `latest.json` offers.
#[derive(Clone, Debug, PartialEq)]
pub struct Offer {
    pub version: String,
    pub notes: String,
    zip: String,
    sha256: String,
}

impl Offer {
    /// None unless every part is there and well-formed.
    pub fn parse(text: &str) -> Option<Offer> {
        let j = Json::parse(text).ok()?;
        let get = |k: &str| j.get(k).str().map(str::trim).unwrap_or_default().to_string();
        let o = Offer {
            version: get("version"),
            notes: get("notes"),
            zip: get("zip"),
            sha256: get("sha256").to_lowercase(),
        };
        let name = |b: u8| b.is_ascii_alphanumeric() || matches!(b, b'.' | b'-' | b'_');
        let ok = version::is_valid(&o.version)
            && o.zip.ends_with(".zip")
            && o.zip.len() <= 120
            && !o.zip.starts_with('.')
            && o.zip.bytes().all(name)
            && o.sha256.len() == 64
            && o.sha256.bytes().all(|b| b.is_ascii_hexdigit());
        ok.then_some(o)
    }
}

#[derive(Clone, Debug, Default, PartialEq)]
pub enum State {
    #[default]
    Idle,
    Checking,
    /// This is the newest version.
    Current,
    Available(Offer),
    /// Part of the download that is done, 0 to 1.
    Downloading(f32),
    /// Checked and unpacked; [`Updater::restart`] installs it.
    Ready(String),
    Failed(String),
}

/// Where the worker thread puts what it found.
#[derive(Default)]
struct Shared {
    /// The state, and the number of the job it belongs to: each new one makes the results of earlier ones worthless.
    state: Mutex<(u64, State)>,
}

/// What a worker thread tells the page through.
struct Job {
    number: u64,
    shared: Arc<Shared>,
    sender: Sender,
}

impl Job {
    /// Does nothing when something newer was started since.
    fn put(&self, s: State) {
        let mut now = lock(&self.shared.state);
        if now.0 == self.number && !STOP.load(Relaxed) {
            now.1 = s;
            drop(now);
            self.sender.send(CHANGED, 0);
        }
    }
}

/// What the worker needs of the app.
#[derive(Clone)]
struct Place {
    info: &'static AppInfo,
    dir: PathBuf,
    data: PathBuf,
    /// Name of the running exe, which the user may have changed.
    exe: String,
}

impl Place {
    fn work(&self) -> PathBuf {
        work_folder(self.info, &self.data)
    }
}

pub struct Updater {
    at: Place,
    shared: Arc<Shared>,
    sender: Sender,
    daily: bool,
    /// The user asked to install: go on without another click.
    install: bool,
    /// The user wanted the offered version, so a failure is shown at the top of the window too.
    wanted: bool,
    /// Answer with a notification, because the user asked from the tray menu.
    notify: bool,
}

impl Updater {
    /// Also starts the daily check, when it is on and due.
    pub fn new(host: &Host, home: &Home) -> Updater {
        let at = Place { info: home.info, dir: home.dir.clone(), data: home.data.clone(), exe: home.exe_name() };
        let notes = Notes::read(&at.data);
        let up = Updater {
            at,
            shared: Arc::default(),
            sender: host.sender(),
            daily: notes.daily,
            install: false,
            wanted: false,
            notify: false,
        };
        if notes.due(sys::unix_now()) && std::env::var_os(TEST_NO_AUTO).is_none() {
            let wait = std::env::var(TEST_DELAY).ok().and_then(|v| v.parse().ok()).unwrap_or(START_DELAY_MS);
            up.work(State::Idle, move |at, job| {
                std::thread::sleep(Duration::from_millis(wait));
                // The user was faster.
                if lock(&job.shared.state).0 != job.number {
                    return None;
                }
                // Silent when it fails.
                check(at).ok().filter(|s| matches!(s, State::Available(_) | State::Current))
            });
        }
        up
    }

    pub fn state(&self) -> State {
        lock(&self.shared.state).1.clone()
    }
    fn set(&self, s: State) {
        self.next(s);
    }
    /// The same for a job that starts: its number.
    fn next(&self, s: State) -> u64 {
        let mut now = lock(&self.shared.state);
        *now = (now.0 + 1, s);
        self.sender.send(CHANGED, 0);
        now.0
    }
    fn busy(&self) -> bool {
        matches!(self.state(), State::Checking | State::Downloading(_))
    }
    /// The version to tell the user about, for the dot on About and the button at the top.
    pub fn news(&self) -> Option<String> {
        match self.state() {
            State::Available(o) => Some(o.version),
            State::Ready(v) => Some(v),
            _ => None,
        }
    }

    /// Runs `f` on its own thread; its result becomes the state.
    fn work(&self, now: State, f: impl FnOnce(&Place, &Job) -> Option<State> + Send + 'static) {
        let job = Job { number: self.next(now), shared: self.shared.clone(), sender: self.sender };
        let at = self.at.clone();
        let run = move || {
            if let Some(s) = f(&at, &job) {
                job.put(s);
            }
        };
        if std::thread::Builder::new().spawn(run).is_err() {
            self.set(State::Failed("Windows couldn't start the check. Try again.".into()));
        }
    }

    pub fn check(&mut self) {
        if !self.busy() {
            self.work(State::Checking, |at, _| Some(check(at).unwrap_or_else(State::Failed)));
        }
    }
    /// The same from the tray menu: the answer comes as a notification.
    pub fn check_and_notify(&mut self) {
        self.notify = true;
        self.check();
    }

    /// Downloads the offered version; [`Updater::changed`] says when it is ready.
    pub fn install(&mut self) {
        if let State::Available(o) = self.state() {
            self.install = true;
            self.wanted = true;
            self.work(State::Downloading(0.0), move |at, job| {
                Some(download(at, &o, job).unwrap_or_else(State::Failed))
            });
        }
    }

    /// Installs a zip the user picks. It has no checksum to compare, so the user is asked.
    pub fn pick_zip(&mut self, owner: Option<HWND>) {
        if self.busy() {
            return;
        }
        let title = format!("Choose a {} zip", self.at.info.name);
        let Some(file) = sys::pick_file(owner, &title, "Zip files", "*.zip") else { return };
        let got = match fsx::read_limited(&file, LIMITS.zip_bytes) {
            Ok(z) => stage(&self.at, &z, None),
            Err(_) => Err("Couldn't read that file.".to_string()),
        };
        match got {
            Ok(v) => {
                let text =
                    format!("You have version {}. Settings are kept.\n\n{}", self.at.info.version, file.display());
                let ask = Dialog::new(self.at.info.name, &format!("Install version {v}?"), &text)
                    .button(dialog::CANCEL, "Cancel", Kind::Normal)
                    .button(dialog::OK, "Install and restart", Kind::Primary);
                if ask.show(owner).id == dialog::OK {
                    self.install = true;
                    self.set(State::Ready(v));
                } else {
                    fsx::remove_work_folder(&self.at.work());
                    // What was downloaded before is gone with it.
                    self.set(State::Idle);
                }
            }
            Err(why) => self.set(State::Failed(why)),
        }
    }

    /// Call for [`CHANGED`]. True when an update the user asked for is ready: save what is open, then call
    /// [`Updater::restart`]. That ends the app at once: when it is in the middle of a job, wait for the end of it.
    pub fn changed(&mut self, host: &Host) -> bool {
        host.repaint();
        let s = self.state();
        if matches!(s, State::Checking | State::Downloading(_) | State::Idle) {
            return false;
        }
        let name = self.at.info.name;
        if std::mem::take(&mut self.notify) {
            match &s {
                State::Available(o) => {
                    let text = format!("Version {} is available. Open {name} to install it.", o.version);
                    host.notify("Update available", &text);
                }
                State::Current => host.notify(&format!("{name} is up to date"), self.at.info.version),
                State::Failed(why) => host.notify("Couldn't check for updates", why),
                _ => {}
            }
        }
        std::mem::take(&mut self.install) && matches!(s, State::Ready(_))
    }

    /// Swaps the files, starts the new version and ends this one. When that fails, everything stays as it was.
    pub fn restart(&mut self, host: &Host) {
        if !matches!(self.state(), State::Ready(_)) {
            return;
        }
        let (work, exe) = (self.at.work(), self.at.info.exe());
        let swap = Swap::new(&self.at.dir, &work, &exe, &self.at.exe);
        let done = swap.run(|name| may_replace(self.at.info, &self.at.dir, name)).and_then(|()| {
            let exe = self.at.dir.join(&self.at.exe);
            let new = sys::start(&exe, "/updated", &[], false, Some(&self.at.dir));
            new.and_then(keeps_running).inspect_err(|_| swap.undo())
        });
        match done {
            Ok(()) => host.exit(),
            Err(e) => self.set(State::Failed(format!("Couldn't replace the files, so nothing was changed. {e}"))),
        }
    }

    pub fn daily(&self) -> bool {
        self.daily
    }
    pub fn set_daily(&mut self, on: bool) {
        if Notes::change(&self.at.data, |n| n.daily = on) {
            self.daily = on;
        }
    }
}

/// Finishes or undoes what an update left behind. Called at every start, before the settings are read.
/// `exe`: name of the running exe.
pub(crate) fn clean_up(info: &AppInfo, dir: &Path, data: &Path, exe: &str) {
    for work in work_folders(info, data) {
        clean_up_one(info, dir, &work, exe);
    }
}

/// The work folders that are there and this app's: an earlier version's holds the app's exe.
pub(crate) fn work_folders(info: &AppInfo, data: &Path) -> Vec<PathBuf> {
    let earlier = data.join(EARLIER_FOLDER);
    let parts = std::iter::once("new".into()).chain((0..100).map(|n| format!("old{n}")));
    let ours = !fsx::is_link(&earlier) && parts.into_iter().any(|p| earlier.join(p).join(info.exe()).is_file());
    let mut out = vec![work_folder(info, data)];
    out.extend(ours.then_some(earlier));
    out.retain(|w| fs::symlink_metadata(w).is_ok() && !fsx::is_link(w));
    out
}

fn clean_up_one(info: &AppInfo, dir: &Path, work: &Path, exe: &str) {
    // The exe goes last. If it wasn't swapped yet, the PC went off in the middle: bring the other files back.
    if let Some(old) = fs::read_to_string(work.join(SWAPPING)).ok().and_then(|t| Some(t.lines().next()?.to_string()))
        && old.starts_with("old")
        && !work.join(&old).join(info.exe()).is_file()
    {
        Swap { dir, work, exe: &info.exe(), here: exe, old }.undo();
    }
    fsx::remove_work_folder(work);
}

// ---- the switch and the time of the last check ----

/// Whether [`FILE`] in `data` is this app's or not there. Another program that shares the folder may have an
/// `update.ini` too; one with nothing but the two lines written here is ours.
pub(crate) fn is_own_file(data: &Path) -> bool {
    let file = data.join(FILE);
    fsx::is_own(&file, MARK)
        && fsx::read_limited(&file, 4096).map_or(!file.exists(), |b| {
            let text = fsx::decode_text(&b);
            let known = |l: &str| split_line(l).is_some_and(|(k, _)| matches!(k, "AutoCheck" | "LastCheck"));
            text.lines().all(|l| l.trim_matches(['\0', ' ']).is_empty() || known(l))
        })
}

#[derive(Debug, PartialEq)]
struct Notes {
    daily: bool,
    last: u64,
}

impl Notes {
    fn read(data: &Path) -> Notes {
        // Another program's: the time can't be noted, so no checks by itself.
        Notes::load(data).unwrap_or(Notes { daily: false, last: 0 })
    }
    /// None: another program's, or it can't be read now.
    fn load(data: &Path) -> Option<Notes> {
        let text = match fsx::read_limited(&data.join(FILE), 64 << 10) {
            _ if !is_own_file(data) => return None,
            Ok(b) => fsx::decode_text(&b),
            Err(ReadError::Missing) => String::new(),
            Err(_) => return None,
        };
        let get = |k: &str| text.lines().filter_map(split_line).rfind(|l| l.0 == k).map(|l| l.1);
        let last = get("LastCheck").and_then(|v| v.parse().ok()).unwrap_or(0);
        Some(Notes { daily: get("AutoCheck") != Some("0"), last })
    }
    /// The switch is changed by the page and the time by the check, maybe at the same moment.
    fn change(data: &Path, f: impl FnOnce(&mut Notes)) -> bool {
        static ONE: Mutex<()> = Mutex::new(());
        let _one = lock(&ONE);
        Notes::load(data).is_some_and(|mut n| {
            f(&mut n);
            n.write(data)
        })
    }
    fn write(&self, data: &Path) -> bool {
        let text = format!("{MARK}{}\r\nLastCheck={}\r\n", self.daily as u8, self.last);
        is_own_file(data) && fsx::write_replace(&data.join(FILE), text.as_bytes()).is_ok()
    }
    /// A time in the future (the clock was wrong once) counts as long ago.
    fn due(&self, now: u64) -> bool {
        self.daily && (self.last > now || now - self.last >= DAY)
    }
}

// ---- on the worker thread ----

const LIMITS: Limits = Limits { zip_bytes: 200 << 20, file_bytes: 200 << 20, total_bytes: 400 << 20, files: 500 };

fn test_server() -> Option<String> {
    std::env::var(TEST_SERVER).ok().filter(|s| s.starts_with("http://127.0.0.1:"))
}

/// The new version waits for this one to end, so one that is gone within a second couldn't start.
fn keeps_running(mut new: std::process::Child) -> io::Result<()> {
    for _ in 0..10 {
        std::thread::sleep(std::time::Duration::from_millis(100));
        if let Some(end) = new.try_wait()? {
            return Err(io::Error::other(format!("The new version closed right away ({end}).")));
        }
    }
    Ok(())
}

/// Tries GitHub's API and its plain file server, `api_first` or the other way round. The API is always up to date but
/// limits requests per hour; the file server may lag some minutes.
fn fetch(
    info: &AppInfo,
    file: &str,
    api_first: bool,
    max: usize,
    progress: &mut dyn FnMut(usize, Option<usize>),
) -> Result<Vec<u8>, NetError> {
    let (repo, branch) = (info.update_repo, info.update_branch);
    let mut urls = match test_server() {
        Some(s) => [format!("{s}/api/{file}"), format!("{s}/raw/{file}")],
        None => [
            format!("https://api.github.com/repos/{repo}/contents/{file}?ref={branch}"),
            format!("https://raw.githubusercontent.com/{repo}/{branch}/{file}"),
        ],
    };
    if !api_first {
        urls.reverse();
    }
    let agent = format!("{}/{}", info.id, info.version);
    let mut get =
        |url: &str| net::get(&agent, url, "Accept: application/vnd.github.raw+json\r\n", max, &STOP, progress);
    match get(&urls[0]) {
        // Some networks block one of the two.
        Err(first @ (NetError::Status(_) | NetError::NoAnswer(_))) => get(&urls[1]).map_err(|e| {
            // "Too many requests" says more than what the second one answered.
            if matches!(first, NetError::Status(403 | 429)) { first } else { e }
        }),
        r => r,
    }
}

fn in_words(e: NetError) -> String {
    match e {
        NetError::Status(403 | 429) => "GitHub is limiting requests right now. Try again in an hour.".into(),
        NetError::Status(404) => "No update information found on GitHub. Try again later.".into(),
        NetError::Status(n) => format!("GitHub answered with error {n}. Try again later."),
        NetError::NoAnswer(n) => format!("Couldn't reach GitHub. Check your internet connection. (Error {n})"),
        NetError::TooLarge => "The answer from GitHub is too large. Nothing was installed.".into(),
        NetError::Stopped | NetError::BadAddress => "Stopped.".into(),
    }
}

fn check(at: &Place) -> Result<State, String> {
    let got = fetch(at.info, "latest.json", true, 256 << 10, &mut |_, _| {});
    if !matches!(got, Err(NetError::NoAnswer(_) | NetError::Stopped)) {
        let _disk = lock(&DISK);
        if !STOP.load(Relaxed) {
            Notes::change(&at.data, |n| n.last = sys::unix_now());
        }
    }
    let text = fsx::decode_text(&got.map_err(in_words)?);
    let offer = Offer::parse(&text).ok_or("The update information on GitHub is damaged. Try again later.")?;
    Ok(if version::is_newer(&offer.version, at.info.version) { State::Available(offer) } else { State::Current })
}

fn download(at: &Place, o: &Offer, job: &Job) -> Result<State, String> {
    let mut shown = 0;
    let z = fetch(at.info, &o.zip, false, LIMITS.zip_bytes, &mut |n, of| {
        let part = of.map_or(0.0, |of| n as f32 / of.max(1) as f32);
        if (part * 100.0) as u32 > shown {
            shown = (part * 100.0) as u32;
            job.put(State::Downloading(part));
        }
    })
    .map_err(|e| match e {
        NetError::Status(404) => "A newer version has just replaced this one. Check again in 5 minutes.".into(),
        e => in_words(e),
    })?;
    if sys::sha256(&z).as_deref() != Some(o.sha256.as_str()) {
        return Err("The download was damaged, so nothing was installed. Try again.".into());
    }
    stage(at, &z, Some(&o.version)).map(State::Ready)
}

/// Checks the whole zip, then unpacks it into the work folder. Returns the version of the exe in it.
fn stage(at: &Place, z: &[u8], promised: Option<&str>) -> Result<String, String> {
    let bad = |why: &str| format!("This zip can't be used: {why}. Nothing was installed.");
    let mut files = zip::read(z, LIMITS).map_err(|e| format!("{e} Nothing was installed."))?;
    let exe = at.info.exe();
    // The files stand in one folder of the zip, or at its top.
    let top = files.iter().find_map(|f| match f.name.rsplit_once('/') {
        Some((dir, n)) if n.eq_ignore_ascii_case(&exe) && !dir.contains('/') => Some(format!("{dir}/")),
        None if f.name.eq_ignore_ascii_case(&exe) => Some(String::new()),
        _ => None,
    });
    let top = top.ok_or_else(|| bad(&format!("{exe} is not in it")))?;
    files.retain_mut(|f| match f.name.strip_prefix(&top) {
        // Settings are never part of an update.
        Some(n) if !n.is_empty() && !n.get(..5).is_some_and(|d| d.eq_ignore_ascii_case("Data/")) => {
            f.name = n.to_string();
            true
        }
        _ => false,
    });

    let _disk = lock(&DISK);
    if STOP.load(Relaxed) {
        return Err(String::new());
    }
    let work = at.work();
    fsx::remove_work_folder(&work);
    let new = work.join("new");
    let written = fs::create_dir_all(&new).and_then(|()| {
        for f in &files {
            let to = new.join(f.name.replace('/', "\\"));
            fs::create_dir_all(to.parent().unwrap_or(&new))?;
            fsx::write_replace(&to, &f.data)?;
        }
        Ok(())
    });
    let result = match written {
        Err(e) => Err(format!("Couldn't unpack the update. {e}")),
        Ok(()) => match sys::exe_version(&new.join(&exe)) {
            Some(v) if promised.is_none_or(|p| version::parts(p) == version::parts(&v)) => Ok(v),
            Some(v) => Err(bad(&format!("it holds version {v}"))),
            None => Err(bad(&format!("{exe} in it is not a program"))),
        },
    };
    if result.is_err() {
        fsx::remove_work_folder(&work);
    }
    result
}

// ---- swapping the files ----

/// Another program's or the user's file with the same name stays; the update goes on without that file.
fn may_replace(info: &AppInfo, dir: &Path, name: &str) -> bool {
    let file = dir.join(name);
    let ours = info.shipped.iter().find(|s| s.0.replace('/', "\\").eq_ignore_ascii_case(name));
    name.eq_ignore_ascii_case(&info.exe())
        || fs::symlink_metadata(&file).is_err()
        || ours.is_some_and(|s| s.1.is_empty() || fsx::holds_text(&file, s.1))
}

struct Swap<'a> {
    dir: &'a Path,
    work: &'a Path,
    exe: &'a str,
    /// The exe's name in `dir`: the user may have renamed it.
    here: &'a str,
    /// Part of the work folder for the replaced files.
    old: String,
}

impl<'a> Swap<'a> {
    /// A program that replaced earlier may still be in use in `old`: then the next free name.
    fn new(dir: &'a Path, work: &'a Path, exe: &'a str, here: &'a str) -> Self {
        let free = |n: &String| fs::symlink_metadata(work.join(n)).is_err();
        let old = (0..100).map(|i| format!("old{i}")).find(free).unwrap_or("old".into());
        Swap { dir, work, exe, here, old }
    }

    /// Where a file of the update belongs.
    fn target(&self, name: &str) -> PathBuf {
        self.dir.join(if name.eq_ignore_ascii_case(self.exe) { self.here } else { name })
    }

    /// Files in a part of the work folder, as relative names; the app's exe last.
    fn files(&self, part: &str) -> Vec<String> {
        fn walk(dir: &Path, lead: &str, out: &mut Vec<String>) {
            for e in fs::read_dir(dir).into_iter().flatten().map_while(Result::ok) {
                let Ok(name) = e.file_name().into_string() else { continue };
                if e.file_type().is_ok_and(|t| t.is_dir()) {
                    walk(&e.path(), &format!("{lead}{name}\\"), out);
                } else if e.file_type().is_ok_and(|t| t.is_file()) {
                    out.push(format!("{lead}{name}"));
                }
            }
        }
        let mut out = Vec::new();
        walk(&self.work.join(part), "", &mut out);
        out.sort_by_key(|n| (n.eq_ignore_ascii_case(self.exe), n.clone()));
        out
    }

    fn run(&self, replace: impl Fn(&str) -> bool) -> std::io::Result<()> {
        // Someone, such as an antivirus, may have taken it away since it was unpacked.
        if !self.work.join("new").join(self.exe).is_file() {
            return Err(std::io::Error::other("The unpacked update is gone. Check for updates again."));
        }
        let old = self.work.join(&self.old);
        fs::create_dir_all(&old)?;
        let files: Vec<String> = self.files("new").into_iter().filter(|n| replace(n)).collect();
        // For `undo`, also after a power cut: where the replaced files go, and which ones weren't there before.
        let mut note = self.old.clone();
        for name in files.iter().filter(|n| fs::symlink_metadata(self.target(n)).is_err()) {
            note += &format!("\n{name}");
        }
        fsx::write_replace(&self.work.join(SWAPPING), note.as_bytes())?;
        for name in &files {
            if let Err(e) = self.one(name, &old) {
                self.undo();
                return Err(e);
            }
        }
        // The note stays for `undo`. The next start sees that the exe is new and only cleans up.
        Ok(())
    }

    fn one(&self, name: &str, old: &Path) -> std::io::Result<()> {
        let (from, to, keep) = (self.work.join("new").join(name), self.target(name), old.join(name));
        if let Some(sub) = Path::new(name).parent().filter(|p| !p.as_os_str().is_empty()) {
            if fsx::is_link(&self.dir.join(sub)) {
                return Err(std::io::Error::other(format!("{} is a link", sub.display())));
            }
            fs::create_dir_all(self.dir.join(sub))?;
            fs::create_dir_all(old.join(sub))?;
        }
        if fs::symlink_metadata(&to).is_ok() {
            fs::rename(&to, &keep)?;
        }
        fs::rename(&from, &to)
    }

    /// Puts the replaced files back and takes away the ones that weren't there.
    fn undo(&self) {
        let note = fs::read_to_string(self.work.join(SWAPPING)).unwrap_or_default();
        for name in note.lines().skip(1) {
            let plain = Path::new(name).components().all(|c| matches!(c, std::path::Component::Normal(_)));
            // Still in `new`: it never got to its place.
            if plain && fs::symlink_metadata(self.work.join("new").join(name)).is_err() {
                _ = fsx::delete_file(&self.target(name));
                Path::new(name).parent().map(|p| fsx::remove_if_empty(&self.dir.join(p)));
            }
        }
        let old = self.work.join(&self.old);
        for name in self.files(&self.old) {
            let to = self.target(&name);
            if fs::symlink_metadata(&to).is_ok() {
                _ = fs::rename(&to, self.work.join("new").join(&name));
            }
            _ = fs::rename(old.join(&name), &to);
        }
        _ = fsx::delete_file(&self.work.join(SWAPPING));
    }
}

// ---- on the page ----

/// Height of [`row`].
pub const UPDATE_ROW_H: f32 = 96.0;

/// The updates part of an options page: what is known, the two buttons and the daily switch. Uses `id` to `id + 3`.
pub fn row(ui: &mut Ui, id: Id, r: Rect, up: &mut Updater) {
    const BUTTON_W: f32 = 192.0;
    let p = ui.colors();
    let s = up.state();
    let busy = up.busy();
    let info = up.at.info;
    let (line, ink) = match &s {
        State::Idle if up.daily => ("Checks GitHub once a day, when the app starts.".into(), p.text2),
        State::Idle => ("Checks GitHub only when you select the button.".into(), p.text2),
        State::Checking => ("Checking...".into(), p.text2),
        State::Current => (format!("You have the latest version ({}).", info.version), p.success),
        State::Available(o) => (format!("{} is ready to install. You have {}.", o.version, info.version), p.text),
        State::Downloading(n) if *n > 0.0 => (format!("Downloading the update... {:.0}%", n * 100.0), p.text2),
        State::Downloading(_) => ("Downloading the update...".into(), p.text2),
        State::Ready(v) => (format!("{v} is downloaded. Restart to install it. Settings are kept."), p.text),
        State::Failed(why) => (why.clone(), p.warning),
    };
    let t = rect(r.x + 16.0, r.y + 8.0, r.w - 40.0 - BUTTON_W, 20.0);
    ui.text("Updates", t, Font::Bold, p.text, LEFT);
    let h = ui.paragraph(&line, rect(t.x, t.y + 21.0, t.w, 34.0), Font::Small, ink);
    if let State::Available(o) = &s
        && !o.notes.is_empty()
        && ui.link(id + 3, t.x, t.y + 21.0 + h, "What's new", Font::Small).0
    {
        dialog::info(ui.host().main_window(), info.name, &format!("What's new in {}", o.version), &o.notes);
    }

    let b = rect(r.right() - 16.0 - BUTTON_W, r.y + 8.0, BUTTON_W, 32.0);
    let (label, kind) = match &s {
        State::Checking => ("Checking...", Kind::Normal),
        State::Downloading(_) => ("Downloading...", Kind::Normal),
        State::Available(_) => ("Update now", Kind::Primary),
        State::Ready(_) => ("Restart and install", Kind::Primary),
        _ => ("Check for updates", Kind::Normal),
    };
    if ui.enabled(!busy, |ui| ui.button(id, b, label, kind)) {
        go(up, ui.host());
    }
    ui.tip(match &s {
        State::Available(_) | State::Ready(_) => "Installs it and restarts the app. Your settings are kept.",
        _ => "Asks GitHub for a newer version. Nothing is sent about you or your PC.",
    });
    if ui.enabled(!busy, |ui| ui.button(id + 1, b.moved(0.0, 40.0), "Install from .zip file...", Kind::Normal)) {
        up.pick_zip(ui.host().main_window());
    }
    ui.tip("Installs a zip of this app you downloaded yourself. Your settings are kept.");
    if ui.check(id + 2, rect(t.x, r.y + 66.0, t.w, 24.0), "Check for updates once a day", Some(up.daily)) {
        up.set_daily(!up.daily);
    }
    ui.tip(
        "When the app starts, it asks GitHub once a day whether there is a newer version. It never installs by itself.",
    );
}

/// A button for the top of the window that shows only when there is a new version, while it downloads and when that
/// failed. Uses `id`. Returns its width.
pub fn pill(ui: &mut Ui, id: Id, x: f32, y: f32, up: &mut Updater) -> f32 {
    const WHAT: &str = "Downloads and installs it, then restarts the app. Your settings are kept.";
    let (label, kind, tip) = match up.state() {
        State::Available(o) => (format!("Update {}", o.version), Kind::Primary, WHAT.into()),
        State::Ready(v) => (format!("Update {v}"), Kind::Primary, WHAT.into()),
        State::Downloading(_) => ("Updating...".into(), Kind::Normal, "Downloads the new version.".into()),
        State::Failed(why) if up.wanted => {
            ("Update failed".into(), Kind::Normal, format!("{why} Select to check again."))
        }
        _ => return 0.0,
    };
    let (hit, r) = ui.enabled(!up.busy(), |ui| ui.pill(id, x, y, &label, None, kind));
    ui.tip(&tip);
    if hit {
        go(up, ui.host());
    }
    r.w
}

/// The next step for the button.
fn go(up: &mut Updater, host: &Host) {
    match up.state() {
        State::Available(_) => up.install(),
        State::Ready(_) => {
            up.install = true;
            host.sender().send(CHANGED, 0);
        }
        _ => up.check(),
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::fsx::{test_dir, test_rng};
    use crate::net::test_server as serve;
    use crate::zip::build_stored;

    static INFO: AppInfo = AppInfo {
        name: "Test app",
        id: "Appkit-Test",
        version: "1.0.0",
        settings_file: "settings.ini",
        data_files: &[],
        shipped: &[("README.txt", "Test app readme"), ("lang\\en.txt", "Test language"), ("appkit_test.dll", "")],
        import_from: &[],
        update_repo: "o/r",
        update_branch: "b",
    };

    fn offer(json: &str) -> Option<Offer> {
        Offer::parse(json)
    }
    fn good(sha: &str, version: &str) -> String {
        format!(r#"{{"version":"{version}","notes":"New.","zip":"App-{version}.zip","sha256":"{sha}"}}"#)
    }

    #[test]
    fn offers_must_be_complete() {
        let sha = "a".repeat(64);
        assert_eq!(offer(&good(&sha, "2.0.0")).unwrap().version, "2.0.0");
        assert!(offer(&good("", "2.0.0")).is_none(), "no checksum, no install");
        assert!(offer(&good(&sha[1..], "2.0.0")).is_none());
        assert!(offer(&good(&sha, "../2")).is_none());
        for zip in ["a/b.zip", "..\\x.zip", "x.exe", ".zip", "a b.zip", "?.zip"] {
            assert!(offer(&good(&sha, "2.0.0").replace("App-2.0.0.zip", zip)).is_none(), "{zip}");
        }
        let text = good(&sha, "2.0.0");
        let mut rng = test_rng(4);
        for _ in 0..3000 {
            let mut b = text.clone().into_bytes();
            let at = rng() as usize % b.len();
            b[at] = rng() as u8;
            b.truncate(rng() as usize % (b.len() + 1));
            _ = offer(&String::from_utf8_lossy(&b));
        }
    }

    #[test]
    fn the_daily_check() {
        let d = test_dir("daily");
        let n = Notes::read(&d);
        assert_eq!(n, Notes { daily: true, last: 0 });
        assert!(n.due(5 * DAY));
        assert!(Notes { daily: false, last: 5 * DAY }.write(&d));
        assert_eq!(Notes::read(&d), Notes { daily: false, last: 5 * DAY });
        assert!(!Notes { daily: false, last: 0 }.due(5 * DAY));
        assert!(!Notes { daily: true, last: 5 * DAY }.due(6 * DAY - 1));
        assert!(Notes { daily: true, last: 5 * DAY }.due(6 * DAY));
        assert!(Notes { daily: true, last: 9 * DAY }.due(6 * DAY));
        fs::write(d.join(FILE), "AutoCheck=0\r\nLastCheck=99999999999999999999999\r\n").unwrap();
        assert_eq!(Notes::read(&d), Notes { daily: false, last: 0 });
        // Another program's file is neither changed nor deleted, and there is no check at every start.
        for text in ["[Update]\r\nLastCheck=5\r\n", "AutoCheck=1\r\nLastCheck=5\r\nServer=x\r\n"] {
            fs::write(d.join(FILE), text).unwrap();
            assert!(!is_own_file(&d) && !Notes::read(&d).due(5 * DAY));
            assert!(!Notes { daily: true, last: 1 }.write(&d));
            assert_eq!(fs::read_to_string(d.join(FILE)).unwrap(), text);
        }
        // Emptied by a power cut: ours again.
        fs::write(d.join(FILE), [0; 9]).unwrap();
        assert!(Notes { daily: true, last: 1 }.write(&d) && is_own_file(&d));
        // The switch and the time don't undo each other, and a file that is in use keeps both.
        assert!(Notes::change(&d, |n| n.daily = false) && Notes::change(&d, |n| n.last = 7));
        assert_eq!(Notes::read(&d), Notes { daily: false, last: 7 });
        use std::os::windows::fs::OpenOptionsExt;
        let held = fs::OpenOptions::new().read(true).share_mode(0).open(d.join(FILE)).unwrap();
        assert!(!Notes::change(&d, |n| n.last = 8));
        drop(held);
        assert_eq!(Notes::read(&d), Notes { daily: false, last: 7 });
    }

    fn put(dir: &Path, files: &[(&str, &str)]) {
        for (n, t) in files {
            let p = dir.join(n);
            fs::create_dir_all(p.parent().unwrap()).unwrap();
            fs::write(p, t).unwrap();
        }
    }
    fn text(p: PathBuf) -> String {
        fs::read_to_string(p).unwrap_or_default()
    }

    fn swap<'a>(d: &'a Path, work: &'a Path) -> Swap<'a> {
        Swap::new(d, work, "Appkit-Test.exe", "Appkit-Test.exe")
    }

    /// An app folder and an unpacked update.
    fn rig(name: &str) -> (PathBuf, PathBuf) {
        let d = test_dir(name);
        let work = work_folder(&INFO, &d.join("Data"));
        put(
            &d,
            &[("Appkit-Test.exe", "old"), ("README.txt", "Test app readme 1"), ("NOTES.txt", "user"), ("Data\\s", "s")],
        );
        put(
            &work.join("new"),
            &[
                ("Appkit-Test.exe", "new"),
                ("README.txt", "Test app readme 2"),
                ("NOTES.txt", "x"),
                ("lang\\en.txt", "y"),
            ],
        );
        (d, work)
    }

    #[test]
    fn swaps_its_own_files_only() {
        let (d, work) = rig("swap");
        let s = swap(&d, &work);
        s.run(|n| may_replace(&INFO, &d, n)).unwrap();
        assert_eq!(text(d.join("Appkit-Test.exe")), "new");
        assert_eq!(text(d.join("README.txt")), "Test app readme 2");
        assert_eq!(text(d.join("lang\\en.txt")), "y");
        assert_eq!(text(d.join("NOTES.txt")), "user");
        assert_eq!(text(d.join("Data\\s")), "s");
        clean_up(&INFO, &d, &d.join("Data"), "Appkit-Test.exe");
        assert!(!work.exists());
        assert_eq!(text(d.join("Appkit-Test.exe")), "new");
    }

    #[test]
    fn an_exe_with_another_name_keeps_it() {
        let (d, work) = rig("swap-renamed");
        fs::rename(d.join("Appkit-Test.exe"), d.join("My mouse.exe")).unwrap();
        let s = Swap { here: "My mouse.exe", ..swap(&d, &work) };
        s.run(|n| may_replace(&INFO, &d, n)).unwrap();
        assert_eq!(text(d.join("My mouse.exe")), "new");
        assert!(!d.join("Appkit-Test.exe").exists());
        s.undo();
        assert_eq!(text(d.join("My mouse.exe")), "old");
    }

    #[test]
    fn a_users_readme_stays() {
        let (d, work) = rig("swap-readme");
        put(&d, &[("README.txt", "my own notes")]);
        swap(&d, &work).run(|n| may_replace(&INFO, &d, n)).unwrap();
        assert_eq!(text(d.join("README.txt")), "my own notes");
    }

    #[test]
    fn a_library_a_game_still_uses_is_moved_aside() {
        use std::os::windows::fs::OpenOptionsExt;
        let (d, work) = rig("swap-used");
        put(&d, &[("appkit_test.dll", "old")]);
        put(&work.join("new"), &[("appkit_test.dll", "new")]);
        // As Windows holds a loaded DLL: it can be renamed, not deleted.
        let held = fs::OpenOptions::new().read(true).share_mode(1 | 4).open(d.join("appkit_test.dll")).unwrap();
        swap(&d, &work).run(|n| may_replace(&INFO, &d, n)).unwrap();
        assert_eq!(text(d.join("appkit_test.dll")), "new");
        // The next update finds what is left of this one, and goes on.
        put(&work.join("new"), &[("appkit_test.dll", "newer"), ("Appkit-Test.exe", "newer")]);
        assert_eq!(swap(&d, &work).old, "old1");
        swap(&d, &work).run(|n| may_replace(&INFO, &d, n)).unwrap();
        assert_eq!(text(d.join("appkit_test.dll")), "newer");
        drop(held);
        clean_up(&INFO, &d, &d.join("Data"), "Appkit-Test.exe");
        assert!(!work.exists());
    }

    #[test]
    fn a_failed_swap_changes_nothing() {
        use std::os::windows::fs::OpenOptionsExt;
        let (d, work) = rig("swap-fail");
        // Open without sharing: it can't be renamed.
        let held = fs::OpenOptions::new().read(true).share_mode(0).open(d.join("Appkit-Test.exe")).unwrap();
        let r = swap(&d, &work).run(|n| n == "README.txt" || n.ends_with(".exe"));
        drop(held);
        assert!(r.is_err());
        assert_eq!(text(d.join("Appkit-Test.exe")), "old");
        assert_eq!(text(d.join("README.txt")), "Test app readme 1");
    }

    #[test]
    fn undone_updates_leave_no_new_files() {
        // The new version is in place but doesn't start; then the same with a power cut before the exe.
        for cut in [false, true] {
            let (d, work) = rig("swap-new-files");
            put(&d, &[("lang\\mine.txt", "user")]);
            put(&work.join("new"), &[("more\\b.txt", "b")]);
            let s = swap(&d, &work);
            s.run(|n| may_replace(&INFO, &d, n)).unwrap();
            assert!(d.join("lang\\en.txt").is_file() && d.join("more\\b.txt").is_file());
            if cut {
                fs::rename(d.join("Appkit-Test.exe"), work.join("new\\Appkit-Test.exe")).unwrap();
                fs::rename(work.join("old0\\Appkit-Test.exe"), d.join("Appkit-Test.exe")).unwrap();
                clean_up(&INFO, &d, &d.join("Data"), "Appkit-Test.exe");
            } else {
                s.undo();
            }
            assert_eq!(text(d.join("Appkit-Test.exe")), "old");
            assert_eq!(text(d.join("README.txt")), "Test app readme 1");
            assert!(!d.join("lang\\en.txt").exists() && !d.join("more").exists());
            assert_eq!(text(d.join("lang\\mine.txt")), "user");
            assert_eq!(text(d.join("NOTES.txt")), "user");
        }
    }

    #[test]
    fn an_unpacked_update_that_is_gone_is_not_installed() {
        let (d, work) = rig("swap-gone");
        fs::remove_file(work.join("new\\Appkit-Test.exe")).unwrap();
        assert!(swap(&d, &work).run(|_| true).is_err());
        assert_eq!(text(d.join("README.txt")), "Test app readme 1");
        fsx::remove_work_folder(&d);
    }

    #[test]
    fn a_new_version_that_ends_at_once_is_noticed() {
        let cmd = sys::system_folder().unwrap().join("cmd.exe");
        let run = |line: &str| sys::start(&cmd, line, &[], true, None).unwrap();
        assert!(keeps_running(run("/d /c exit 3")).is_err());
        assert!(keeps_running(run("/d /c ping -n 4 127.0.0.1 >nul")).is_ok());
    }

    #[test]
    fn a_late_answer_changes_nothing() {
        let at = Place { info: &INFO, dir: PathBuf::new(), data: PathBuf::new(), exe: INFO.exe() };
        let up = Updater {
            at,
            shared: Arc::default(),
            sender: Sender::nobody(),
            daily: true,
            install: false,
            wanted: false,
            notify: false,
        };
        let job = |now| Job { number: up.next(now), shared: up.shared.clone(), sender: up.sender };
        let daily = job(State::Idle);
        let download = job(State::Downloading(0.0));
        daily.put(State::Current);
        assert_eq!(up.state(), State::Downloading(0.0));
        download.put(State::Ready("2".into()));
        assert_eq!(up.state(), State::Ready("2".into()));
    }

    #[test]
    fn a_power_cut_in_the_middle_is_undone_at_the_next_start() {
        let (d, work) = rig("swap-cut");
        let old = work.join("old0");
        fs::create_dir_all(&old).unwrap();
        fs::write(work.join(SWAPPING), "old0").unwrap();
        Swap { old: "old0".into(), ..swap(&d, &work) }.one("README.txt", &old).unwrap();
        assert_eq!(text(d.join("README.txt")), "Test app readme 2");
        clean_up(&INFO, &d, &d.join("Data"), "Appkit-Test.exe");
        assert_eq!(text(d.join("README.txt")), "Test app readme 1");
        assert_eq!(text(d.join("Appkit-Test.exe")), "old");
        assert!(!work.exists());
    }

    #[test]
    fn an_update_folder_of_another_program_stays() {
        let (d, work) = rig("earlier-folder");
        let data = d.join("Data");
        let earlier = data.join(EARLIER_FOLDER);
        put(&earlier, &[("new\\Theirs.exe", "x"), ("old0\\list.txt", "x")]);
        clean_up(&INFO, &d, &data, "Appkit-Test.exe");
        assert!(
            !work.exists() && earlier.join("new\\Theirs.exe").is_file() && earlier.join("old0\\list.txt").is_file()
        );
        // What the update by an earlier version of this app left goes.
        put(&earlier, &[("old0\\Appkit-Test.exe", "x")]);
        clean_up(&INFO, &d, &data, "Appkit-Test.exe");
        assert!(!earlier.exists() && data.join("s").is_file());
        fsx::remove_work_folder(&d);
    }

    /// One test for everything that needs the server's address, because the environment is shared.
    #[test]
    fn check_and_download() {
        let d = test_dir("download");
        let at = Place { info: &INFO, dir: d.clone(), data: d.join("Data"), exe: INFO.exe() };
        fs::create_dir_all(&at.data).unwrap();
        // A real program with a version: Windows' own. Its version is what the offer must promise.
        let system = sys::system_folder().unwrap();
        let program = ["notepad.exe", "cmd.exe", "winver.exe"]
            .iter()
            .map(|n| system.join(n))
            .find(|p| sys::exe_version(p).is_some())
            .expect("a program with a version");
        let (exe, v) = (fs::read(&program).unwrap(), sys::exe_version(&program).unwrap());
        let zip =
            build_stored(&[("App/Appkit-Test.exe", &exe), ("App/README.txt", b"r"), ("App/Data/settings.ini", b"no")]);
        let sha = sys::sha256(&zip).unwrap();
        let json = Arc::new(Mutex::new((200, good(&sha, &v))));
        let (j, z) = (json.clone(), zip.clone());
        let server = serve(move |p| match p {
            "/api/latest.json" => {
                let j = lock(&j);
                (j.0, j.1.clone().into_bytes())
            }
            "/raw/latest.json" => (404, vec![]),
            p if p.starts_with("/raw/App-") => (200, z.clone()),
            _ => (404, vec![]),
        });
        // SAFETY: no other test reads or writes this variable.
        unsafe { std::env::set_var(TEST_SERVER, server) };

        let State::Available(o) = check(&at).unwrap() else { panic!("not offered") };
        assert_eq!(o.version, v);
        assert!(Notes::read(&at.data).last > 0);
        let job = Job { number: 0, shared: Arc::default(), sender: Sender::nobody() };
        assert_eq!(download(&at, &o, &job), Ok(State::Ready(v.clone())));
        let new = at.work().join("new");
        assert_eq!(fs::read(new.join("Appkit-Test.exe")).unwrap(), exe);
        assert!(!new.join("Data").exists(), "an update never brings settings");

        // A wrong checksum, a wrong version: nothing is left to install.
        let wrong = Offer { sha256: "0".repeat(64), ..o.clone() };
        assert!(download(&at, &wrong, &job).unwrap_err().contains("damaged"));
        assert!(stage(&at, &zip, Some("99.0.0")).unwrap_err().contains(&v));
        assert!(!at.work().exists());
        // Not our app, not a program, a way out of the folder.
        for files in [
            vec![("App/Other.exe", &exe[..])],
            vec![("App/Appkit-Test.exe", b"text")],
            vec![("App/Appkit-Test.exe", &exe[..]), ("App/../../x.txt", b"x")],
        ] {
            assert!(stage(&at, &build_stored(&files), None).is_err());
            assert!(!at.work().exists());
        }

        *lock(&json) = (200, good(&sha, "1.0.0"));
        assert_eq!(check(&at), Ok(State::Current));
        *lock(&json) = (200, "{".into());
        assert!(check(&at).unwrap_err().contains("damaged"));
        *lock(&json) = (403, String::new());
        assert!(check(&at).unwrap_err().contains("limiting"));
        *lock(&json) = (500, String::new());
        assert!(check(&at).unwrap_err().contains("No update information"));
    }
}
