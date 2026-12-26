//! Small safe wrappers around the Windows calls several modules need.

use std::ffi::c_void;
use std::os::windows::ffi::{OsStrExt, OsStringExt};
use std::path::{Path, PathBuf};

use windows::Win32::Foundation::*;
use windows::Win32::Graphics::Gdi::*;
use windows::Win32::Security::Cryptography::*;
use windows::Win32::Security::*;
use windows::Win32::Storage::FileSystem::*;
use windows::Win32::System::Com::*;
use windows::Win32::System::DataExchange::*;
use windows::Win32::System::LibraryLoader::*;
use windows::Win32::System::Memory::*;
use windows::Win32::System::Registry::*;
use windows::Win32::System::SystemInformation::*;
use windows::Win32::System::Threading::*;
use windows::Win32::UI::Controls::Dialogs::*;
use windows::Win32::UI::HiDpi::*;
use windows::Win32::UI::Shell::*;
use windows::Win32::UI::WindowsAndMessaging::*;
use windows::core::{GUID, PCSTR, PCWSTR, PWSTR, w};

/// Zero-ended UTF-16 text for Windows calls. Keep it alive while the pointer is in use.
pub struct Wide(Vec<u16>);

impl Wide {
    pub fn new(s: impl AsRef<std::ffi::OsStr>) -> Wide {
        Wide(s.as_ref().encode_wide().chain([0]).collect())
    }
    pub fn p(&self) -> PCWSTR {
        PCWSTR(self.0.as_ptr())
    }
    pub fn text(&self) -> &[u16] {
        &self.0[..self.0.len() - 1]
    }
}

/// Text from a buffer Windows filled: up to the first zero.
pub fn from_wide(b: &[u16]) -> String {
    String::from_utf16_lossy(&b[..b.iter().position(|&c| c == 0).unwrap_or(b.len())])
}

/// Copies text into a fixed Windows buffer, cut to fit on a whole character, always zero-ended.
pub fn copy_wide(out: &mut [u16], s: &str) {
    out.fill(0);
    let mut n = 0;
    for c in s.chars() {
        let mut b = [0; 2];
        let u = c.encode_utf16(&mut b);
        if n + u.len() >= out.len() {
            break;
        }
        out[n..n + u.len()].copy_from_slice(u);
        n += u.len();
    }
}

pub fn instance() -> HINSTANCE {
    // SAFETY: a null name gives this program's own module, which always exists.
    unsafe { GetModuleHandleW(None).map(Into::into).unwrap_or_default() }
}

pub fn exe_path() -> PathBuf {
    std::env::current_exe().unwrap_or_default()
}

/// From here on a DLL asked for by name comes from the System folder only, also when a part of Windows asks: never one
/// that someone put next to the exe. `kit.sh build` does the same for the DLLs in the exe's import list.
pub fn only_windows_dlls() {
    // SAFETY: sets one option of this process.
    unsafe { _ = SetDefaultDllDirectories(LOAD_LIBRARY_SEARCH_SYSTEM32) };
}

/// Loads a function that older Windows versions don't have, or that has no name.
pub fn system_proc(dll: PCWSTR, name: PCSTR) -> Option<unsafe extern "system" fn() -> isize> {
    // SAFETY: only loads from the System folder; the result is checked by GetProcAddress.
    unsafe {
        let m = LoadLibraryExW(dll, None, LOAD_LIBRARY_SEARCH_SYSTEM32).ok()?;
        GetProcAddress(m, name)
    }
}

/// Windows' build number, such as 22631. Windows 11 starts at 22000.
pub fn windows_build() -> u32 {
    type RtlGetVersion = unsafe extern "system" fn(*mut OSVERSIONINFOW) -> i32;
    let mut v = OSVERSIONINFOW { dwOSVersionInfoSize: size_of::<OSVERSIONINFOW>() as u32, ..Default::default() };
    if let Some(f) = system_proc(w!("ntdll.dll"), windows::core::s!("RtlGetVersion")) {
        // SAFETY: this is RtlGetVersion's documented signature, and the struct has its size filled in.
        unsafe { std::mem::transmute::<unsafe extern "system" fn() -> isize, RtlGetVersion>(f)(&mut v) };
    }
    v.dwBuildNumber
}

pub fn dpi_of(hwnd: HWND) -> u32 {
    // SAFETY: reads a number; an invalid window gives 0.
    let d = unsafe { if hwnd.is_invalid() { GetDpiForSystem() } else { GetDpiForWindow(hwnd) } };
    if d == 0 { 96 } else { d }
}

/// Work area (without the taskbar) of the monitor a window is on, or the pointer's when there is no window.
pub fn work_area(hwnd: Option<HWND>) -> RECT {
    let mut mi = MONITORINFO { cbSize: size_of::<MONITORINFO>() as u32, ..Default::default() };
    // SAFETY: MONITOR_DEFAULTTONEAREST always gives a monitor, and the struct has its size filled in.
    unsafe {
        let mon = match hwnd {
            Some(h) => MonitorFromWindow(h, MONITOR_DEFAULTTONEAREST),
            None => {
                let mut pt = POINT::default();
                _ = GetCursorPos(&mut pt);
                MonitorFromPoint(pt, MONITOR_DEFAULTTONEAREST)
            }
        };
        _ = GetMonitorInfoW(mon, &mut mi);
    }
    mi.rcWork
}

/// Milliseconds since Windows started; never wraps.
pub fn ticks() -> u64 {
    // SAFETY: no arguments, can't fail.
    unsafe { GetTickCount64() }
}

/// Seconds since 1970, UTC.
pub fn unix_now() -> u64 {
    std::time::SystemTime::now().duration_since(std::time::UNIX_EPOCH).map_or(0, |d| d.as_secs())
}

/// Opens a web address or file with the program Windows uses for it. For tests, `APPKIT_TEST_LINKS=<file>` writes
/// the address there instead.
pub fn open(target: &str) {
    if let Some(log) = std::env::var_os("APPKIT_TEST_LINKS") {
        _ = std::fs::OpenOptions::new()
            .create(true)
            .append(true)
            .open(log)
            .and_then(|mut f| std::io::Write::write_all(&mut f, format!("{target}\n").as_bytes()));
        return;
    }
    shell(target, "");
}

/// Opens a text file in Notepad.
pub fn open_in_notepad(file: &Path) {
    let mut notepad = known_folder(&FOLDERID_System).unwrap_or_default();
    notepad.push("notepad.exe");
    shell(&notepad.to_string_lossy(), &format!("\"{}\"", file.display()));
}

fn shell(target: &str, args: &str) {
    let (t, a) = (Wide::new(target), Wide::new(args));
    // SAFETY: both texts outlive the call.
    unsafe { ShellExecuteW(None, w!("open"), t.p(), a.p(), None, SW_SHOWNORMAL) };
}

// ---- folders and pickers ----

pub fn known_folder(id: &GUID) -> Option<PathBuf> {
    // SAFETY: Windows allocates the text; it is copied and then freed once.
    unsafe {
        let p = SHGetKnownFolderPath(id, KF_FLAG_DEFAULT, None).ok()?;
        let path = PathBuf::from(std::ffi::OsString::from_wide(p.as_wide()));
        CoTaskMemFree(Some(p.0 as *const c_void));
        Some(path)
    }
}

/// `C:\Windows\System32`.
pub fn system_folder() -> Option<PathBuf> {
    known_folder(&FOLDERID_System)
}

pub fn appdata() -> Option<PathBuf> {
    known_folder(&FOLDERID_RoamingAppData)
}
pub fn documents() -> Option<PathBuf> {
    known_folder(&FOLDERID_Documents)
}

/// Windows' own folder picker, opened at Documents. `None` when canceled.
pub fn pick_folder(owner: Option<HWND>, title: &str) -> Option<PathBuf> {
    unsafe extern "system" fn start_at(h: HWND, msg: u32, _: LPARAM, data: LPARAM) -> i32 {
        if msg == BFFM_INITIALIZED {
            // SAFETY: data is the zero-ended path below, alive while the picker is open.
            unsafe { SendMessageW(h, BFFM_SETSELECTIONW, Some(WPARAM(1)), Some(data)) };
        }
        0
    }
    if let Some(p) = std::env::var_os("APPKIT_TEST_PICK") {
        return Some(p.into());
    }
    let title = Wide::new(title);
    let docs = Wide::new(documents().unwrap_or_default());
    // SAFETY: every pointer in the struct outlives the call; the returned list is freed once.
    unsafe {
        let com = CoInitializeEx(None, COINIT_APARTMENTTHREADED);
        let info = BROWSEINFOW {
            hwndOwner: owner.unwrap_or_default(),
            lpszTitle: title.p(),
            ulFlags: BIF_RETURNONLYFSDIRS | BIF_NEWDIALOGSTYLE,
            lpfn: Some(start_at),
            lParam: LPARAM(docs.p().0 as isize),
            ..Default::default()
        };
        let list = SHBrowseForFolderW(&info);
        let mut out = None;
        if !list.is_null() {
            let mut buf = [0u16; 1024];
            if SHGetPathFromIDListEx(list, &mut buf, GPFIDL_DEFAULT).as_bool() {
                out = Some(PathBuf::from(from_wide(&buf)));
            }
            CoTaskMemFree(Some(list as *const c_void));
        }
        if com.is_ok() {
            CoUninitialize();
        }
        out.filter(|p| !p.as_os_str().is_empty())
    }
}

/// Windows' own file picker. `kind` is what people see ("Zip files"), `pattern` is `*.zip`.
pub fn pick_file(owner: Option<HWND>, title: &str, kind: &str, pattern: &str) -> Option<PathBuf> {
    pick(owner, title, kind, pattern, OPEN_FILENAME_FLAGS(0)).into_iter().next()
}

/// The same for several files at once. Empty when canceled.
pub fn pick_files(owner: Option<HWND>, title: &str, kind: &str, pattern: &str) -> Vec<PathBuf> {
    pick(owner, title, kind, pattern, OFN_ALLOWMULTISELECT)
}

fn pick(owner: Option<HWND>, title: &str, kind: &str, pattern: &str, extra: OPEN_FILENAME_FLAGS) -> Vec<PathBuf> {
    if let Some(p) = std::env::var_os("APPKIT_TEST_PICK") {
        return p.to_string_lossy().split('|').map(PathBuf::from).collect();
    }
    let title = Wide::new(title);
    let filter: Vec<u16> = format!("{kind} ({pattern})\0{pattern}\0\0").encode_utf16().collect();
    let mut file = vec![0u16; 32768];
    let mut o = OPENFILENAMEW {
        lStructSize: size_of::<OPENFILENAMEW>() as u32,
        hwndOwner: owner.unwrap_or_default(),
        lpstrFilter: PCWSTR(filter.as_ptr()),
        lpstrFile: PWSTR(file.as_mut_ptr()),
        nMaxFile: file.len() as u32,
        lpstrTitle: title.p(),
        Flags: OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR | OFN_EXPLORER | extra,
        ..Default::default()
    };
    // SAFETY: every buffer in the struct outlives the call and its length is given.
    let ok = unsafe { GetOpenFileNameW(&mut o) }.as_bool();
    if ok { picked(&file) } else { Vec::new() }
}

/// One path, or a folder followed by the names in it; each ends with a zero, the list with two.
fn picked(buf: &[u16]) -> Vec<PathBuf> {
    let mut parts = buf.split(|&c| c == 0).take_while(|p| !p.is_empty()).map(from_wide);
    let Some(first) = parts.next().map(PathBuf::from) else { return Vec::new() };
    let names: Vec<PathBuf> = parts.map(|n| first.join(n)).collect();
    if names.is_empty() { vec![first] } else { names }
}

// ---- registry, current user only ----

pub fn reg_text(key: &str, name: &str) -> Option<String> {
    let (k, n) = (Wide::new(key), Wide::new(name));
    let mut buf = vec![0u16; 4096];
    let mut size = (buf.len() * 2) as u32;
    // SAFETY: the buffer and its size in bytes match.
    let r = unsafe {
        RegGetValueW(
            HKEY_CURRENT_USER,
            k.p(),
            n.p(),
            RRF_RT_REG_SZ,
            None,
            Some(buf.as_mut_ptr().cast()),
            Some(&mut size),
        )
    };
    (r == ERROR_SUCCESS).then(|| from_wide(&buf))
}

pub fn reg_u32(key: &str, name: &str) -> Option<u32> {
    let (k, n) = (Wide::new(key), Wide::new(name));
    let (mut v, mut size) = (0u32, 4u32);
    // SAFETY: v is exactly the 4 bytes a DWORD needs.
    let r = unsafe {
        RegGetValueW(
            HKEY_CURRENT_USER,
            k.p(),
            n.p(),
            RRF_RT_REG_DWORD,
            None,
            Some((&raw mut v).cast()),
            Some(&mut size),
        )
    };
    (r == ERROR_SUCCESS).then_some(v)
}

/// First byte of a binary value.
pub fn reg_first_byte(key: &str, name: &str) -> Option<u8> {
    let (k, n) = (Wide::new(key), Wide::new(name));
    let mut buf = [0u8; 64];
    let mut size = buf.len() as u32;
    // SAFETY: the buffer and its size match.
    let r = unsafe {
        RegGetValueW(
            HKEY_CURRENT_USER,
            k.p(),
            n.p(),
            RRF_RT_REG_BINARY,
            None,
            Some(buf.as_mut_ptr().cast()),
            Some(&mut size),
        )
    };
    (r == ERROR_SUCCESS && size > 0).then_some(buf[0])
}

fn reg_open(key: &str) -> Option<HKEY> {
    let k = Wide::new(key);
    let mut h = HKEY::default();
    // SAFETY: opens or makes a key for this user; the caller closes it.
    let r = unsafe {
        RegCreateKeyExW(
            HKEY_CURRENT_USER,
            k.p(),
            None,
            None,
            REG_OPTION_NON_VOLATILE,
            KEY_SET_VALUE,
            None,
            &mut h,
            None,
        )
    };
    (r == ERROR_SUCCESS).then_some(h)
}

pub fn reg_set_text(key: &str, name: &str, value: &str) -> bool {
    let Some(h) = reg_open(key) else { return false };
    let bytes: Vec<u8> = value.encode_utf16().chain([0]).flat_map(u16::to_le_bytes).collect();
    let n = Wide::new(name);
    // SAFETY: h is open; it is closed once.
    unsafe {
        let r = RegSetValueExW(h, n.p(), None, REG_SZ, Some(&bytes));
        _ = RegCloseKey(h);
        r == ERROR_SUCCESS
    }
}

pub fn reg_delete(key: &str, name: &str) {
    let Some(h) = reg_open(key) else { return };
    let n = Wide::new(name);
    // SAFETY: h is open; it is closed once.
    unsafe {
        _ = RegDeleteValueW(h, n.p());
        _ = RegCloseKey(h);
    }
}

// ---- other programs ----

/// Whether the window in front belongs to a program with administrator rights while this one has none. Windows then
/// takes no keys from here, and says nothing about it (UIPI).
pub fn front_is_elevated() -> bool {
    // SAFETY: only reads; every handle that was opened is closed.
    unsafe {
        let elevated = |process: HANDLE| -> Option<bool> {
            let mut token = HANDLE::default();
            OpenProcessToken(process, TOKEN_QUERY, &mut token).ok()?;
            let (mut e, mut size) = (TOKEN_ELEVATION::default(), 0);
            let len = size_of::<TOKEN_ELEVATION>() as u32;
            let got = GetTokenInformation(token, TokenElevation, Some((&raw mut e).cast()), len, &mut size);
            _ = CloseHandle(token);
            got.ok().map(|()| e.TokenIsElevated != 0)
        };
        let mut pid = 0;
        GetWindowThreadProcessId(GetForegroundWindow(), Some(&mut pid));
        if pid == 0 || pid == GetCurrentProcessId() || elevated(GetCurrentProcess()) == Some(true) {
            return false;
        }
        let Ok(p) = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, false, pid) else { return true };
        let r = elevated(p);
        _ = CloseHandle(p);
        // Refused: it has more rights than this program.
        r.unwrap_or(true)
    }
}

/// Starts a program. `args` is the command line after the program's name.
pub fn start(
    exe: &Path,
    args: &str,
    env: &[(&str, &Path)],
    hidden: bool,
    dir: Option<&Path>,
) -> std::io::Result<std::process::Child> {
    use std::os::windows::process::CommandExt;
    let mut c = std::process::Command::new(exe);
    c.raw_arg(args).envs(env.iter().map(|(k, v)| (*k, v.as_os_str())));
    if let Some(d) = dir {
        c.current_dir(d);
    }
    if hidden {
        // Only this flag: together with DETACHED_PROCESS Windows ignores it and shows a console for `ping`.
        c.creation_flags(CREATE_NO_WINDOW.0);
    }
    c.spawn()
}

/// Version text of an exe's resources, such as "2.8.1".
pub fn exe_version(path: &Path) -> Option<String> {
    let p = Wide::new(path);
    // SAFETY: the buffer is as large as Windows asked for, and the returned text lies inside it.
    unsafe {
        let size = GetFileVersionInfoSizeW(p.p(), None);
        if size == 0 {
            return None;
        }
        let mut buf = vec![0u8; size as usize];
        GetFileVersionInfoW(p.p(), None, size, buf.as_mut_ptr().cast()).ok()?;
        let (mut text, mut len) = (std::ptr::null_mut::<c_void>(), 0u32);
        let block = w!("\\StringFileInfo\\040904b0\\ProductVersion");
        if !VerQueryValueW(buf.as_ptr().cast(), block, &mut text, &mut len).as_bool() || text.is_null() {
            return None;
        }
        Some(from_wide(std::slice::from_raw_parts(text as *const u16, len as usize)))
    }
}

/// SHA-256 as 64 lowercase hex digits, computed by Windows.
pub fn sha256(data: &[u8]) -> Option<String> {
    let mut out = [0u8; 32];
    // SAFETY: a built-in algorithm handle and buffers with their lengths.
    let r = unsafe { BCryptHash(BCRYPT_SHA256_ALG_HANDLE, None, data, &mut out) };
    r.is_ok().then(|| out.iter().map(|b| format!("{b:02x}")).collect())
}

pub fn copy_to_clipboard(owner: HWND, text: &str) {
    let wide = Wide::new(text);
    let bytes = (wide.text().len() + 1) * 2;
    // SAFETY: the block is large enough for the text and its zero; Windows owns it after SetClipboardData works,
    // otherwise it is freed here.
    unsafe {
        let Ok(mem) = GlobalAlloc(GMEM_MOVEABLE, bytes) else {
            return;
        };
        let to = GlobalLock(mem) as *mut u16;
        if !to.is_null() {
            std::ptr::copy_nonoverlapping(wide.p().0, to, bytes / 2);
            _ = GlobalUnlock(mem);
            // Another program may hold it for a moment.
            if crate::fsx::retry(5, || Ok(OpenClipboard(Some(owner))?)).is_ok() {
                _ = EmptyClipboard();
                const CF_UNICODETEXT: u32 = 13;
                let given = SetClipboardData(CF_UNICODETEXT, Some(HANDLE(mem.0))).is_ok();
                _ = CloseClipboard();
                if given {
                    return;
                }
            }
        }
        _ = GlobalFree(Some(mem));
    }
}

/// Holds the app's single-instance mutex. `None` when another copy already has it.
pub struct SingleInstance(HANDLE);

impl SingleInstance {
    /// Waits up to `wait_ms` for a copy that is closing (after an update).
    pub fn take(name: &str, wait_ms: u32) -> Option<SingleInstance> {
        let n = Wide::new(name);
        // SAFETY: the handle is checked, and closed when the mutex isn't ours.
        unsafe {
            let h = CreateMutexW(None, false, n.p()).ok()?;
            let r = WaitForSingleObject(h, wait_ms);
            if r == WAIT_OBJECT_0 || r == WAIT_ABANDONED {
                return Some(SingleInstance(h));
            }
            _ = CloseHandle(h);
        }
        None
    }
}

impl Drop for SingleInstance {
    fn drop(&mut self) {
        // SAFETY: the handle is open and owned by this value.
        unsafe {
            _ = ReleaseMutex(self.0);
            _ = CloseHandle(self.0);
        }
    }
}

/// The hidden window of a running copy, if any.
pub fn find_window(class: &str) -> Option<HWND> {
    let c = Wide::new(class);
    // SAFETY: only searches.
    unsafe { FindWindowW(c.p(), None) }.ok().filter(|h| !h.is_invalid())
}

/// Whether the program of this window handles messages now.
pub fn answers(hwnd: HWND, within_ms: u32) -> bool {
    // SAFETY: an empty message; Windows gives up after the time.
    unsafe { SendMessageTimeoutW(hwnd, WM_NULL, WPARAM(0), LPARAM(0), SMTO_NORMAL, within_ms, None).0 != 0 }
}

pub fn post(hwnd: HWND, msg: u32, wp: usize, lp: isize) -> bool {
    // SAFETY: only numbers are passed, so nothing can dangle.
    unsafe { PostMessageW(Some(hwnd), msg, WPARAM(wp), LPARAM(lp)) }.is_ok()
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn several_picked_files() {
        let wide = |s: &str| s.encode_utf16().collect::<Vec<u16>>();
        assert_eq!(picked(&wide("C:\\a\\b.txt\0\0")), [PathBuf::from("C:\\a\\b.txt")]);
        let two = picked(&wide("C:\\a\0b.txt\0c d.txt\0\0left over"));
        assert_eq!(two, [PathBuf::from("C:\\a\\b.txt"), PathBuf::from("C:\\a\\c d.txt")]);
        assert!(picked(&[0; 8]).is_empty());
    }

    #[test]
    fn sha256_known_values() {
        assert_eq!(sha256(b"abc").unwrap(), "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
        assert_eq!(sha256(b"").unwrap(), "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855");
    }

    #[test]
    fn text_is_cut_on_whole_characters() {
        let mut b = [9u16; 4];
        copy_wide(&mut b, "ab😀");
        assert_eq!(from_wide(&b), "ab");
        copy_wide(&mut b, "a😀");
        assert_eq!(from_wide(&b), "a😀");
    }

    #[test]
    fn registry_round_trip() {
        let key = format!("Software\\EeK9X-appkit-test-{}", std::process::id());
        assert_eq!(reg_text(&key, "v"), None);
        assert!(reg_set_text(&key, "v", "\"C:\\a b\\x.exe\" /autostart"));
        assert_eq!(reg_text(&key, "v").unwrap(), "\"C:\\a b\\x.exe\" /autostart");
        reg_delete(&key, "v");
        assert_eq!(reg_text(&key, "v"), None);
        let k = Wide::new(&key);
        // SAFETY: deletes the empty key this test made.
        unsafe { _ = RegDeleteKeyW(HKEY_CURRENT_USER, k.p()) };
    }

    #[test]
    fn one_instance_at_a_time() {
        let name = format!("Local\\appkit-test-{}", std::process::id());
        let first = SingleInstance::take(&name, 0);
        assert!(first.is_some());
        let n = name.clone();
        assert!(std::thread::spawn(move || SingleInstance::take(&n, 0).is_none()).join().unwrap());
        drop(first);
        assert!(std::thread::spawn(move || SingleInstance::take(&name, 0).is_some()).join().unwrap());
    }
}
