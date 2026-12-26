//! In a program of its own, because the option is for the whole process.

use appkit::sys::{self, Wide};
use windows::Win32::System::LibraryLoader::LoadLibraryW;

#[test]
fn dlls_next_to_the_exe_are_not_loaded_by_name() {
    let dir = std::env::current_exe().unwrap().parent().unwrap().to_path_buf();
    let windows = std::env::var("SystemRoot").unwrap();
    for name in ["appkit-a.dll", "appkit-b.dll"] {
        std::fs::copy(format!("{windows}\\System32\\version.dll"), dir.join(name)).unwrap();
    }
    // SAFETY: a copy of a DLL of Windows; the name outlives the call.
    let load = |name: &str| unsafe { LoadLibraryW(Wide::new(name).p()) }.is_ok();
    assert!(load("appkit-a.dll"));
    sys::only_windows_dlls();
    assert!(!load("appkit-b.dll"));
    assert!(load("winmm.dll"));
    assert!(load(&dir.join("appkit-b.dll").to_string_lossy()));
}
