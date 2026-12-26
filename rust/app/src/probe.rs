//! Looks at a running game from outside: its DLLs, its environment, and what Windows and other tools have set for it.
//! Nothing here changes anything.

use crate::win::{self, Handle, Key};
use appkit::sys::{Wide, from_wide};
use flatline_core::overlays;
use flatline_core::reflex;
use flatline_core::text::lower;
use flatline_core::upscaler;
use std::collections::HashMap;
use std::ffi::c_void;
use std::io::Read;
use std::path::{Path, PathBuf};
use std::sync::atomic::{AtomicU32, Ordering::Relaxed};
use std::sync::{Mutex, PoisonError};
use std::time::SystemTime;
use windows::Wdk::System::Threading::{NtQueryInformationProcess, ProcessBasicInformation};
use windows::Win32::Foundation::{HANDLE, HMODULE};
use windows::Win32::System::Diagnostics::Debug::ReadProcessMemory;
use windows::Win32::System::Memory::*;
use windows::Win32::System::ProcessStatus::*;
use windows::Win32::System::Registry::{HKEY_CURRENT_USER, HKEY_LOCAL_MACHINE};
use windows::Win32::System::Threading::*;
use windows::Win32::System::WindowsProgramming::GetPrivateProfileIntW;
use windows::core::BOOL;

/// Full paths of a program's DLLs, read from outside: no thread is started in it. None when it can't be read
/// (anti-cheat, or it is gone).
pub fn module_paths(pid: u32) -> Option<Vec<String>> {
    let process = win::open_process(pid, PROCESS_QUERY_LIMITED_INFORMATION | PROCESS_VM_READ)?;
    let mut handles = vec![HMODULE::default(); 512];
    // The list can grow while a DLL loads.
    let count = (0..3).find_map(|_| {
        let bytes = size_of_val(&handles[..]) as u32;
        let mut needed = 0;
        // SAFETY: the buffer and its size match.
        unsafe { K32EnumProcessModulesEx(process.0, handles.as_mut_ptr(), bytes, &mut needed, LIST_MODULES_ALL.0) }
            .ok()
            .ok()?;
        let count = needed as usize / size_of::<HMODULE>();
        if count > handles.len() {
            handles.resize(count + 64, HMODULE::default());
            return None;
        }
        Some(count)
    })?;
    let mut path = vec![0u16; 1024];
    let paths = handles[..count].iter().filter_map(|m| {
        // SAFETY: the buffer says its own size; a DLL that is gone by now gives 0.
        let n = unsafe { K32GetModuleFileNameExW(Some(process.0), Some(*m), &mut path) } as usize;
        (n > 0).then(|| from_wide(&path[..n]))
    });
    Some(paths.collect())
}

/// Memory a program occupies now, in bytes.
pub fn working_set(process: &Handle) -> Option<u64> {
    let mut m = PROCESS_MEMORY_COUNTERS { cb: size_of::<PROCESS_MEMORY_COUNTERS>() as u32, ..Default::default() };
    // SAFETY: cb says how much may be written.
    unsafe { K32GetProcessMemoryInfo(process.0, &mut m, m.cb).as_bool() }.then_some(m.WorkingSetSize as u64)
}

/// A 64-bit program's environment ("NAME=value\0...\0\0"). None for 32-bit and protected ones.
pub fn environment(pid: u32) -> Option<String> {
    let process = win::open_process(pid, PROCESS_QUERY_INFORMATION | PROCESS_VM_READ)?;
    if is_32_bit(&process) {
        return None;
    }
    let mut info = PROCESS_BASIC_INFORMATION::default();
    let size = size_of::<PROCESS_BASIC_INFORMATION>() as u32;
    // SAFETY: the place and its size match what this question returns.
    let status = unsafe {
        NtQueryInformationProcess(
            process.0,
            ProcessBasicInformation,
            (&raw mut info).cast(),
            size,
            std::ptr::null_mut(),
        )
    };
    if status.is_err() {
        return None;
    }
    let number = |at: u64| {
        let mut b = [0u8; 8];
        read_memory(process.0, at, &mut b).then(|| u64::from_le_bytes(b)).filter(|n| *n != 0)
    };
    // The same places in every 64-bit Windows: PEB.ProcessParameters, then its Environment and EnvironmentSize.
    let parameters = number(info.PebBaseAddress as u64 + 0x20)?;
    let block = number(parameters + 0x80)?;
    let size = number(parameters + 0x3F0)?.min(1 << 20);
    let mut bytes = vec![0u8; size as usize & !1];
    if !read_memory(process.0, block, &mut bytes) {
        return None;
    }
    let units: Vec<u16> = bytes.as_chunks::<2>().0.iter().map(|b| u16::from_le_bytes([b[0], b[1]])).collect();
    Some(String::from_utf16_lossy(&units))
}

fn read_memory(process: HANDLE, at: u64, out: &mut [u8]) -> bool {
    let mut done = 0;
    // SAFETY: Windows checks the other program's address; ours is as long as we say.
    let ok =
        unsafe { ReadProcessMemory(process, at as *const c_void, out.as_mut_ptr().cast(), out.len(), Some(&mut done)) };
    ok.is_ok() && done == out.len()
}

pub fn is_32_bit(process: &Handle) -> bool {
    let mut wow64 = BOOL(0);
    // SAFETY: writes one flag.
    unsafe { IsWow64Process(process.0, &mut wow64).is_ok() && wow64.as_bool() }
}

/// Whether Windows' Fault Tolerant Heap added crash checks to this game.
pub fn fault_tolerant_heap(game: &str) -> bool {
    let list = Key::open(HKEY_LOCAL_MACHINE, "SOFTWARE\\Microsoft\\FTH\\State").map(|k| k.values()).unwrap_or_default();
    overlays::fth_lists_game(&list, game)
}

/// Whether the game is on Windows' own list, which turns Game Mode on for it. None: Game Mode is off, or not known.
pub fn game_mode_listed(game: &str) -> Option<bool> {
    let bar = Key::open(HKEY_CURRENT_USER, "Software\\Microsoft\\GameBar");
    if bar.and_then(|k| k.u32("", "AutoGameModeEnabled")) == Some(0) {
        return None;
    }
    let list = Key::open(HKEY_CURRENT_USER, "System\\GameConfigStore\\Children")?;
    let game = lower(game);
    Some(list.keys().iter().any(|k| list.text(k, "MatchedExeFullPath").is_some_and(|path| lower(&path) == game)))
}

/// RTSS's limit for a game (`game.exe`), from RTSS's own files: the game's profile, else the one for all. 0: no limit.
pub fn rtss_limit(rtss_pid: u32, game: &str) -> Option<i32> {
    let folder = PathBuf::from(win::process_path(rtss_pid)?).parent()?.join("Profiles");
    [folder.join(format!("{game}.cfg")), folder.join("Global")].iter().filter(|f| f.is_file()).find_map(|file| {
        let limit = ini_int(file, "Framerate", "Limit", -1);
        (limit >= 0).then(|| overlays::rtss_limit_fps(limit, ini_int(file, "Framerate", "LimitDenominator", 1)))
    })
}

fn ini_int(file: &Path, section: &str, name: &str, missing: i32) -> i32 {
    let (section, name, file) = (Wide::new(section), Wide::new(name), Wide::new(file));
    // SAFETY: three texts that end in a zero.
    unsafe { GetPrivateProfileIntW(section.p(), name.p(), missing, file.p()) }
}

/// The driver's newest DLSS version for a feature ("dlss", "dlssd") in %ProgramData%\NVIDIA\NGX.
pub fn newest_driver_dlss(feature: &str) -> Option<String> {
    let versions = win::program_data()?.join("NVIDIA\\NGX\\models").join(feature).join("versions");
    let newest = std::fs::read_dir(versions)
        .ok()?
        .flatten()
        .filter(|e| e.path().is_dir())
        .filter_map(|e| Some((upscaler::driver_folder_number(e.file_name().to_str()?)?, e.path())))
        .max_by_key(|(number, _)| *number)?
        .1;
    let file = std::fs::read_dir(newest.join("files")).ok().and_then(|files| files.flatten().map(|f| f.path()).next());
    driver_dlss_version(&file.unwrap_or_else(|| newest.join("files")))
}

/// A driver DLSS file's version: its own, else its folder's number.
pub fn driver_dlss_version(path: &Path) -> Option<String> {
    win::file_version(path).or_else(|| upscaler::driver_folder_version(&path.to_string_lossy()))
}

/// What Phosphor (EeK's CRT filter) says about itself in a game; docs/flatline-status.md in Phosphor.
#[derive(Clone, Debug, Default, PartialEq)]
pub struct PhosphorStatus {
    pub drawing: bool,
    /// Average GPU time of the filter in ms; negative: not known.
    pub gpu_ms: f32,
    pub version: String,
}

/// A part of memory another program shares, unmapped and closed when dropped.
pub struct Shared {
    view: MEMORY_MAPPED_VIEW_ADDRESS,
    _mapping: Handle,
}

impl Shared {
    /// `size` bytes, or all of it with 0. None when nothing has that name.
    pub fn open(name: &str, access: FILE_MAP, size: usize) -> Option<Self> {
        let name = Wide::new(name);
        // SAFETY: the view is given back in Drop.
        unsafe {
            let mapping = Handle(OpenFileMappingW(access.0, false, name.p()).ok()?);
            let view = MapViewOfFile(mapping.0, access, 0, 0, size);
            (!view.Value.is_null()).then_some(Self { view, _mapping: mapping })
        }
    }

    pub fn at(&self) -> *mut c_void {
        self.view.Value
    }

    /// How many bytes can be read, in whole pages.
    pub fn len(&self) -> usize {
        let mut info = MEMORY_BASIC_INFORMATION::default();
        // SAFETY: asks about our own view.
        let n = unsafe { VirtualQuery(Some(self.view.Value), &mut info, size_of::<MEMORY_BASIC_INFORMATION>()) };
        if n == 0 { 0 } else { info.RegionSize }
    }
}

impl Drop for Shared {
    fn drop(&mut self) {
        // SAFETY: mapped in `open`, unmapped once.
        unsafe { _ = UnmapViewOfFile(self.view) }
    }
}

pub struct Phosphor(Shared);

/// Bytes of its status block that every version has: up to the version text.
const PHOSPHOR_BLOCK: usize = 48;

impl Phosphor {
    pub fn open(pid: u32) -> Option<Self> {
        let shared = Shared::open(&format!("Local\\PhosphorStatus-{pid}"), FILE_MAP_READ, 0)?;
        let phosphor = Self(shared);
        (phosphor.0.len() >= PHOSPHOR_BLOCK && phosphor.word(0) == u32::from_le_bytes(*b"PHOS")).then_some(phosphor)
    }

    fn word(&self, at: usize) -> u32 {
        // SAFETY: inside the block, whose size `open` checked; another program may write it at any moment.
        unsafe { self.0.at().cast::<u32>().add(at).read_volatile() }
    }

    /// The writer makes word 8 odd before and even after each change.
    pub fn read(&self) -> Option<PhosphorStatus> {
        (0..4).find_map(|_| {
            let before = self.word(8);
            std::sync::atomic::fence(std::sync::atomic::Ordering::SeqCst);
            let words: [u32; PHOSPHOR_BLOCK / 4] = std::array::from_fn(|i| self.word(i));
            std::sync::atomic::fence(std::sync::atomic::Ordering::SeqCst);
            if !before.is_multiple_of(2) || self.word(8) != before {
                return None;
            }
            let version = words[9..].iter().flat_map(|w| w.to_le_bytes()).take_while(|b| *b != 0);
            Some(PhosphorStatus {
                drawing: words[3] != 0,
                gpu_ms: f32::from_bits(words[4]),
                version: version.map(char::from).filter(char::is_ascii_graphic).collect(),
            })
        })
    }
}

/// Looks for NVIDIA Reflex in a game's own files, on a thread of its own at the lowest priority: a game that is still
/// loading isn't slowed down.
pub struct ReflexScan;

static SCAN: AtomicU32 = AtomicU32::new(0);
/// (size, date) of each file read, and whether it holds Reflex.
type Seen = HashMap<PathBuf, (u64, Option<SystemTime>, bool)>;
static SEEN: Mutex<Option<Seen>> = Mutex::new(None);

impl ReflexScan {
    /// A newer call ends the one before, which then doesn't answer.
    pub fn start(files: Vec<PathBuf>, done: impl FnOnce(bool) + Send + 'static) {
        let scan = SCAN.fetch_add(1, Relaxed) + 1;
        std::thread::spawn(move || {
            // SAFETY: this thread's own priority.
            unsafe { _ = SetThreadPriority(GetCurrentThread(), THREAD_MODE_BACKGROUND_BEGIN) };
            let current = || SCAN.load(Relaxed) == scan;
            let found = files.iter().any(|f| current() && holds_reflex(f, &current));
            if current() {
                done(found);
            }
        });
    }
}

/// Larger files are data, not code.
const MAX_FILE: u64 = 4 << 30;
/// Longer than the longest name looked for, so one across two pieces is still found.
const OVERLAP: usize = 64;

fn holds_reflex(path: &Path, current: &dyn Fn() -> bool) -> bool {
    let Ok(mut file) = std::fs::File::open(path) else { return false };
    let Ok(about) = file.metadata() else { return false };
    let (size, date) = (about.len(), about.modified().ok());
    if !(64..=MAX_FILE).contains(&size) {
        return false;
    }
    let seen = || SEEN.lock().unwrap_or_else(PoisonError::into_inner);
    if let Some((s, d, found)) = seen().as_ref().and_then(|m| m.get(path))
        && (*s, *d) == (size, date)
    {
        return *found;
    }
    let mut piece = vec![0u8; 1 << 20];
    let mut kept = 0;
    let found = loop {
        if !current() {
            return false;
        }
        match file.read(&mut piece[kept..]) {
            Ok(0) => break false,
            Ok(n) => {
                let end = kept + n;
                if reflex::in_file(&piece[..end]) {
                    break true;
                }
                kept = end.min(OVERLAP);
                piece.copy_within(end - kept..end, 0);
            }
            Err(_) => return false,
        }
    };
    seen().get_or_insert_default().insert(path.to_owned(), (size, date, found));
    found
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn finds_this_programs_dlls_and_environment() {
        let me = std::process::id();
        let modules = module_paths(me).unwrap();
        assert!(modules.iter().any(|m| lower(m).ends_with("\\kernel32.dll")), "{modules:?}");
        assert!(module_paths(0).is_none());
        let environment = environment(me).unwrap();
        assert!(environment.to_uppercase().contains("PATH="));
    }

    #[test]
    fn a_name_across_two_pieces_is_found() {
        let path = std::env::temp_dir().join(format!("flatline-reflex-{}", std::process::id()));
        for at in [0, (1 << 20) - 5, (1 << 20) + 7, 3 << 20] {
            let mut data = vec![0u8; (3 << 20) + 100];
            data[at..at + 13].copy_from_slice(b"PCLStatsEvent");
            std::fs::write(&path, &data).unwrap();
            SEEN.lock().unwrap().take();
            assert!(holds_reflex(&path, &|| true), "at {at}");
        }
        std::fs::write(&path, vec![b'P'; 3 << 20]).unwrap();
        SEEN.lock().unwrap().take();
        assert!(!holds_reflex(&path, &|| true));
        _ = std::fs::remove_file(path);
    }
}
