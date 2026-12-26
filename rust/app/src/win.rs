//! Small questions to Windows about other programs, their windows and the displays.

use appkit::sys::{Wide, from_wide};
use std::ffi::c_void;
use std::path::{Path, PathBuf};
use windows::Win32::Foundation::*;
use windows::Win32::Graphics::Dwm::{DWMWA_CLOAKED, DwmGetWindowAttribute};
use windows::Win32::Graphics::Gdi::*;
use windows::Win32::Storage::FileSystem::{
    GetFileVersionInfoSizeW, GetFileVersionInfoW, VS_FIXEDFILEINFO, VerQueryValueW,
};
use windows::Win32::System::Diagnostics::ToolHelp::*;
use windows::Win32::System::Registry::*;
use windows::Win32::System::SystemInformation::{GetLocalTime, GetWindowsDirectoryW};
use windows::Win32::System::Threading::*;
use windows::Win32::UI::HiDpi::{GetDpiForMonitor, MDT_EFFECTIVE_DPI};
use windows::Win32::UI::WindowsAndMessaging::*;
use windows::core::{BOOL, PWSTR};

/// An open Windows handle, closed when dropped.
pub struct Handle(pub HANDLE);

// SAFETY: a kernel handle may be used and closed from any thread.
unsafe impl Send for Handle {}

impl Drop for Handle {
    fn drop(&mut self) {
        // SAFETY: opened by the one who made this value, and closed only here.
        unsafe { _ = CloseHandle(self.0) }
    }
}

// ---- programs ----

pub fn open_process(pid: u32, access: PROCESS_ACCESS_RIGHTS) -> Option<Handle> {
    // SAFETY: opening fails cleanly for a number that is gone or protected.
    unsafe { OpenProcess(access, false, pid).ok().map(Handle) }
}

/// Full path of a program; None when it is gone or protected.
pub fn process_path(pid: u32) -> Option<String> {
    let process = open_process(pid, PROCESS_QUERY_LIMITED_INFORMATION)?;
    let mut path = vec![0u16; 32768];
    let mut len = path.len() as u32;
    // SAFETY: the buffer and its length match.
    unsafe { QueryFullProcessImageNameW(process.0, PROCESS_NAME_WIN32, PWSTR(path.as_mut_ptr()), &mut len).ok()? };
    Some(from_wide(&path[..len as usize]))
}

/// A protected program that can't be opened counts as running; a number nobody has any more doesn't.
pub fn is_running(pid: u32) -> bool {
    if pid == 0 {
        return false;
    }
    match open_process(pid, PROCESS_QUERY_LIMITED_INFORMATION) {
        Some(process) => {
            let mut code = 0;
            // SAFETY: the handle is open.
            unsafe { GetExitCodeProcess(process.0, &mut code).is_ok() && code == STILL_ACTIVE.0 as u32 }
        }
        // SAFETY: reads this thread's last error.
        None => unsafe { GetLastError() != ERROR_INVALID_PARAMETER },
    }
}

/// Calls `each` with the number and file name of every running program.
pub fn for_each_process(mut each: impl FnMut(u32, &str)) {
    // SAFETY: the list is closed by Handle, and `entry` has its size set as Windows asks.
    unsafe {
        let Ok(list) = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0).map(Handle) else { return };
        let mut entry = PROCESSENTRY32W { dwSize: size_of::<PROCESSENTRY32W>() as u32, ..Default::default() };
        let mut more = Process32FirstW(list.0, &mut entry).is_ok();
        while more {
            each(entry.th32ProcessID, &from_wide(&entry.szExeFile));
            more = Process32NextW(list.0, &mut entry).is_ok();
        }
    }
}

/// CPU time a thread or, with None, this program has used, in units of 100 ns.
pub fn cpu_time(thread: Option<HANDLE>) -> u64 {
    let mut t = [FILETIME::default(); 4];
    let [created, exited, kernel, user] = &mut t;
    // SAFETY: four places to write to, as asked for.
    let ok = unsafe {
        match thread {
            Some(h) => GetThreadTimes(h, created, exited, kernel, user),
            None => GetProcessTimes(GetCurrentProcess(), created, exited, kernel, user),
        }
    };
    if ok.is_ok() { filetime(t[2]) + filetime(t[3]) } else { 0 }
}

pub fn filetime(t: FILETIME) -> u64 {
    u64::from(t.dwHighDateTime) << 32 | u64::from(t.dwLowDateTime)
}

/// "2026-11-05 21:14:03", local time.
pub fn local_time_text() -> String {
    // SAFETY: only reads the clock.
    let t = unsafe { GetLocalTime() };
    format!("{:04}-{:02}-{:02} {:02}:{:02}:{:02}", t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute, t.wSecond)
}

/// "20261105-211403"
pub fn file_time_stamp() -> String {
    local_time_text().replace(['-', ':'], "").replace(' ', "-")
}

/// `C:\Windows`.
pub fn windows_folder() -> &'static str {
    static FOLDER: std::sync::OnceLock<String> = std::sync::OnceLock::new();
    FOLDER.get_or_init(|| {
        let mut b = [0u16; 260];
        // SAFETY: the buffer says its own size.
        let n = unsafe { GetWindowsDirectoryW(Some(&mut b)) } as usize;
        if n < b.len() { from_wide(&b[..n]) } else { String::new() }
    })
}

// ---- windows ----

pub fn foreground_window() -> Option<HWND> {
    // SAFETY: asks for the window in front and its outermost parent.
    unsafe {
        let w = GetForegroundWindow();
        let root = GetAncestor(w, GA_ROOT);
        Some(if root.is_invalid() { w } else { root }).filter(|w| !w.is_invalid())
    }
}

pub fn window_pid(w: HWND) -> u32 {
    let mut pid = 0;
    // SAFETY: a window that is gone leaves 0.
    unsafe { GetWindowThreadProcessId(w, Some(&mut pid)) };
    pid
}

pub fn window_title(w: HWND) -> String {
    let mut b = [0u16; 512];
    // SAFETY: the buffer says its own size.
    let n = unsafe { GetWindowTextW(w, &mut b) }.max(0) as usize;
    from_wide(&b[..n])
}

/// Hidden by Windows although it says it is visible (another desktop, a sleeping store app).
pub fn is_cloaked(w: HWND) -> bool {
    let mut cloaked = BOOL(0);
    // SAFETY: the place and its size match what this attribute returns.
    let ok = unsafe { DwmGetWindowAttribute(w, DWMWA_CLOAKED, (&raw mut cloaked).cast(), size_of::<BOOL>() as u32) };
    ok.is_ok() && cloaked.as_bool()
}

pub fn window_rect(w: HWND) -> Option<RECT> {
    let mut r = RECT::default();
    // SAFETY: writes one rectangle.
    unsafe { GetWindowRect(w, &mut r).ok().map(|()| r) }
}

/// The part of a window an app draws in, in screen pixels.
pub fn client_rect(w: HWND) -> Option<RECT> {
    let mut r = RECT::default();
    let mut corner = POINT::default();
    // SAFETY: writes one rectangle and one point.
    unsafe {
        GetClientRect(w, &mut r).ok()?;
        ClientToScreen(w, &mut corner).ok().ok()?;
    }
    Some(RECT { left: corner.x, top: corner.y, right: corner.x + r.right, bottom: corner.y + r.bottom })
}

/// The visible outermost windows of a program.
pub fn windows_of(pid: u32) -> Vec<HWND> {
    struct Search(u32, Vec<HWND>);
    extern "system" fn each(w: HWND, search: LPARAM) -> BOOL {
        // SAFETY: `search` is the value below, which outlives the call that uses it.
        let search = unsafe { &mut *(search.0 as *mut Search) };
        // SAFETY: asks about a window.
        if window_pid(w) == search.0 && unsafe { IsWindowVisible(w) }.as_bool() {
            search.1.push(w);
        }
        true.into()
    }
    let mut search = Search(pid, Vec::new());
    // SAFETY: calls `each` before it returns, never after.
    unsafe { _ = EnumWindows(Some(each), LPARAM(&raw mut search as isize)) };
    search.1
}

pub fn overlap(a: &RECT, b: &RECT) -> Option<RECT> {
    let r = RECT {
        left: a.left.max(b.left),
        top: a.top.max(b.top),
        right: a.right.min(b.right),
        bottom: a.bottom.min(b.bottom),
    };
    (r.left < r.right && r.top < r.bottom).then_some(r)
}

/// Every visible window in front of `w` with its place, nearest first; at most 256.
pub fn windows_above(w: HWND) -> Vec<(HWND, RECT)> {
    let mut out = Vec::new();
    let mut at = w;
    for _ in 0..256 {
        // SAFETY: walks the list; a window that goes away ends it.
        let Ok(next) = (unsafe { GetWindow(at, GW_HWNDPREV) }) else { break };
        at = next;
        // SAFETY: two questions about a window.
        let shown = unsafe { IsWindowVisible(at).as_bool() && !IsIconic(at).as_bool() };
        if let Some(r) = window_rect(at).filter(|_| shown && !is_cloaked(at)) {
            out.push((at, r));
        }
    }
    out
}

// ---- displays ----

#[derive(Clone, Debug, Default, PartialEq)]
pub struct Monitor {
    pub handle: HMONITOR,
    /// `\\.\DISPLAY1`
    pub device: String,
    pub area: RECT,
    pub work: RECT,
    pub primary: bool,
}

pub fn monitor(handle: HMONITOR) -> Option<Monitor> {
    let mut info = MONITORINFOEXW::default();
    info.monitorInfo.cbSize = size_of::<MONITORINFOEXW>() as u32;
    // SAFETY: the size says it is the longer form.
    unsafe { GetMonitorInfoW(handle, (&raw mut info).cast()).ok().ok()? };
    Some(Monitor {
        handle,
        device: from_wide(&info.szDevice),
        area: info.monitorInfo.rcMonitor,
        work: info.monitorInfo.rcWork,
        primary: info.monitorInfo.dwFlags & MONITORINFOF_PRIMARY != 0,
    })
}

pub fn monitors() -> Vec<Monitor> {
    extern "system" fn each(m: HMONITOR, _: HDC, _: *mut RECT, out: LPARAM) -> BOOL {
        // SAFETY: `out` is the list below, which outlives the call that uses it.
        unsafe { (*(out.0 as *mut Vec<HMONITOR>)).push(m) };
        true.into()
    }
    let mut out: Vec<HMONITOR> = Vec::new();
    // SAFETY: calls `each` before it returns, never after.
    unsafe { _ = EnumDisplayMonitors(None, None, Some(each), LPARAM(&raw mut out as isize)) };
    out.into_iter().filter_map(monitor).collect()
}

/// The monitor that shows most of `r`, else the nearest one.
pub fn monitor_of(r: &RECT) -> HMONITOR {
    let area =
        |m: &Monitor| overlap(&m.area, r).map_or(0, |o| i64::from(o.right - o.left) * i64::from(o.bottom - o.top));
    match monitors().iter().max_by_key(|m| area(m)) {
        Some(m) if area(m) > 0 => m.handle,
        // SAFETY: always answers with a monitor.
        _ => unsafe { MonitorFromRect(r, MONITOR_DEFAULTTONEAREST) },
    }
}

pub fn monitor_of_window(w: HWND) -> HMONITOR {
    // SAFETY: always answers with a monitor.
    unsafe { MonitorFromWindow(w, MONITOR_DEFAULTTONEAREST) }
}

pub fn monitor_dpi(m: HMONITOR) -> u32 {
    let (mut x, mut y) = (96, 96);
    // SAFETY: writes two numbers.
    unsafe { _ = GetDpiForMonitor(m, MDT_EFFECTIVE_DPI, &mut x, &mut y) };
    x.max(24)
}

#[derive(Clone, Copy, Debug, Default, PartialEq, Eq)]
pub struct Mode {
    pub width: i32,
    pub height: i32,
    pub hz: i32,
}

fn mode(device: &str, which: ENUM_DISPLAY_SETTINGS_MODE) -> Option<Mode> {
    let mut m = DEVMODEW { dmSize: size_of::<DEVMODEW>() as u16, ..Default::default() };
    let name = Wide::new(device);
    // SAFETY: dmSize says how much may be written.
    unsafe { EnumDisplaySettingsExW(name.p(), which, &mut m, ENUM_DISPLAY_SETTINGS_FLAGS(0)).ok().ok()? };
    Some(Mode { width: m.dmPelsWidth as i32, height: m.dmPelsHeight as i32, hz: m.dmDisplayFrequency as i32 })
}

/// The display's mode now, and the one picked in Windows Settings.
pub fn display_modes(device: &str) -> Option<(Mode, Mode)> {
    let now = mode(device, ENUM_CURRENT_SETTINGS)?;
    Some((now, mode(device, ENUM_REGISTRY_SETTINGS).unwrap_or(now)))
}

/// Highest refresh rate the display offers at this resolution. Slow: remember the answer.
pub fn max_refresh(device: &str, now: Mode) -> i32 {
    (0..)
        .map_while(|i| mode(device, ENUM_DISPLAY_SETTINGS_MODE(i)))
        .filter(|m| (m.width, m.height) == (now.width, now.height) && m.hz < 1000)
        .fold(now.hz, |best, m| best.max(m.hz))
}

/// Names of the graphics cards that drive a display.
pub fn display_cards() -> Vec<String> {
    let mut out: Vec<String> = Vec::new();
    for i in 0.. {
        let mut d = DISPLAY_DEVICEW { cb: size_of::<DISPLAY_DEVICEW>() as u32, ..Default::default() };
        // SAFETY: cb says how much may be written.
        if !unsafe { EnumDisplayDevicesW(None, i, &mut d, 0) }.as_bool() {
            break;
        }
        let name = from_wide(&d.DeviceString);
        if d.StateFlags.contains(DISPLAY_DEVICE_ACTIVE) && !out.contains(&name) {
            out.push(name);
        }
    }
    out
}

// ---- files ----

fn version_block(path: &Path) -> Option<Vec<u8>> {
    let p = Wide::new(path);
    // SAFETY: the buffer is as large as Windows asked for.
    unsafe {
        let size = GetFileVersionInfoSizeW(p.p(), None);
        if size == 0 {
            return None;
        }
        let mut b = vec![0u8; size as usize];
        GetFileVersionInfoW(p.p(), None, size, b.as_mut_ptr().cast()).ok()?;
        Some(b)
    }
}

/// One entry of a version block, as bytes inside it. Windows counts `unit` bytes at a time: letters for texts.
fn version_entry<'a>(block: &'a [u8], name: &str, unit: usize) -> Option<&'a [u8]> {
    let (mut at, mut len) = (std::ptr::null_mut::<c_void>(), 0u32);
    let name = Wide::new(name);
    // SAFETY: only looks inside the block.
    let found = unsafe { VerQueryValueW(block.as_ptr().cast(), name.p(), &mut at, &mut len).as_bool() };
    if !found || at.is_null() {
        return None;
    }
    // Cut at the block's end, whatever the file claims.
    let start = (at as usize).checked_sub(block.as_ptr() as usize)?;
    block.get(start..block.len().min(start + len as usize * unit))
}

/// "310.4.0" from a file's version number.
pub fn file_version(path: &Path) -> Option<String> {
    let block = version_block(path)?;
    let (mut at, mut len) = (std::ptr::null_mut::<c_void>(), 0u32);
    let root = Wide::new("\\");
    // SAFETY: the root entry is a VS_FIXEDFILEINFO; its length is checked before it is read.
    unsafe {
        if !VerQueryValueW(block.as_ptr().cast(), root.p(), &mut at, &mut len).as_bool()
            || at.is_null()
            || (len as usize) < size_of::<VS_FIXEDFILEINFO>()
        {
            return None;
        }
        let v = at.cast::<VS_FIXEDFILEINFO>().read_unaligned();
        Some(format!("{}.{}.{}", v.dwFileVersionMS >> 16, v.dwFileVersionMS & 0xFFFF, v.dwFileVersionLS >> 16))
    }
}

/// A file's product name and description, in lower case.
pub fn file_product(path: &Path) -> Option<String> {
    let block = version_block(path)?;
    let language = version_entry(&block, "\\VarFileInfo\\Translation", 1)?;
    let [a, b, c, d, ..] = *language else { return None };
    let (language, page) = (u16::from_le_bytes([a, b]), u16::from_le_bytes([c, d]));
    let mut out = String::new();
    for field in ["ProductName", "FileDescription"] {
        let Some(text) = version_entry(&block, &format!("\\StringFileInfo\\{language:04x}{page:04x}\\{field}"), 2)
        else {
            continue;
        };
        let units: Vec<u16> = text.as_chunks::<2>().0.iter().map(|b| u16::from_le_bytes([b[0], b[1]])).collect();
        out += &from_wide(&units);
        out.push(' ');
    }
    Some(flatline_core::text::lower(&out))
}

// ---- registry ----

/// An open registry key, closed when dropped.
pub struct Key(HKEY);

impl Drop for Key {
    fn drop(&mut self) {
        // SAFETY: opened below, closed once.
        unsafe { _ = RegCloseKey(self.0) }
    }
}

impl Key {
    pub fn open(root: HKEY, path: &str) -> Option<Key> {
        Self::open_for(root, path, KEY_READ)
    }

    pub fn open_for(root: HKEY, path: &str, access: REG_SAM_FLAGS) -> Option<Key> {
        let path = Wide::new(path);
        let mut key = HKEY::default();
        // SAFETY: opens an existing key; the answer is closed by Drop.
        let ok = unsafe { RegOpenKeyExW(root, path.p(), None, access | KEY_WOW64_64KEY, &mut key) };
        ok.is_ok().then_some(Key(key))
    }

    /// The names of the keys inside.
    pub fn keys(&self) -> Vec<String> {
        self.names(|i, name, len| {
            // SAFETY: the buffer and its length match.
            unsafe { RegEnumKeyExW(self.0, i, Some(PWSTR(name)), len, None, None, None, None) }
        })
    }

    /// The names of the values.
    pub fn values(&self) -> Vec<String> {
        self.names(|i, name, len| {
            // SAFETY: the buffer and its length match.
            unsafe { RegEnumValueW(self.0, i, Some(PWSTR(name)), len, None, None, None, None) }
        })
    }

    fn names(&self, ask: impl Fn(u32, *mut u16, &mut u32) -> WIN32_ERROR) -> Vec<String> {
        let mut out = Vec::new();
        let mut name = vec![0u16; 16384];
        for i in 0..10_000 {
            let mut len = name.len() as u32;
            if ask(i, name.as_mut_ptr(), &mut len).is_err() {
                break;
            }
            out.push(from_wide(&name[..len as usize]));
        }
        out
    }

    pub fn u32(&self, sub: &str, name: &str) -> Option<u32> {
        let (sub, name) = (Wide::new(sub), Wide::new(name));
        let (mut v, mut size) = (0u32, 4u32);
        let place = Some((&raw mut v).cast());
        // SAFETY: v is exactly the 4 bytes a DWORD needs.
        let ok = unsafe { RegGetValueW(self.0, sub.p(), name.p(), RRF_RT_REG_DWORD, None, place, Some(&mut size)) };
        ok.is_ok().then_some(v)
    }

    pub fn text(&self, sub: &str, name: &str) -> Option<String> {
        let (sub, name) = (Wide::new(sub), Wide::new(name));
        let mut b = vec![0u16; 4096];
        let mut size = (b.len() * 2) as u32;
        let place = Some(b.as_mut_ptr().cast());
        // SAFETY: the buffer and its size in bytes match.
        let ok = unsafe { RegGetValueW(self.0, sub.p(), name.p(), RRF_RT_REG_SZ, None, place, Some(&mut size)) };
        ok.is_ok().then(|| from_wide(&b))
    }

    pub fn raw(&self) -> HKEY {
        self.0
    }
}

pub fn machine_u32(path: &str, name: &str) -> Option<u32> {
    Key::open(HKEY_LOCAL_MACHINE, path)?.u32("", name)
}

pub fn machine_text(path: &str, name: &str) -> Option<String> {
    Key::open(HKEY_LOCAL_MACHINE, path)?.text("", name)
}

/// "10.0.26100.2894"
pub fn windows_version() -> String {
    let build = appkit::sys::windows_build();
    let patch = machine_u32("SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion", "UBR").unwrap_or(0);
    format!("10.0.{build}.{patch}")
}

pub fn program_data() -> Option<PathBuf> {
    appkit::sys::known_folder(&windows::Win32::UI::Shell::FOLDERID_ProgramData)
}
