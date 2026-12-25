//! HDR facts from Windows for the HDR tab: the display's brightness, the calibration profile, Auto HDR. Only reads, in
//! a few milliseconds: ask when the tab opens, a game starts or the displays change. Also opens links and texts.

use crate::win::{self, Key};
use appkit::sys::{from_wide, system_proc};
use flatline_core::hdr::{self, Display};
use flatline_core::text::lower;
use std::path::Path;
use windows::Win32::Devices::Display::*;
use windows::Win32::Foundation::{ERROR_SUCCESS, HLOCAL, LUID, LocalFree, POINT};
use windows::Win32::Graphics::Dxgi::Common::DXGI_COLOR_SPACE_RGB_FULL_G2084_NONE_P2020;
use windows::Win32::Graphics::Dxgi::{DXGI_OUTPUT_DESC1, IDXGIFactory1, IDXGIOutput6};
use windows::Win32::Graphics::Gdi::{HMONITOR, MONITOR_DEFAULTTOPRIMARY, MonitorFromPoint};
use windows::Win32::System::Com::*;
use windows::Win32::System::Registry::{HKEY_CURRENT_USER, KEY_READ};
use windows::Win32::System::Variant::VARIANT;
use windows::Win32::UI::Shell::*;
use windows::core::{BSTR, GUID, HRESULT, Interface, PWSTR, Result, s, w};

/// The display on `monitor`; a null one means the main display. None: Windows doesn't say.
pub fn read(monitor: HMONITOR) -> Option<Display> {
    let monitor = if monitor.is_invalid() {
        // SAFETY: always answers with a monitor.
        unsafe { MonitorFromPoint(POINT::default(), MONITOR_DEFAULTTOPRIMARY) }
    } else {
        monitor
    };
    let desc = output(monitor)?;
    let nits = |value: f32| value.clamp(0.0, 100_000.0).round() as i32;
    let mut display = Display {
        hdr_on: desc.ColorSpace == DXGI_COLOR_SPACE_RGB_FULL_G2084_NONE_P2020,
        peak_nits: nits(desc.MaxLuminance),
        full_frame_nits: nits(desc.MaxFullFrameLuminance),
        sdr_white_nits: 0,
        calibrated: None,
    };
    if display.hdr_on
        && let Some(path) = path_of(monitor)
    {
        display.sdr_white_nits = sdr_white(&path);
        display.calibrated = calibrated(&path);
    }
    Some(display)
}

/// Loaded on first use, from the System folder only.
fn output(monitor: HMONITOR) -> Option<DXGI_OUTPUT_DESC1> {
    type Create = unsafe extern "system" fn(*const GUID, *mut *mut std::ffi::c_void) -> HRESULT;
    let create = system_proc(w!("dxgi.dll"), s!("CreateDXGIFactory1"))?;
    let mut factory = std::ptr::null_mut();
    // SAFETY: CreateDXGIFactory1's documented signature; on success it hands over one IDXGIFactory1.
    let factory = unsafe {
        let create = std::mem::transmute::<unsafe extern "system" fn() -> isize, Create>(create);
        create(&IDXGIFactory1::IID, &mut factory).ok().ok()?;
        (!factory.is_null()).then(|| IDXGIFactory1::from_raw(factory))?
    };
    // SAFETY: plain questions to live objects; both lists end with an error.
    unsafe {
        for adapter in (0..64).map_while(|i| factory.EnumAdapters1(i).ok()) {
            for output in (0..64).map_while(|i| adapter.EnumOutputs(i).ok()) {
                let desc = output.cast::<IDXGIOutput6>().and_then(|output| output.GetDesc1());
                if let Some(desc) = desc.ok().filter(|desc| desc.Monitor == monitor) {
                    return Some(desc);
                }
            }
        }
    }
    None
}

/// A monitor in Windows' display configuration.
struct DisplayPath {
    adapter: LUID,
    source: u32,
    target: u32,
}

fn path_of(monitor: HMONITOR) -> Option<DisplayPath> {
    let device = win::monitor(monitor)?.device;
    let (mut path_count, mut mode_count) = (0, 0);
    // SAFETY: both lists are as long as Windows asked for.
    let paths = unsafe {
        let ok = GetDisplayConfigBufferSizes(QDC_ONLY_ACTIVE_PATHS, &mut path_count, &mut mode_count);
        if ok != ERROR_SUCCESS || path_count > 1024 || mode_count > 4096 {
            return None;
        }
        let mut paths = vec![DISPLAYCONFIG_PATH_INFO::default(); path_count as usize];
        let mut modes = vec![DISPLAYCONFIG_MODE_INFO::default(); mode_count as usize];
        let (paths_at, modes_at) = (paths.as_mut_ptr(), modes.as_mut_ptr());
        QueryDisplayConfig(QDC_ONLY_ACTIVE_PATHS, &mut path_count, paths_at, &mut mode_count, modes_at, None)
            .ok()
            .ok()?;
        paths.truncate(path_count as usize);
        paths
    };
    paths.iter().find_map(|path| {
        let mut name = DISPLAYCONFIG_SOURCE_DEVICE_NAME {
            header: DISPLAYCONFIG_DEVICE_INFO_HEADER {
                r#type: DISPLAYCONFIG_DEVICE_INFO_GET_SOURCE_NAME,
                size: size_of::<DISPLAYCONFIG_SOURCE_DEVICE_NAME>() as u32,
                adapterId: path.sourceInfo.adapterId,
                id: path.sourceInfo.id,
            },
            ..Default::default()
        };
        // SAFETY: the header says the size and what is asked.
        let status = unsafe { DisplayConfigGetDeviceInfo(&mut name.header) };
        (status == 0 && from_wide(&name.viewGdiDeviceName).eq_ignore_ascii_case(&device)).then_some(DisplayPath {
            adapter: path.sourceInfo.adapterId,
            source: path.sourceInfo.id,
            target: path.targetInfo.id,
        })
    })
}

/// Windows' "SDR content brightness"; 0: not known.
fn sdr_white(path: &DisplayPath) -> i32 {
    let mut white = DISPLAYCONFIG_SDR_WHITE_LEVEL {
        header: DISPLAYCONFIG_DEVICE_INFO_HEADER {
            r#type: DISPLAYCONFIG_DEVICE_INFO_GET_SDR_WHITE_LEVEL,
            size: size_of::<DISPLAYCONFIG_SDR_WHITE_LEVEL>() as u32,
            adapterId: path.adapter,
            id: path.target,
        },
        ..Default::default()
    };
    // SAFETY: the header says the size and what is asked.
    let ok = unsafe { DisplayConfigGetDeviceInfo(&mut white.header) } == 0;
    // 1000 is 80 nits.
    if ok { (f64::from(white.SDRWhiteLevel) * 0.08).round() as i32 } else { 0 }
}

/// Whether a Windows HDR Calibration profile is the display's default; None: Windows can't say (before Windows 11).
fn calibrated(path: &DisplayPath) -> Option<bool> {
    type GetDefault = unsafe extern "system" fn(i32, LUID, u32, i32, i32, *mut PWSTR) -> HRESULT;
    /// CPT_ICC and CPST_EXTENDED_DISPLAY_COLOR_MODE: the profile for HDR.
    const ICC: i32 = 0;
    const HDR: i32 = 8;
    let get = system_proc(w!("mscms.dll"), s!("ColorProfileGetDisplayDefault"))?;
    // SAFETY: ColorProfileGetDisplayDefault's documented signature.
    let get = unsafe { std::mem::transmute::<unsafe extern "system" fn() -> isize, GetDefault>(get) };
    // For this user, else for everyone.
    Some([1, 0].into_iter().any(|scope| {
        let mut name = PWSTR::null();
        // SAFETY: on success it hands over a text, which is freed once.
        unsafe {
            let ok = get(scope, path.adapter, path.source, ICC, HDR, &mut name).is_ok();
            let found = ok && !name.is_null() && *name.0 != 0;
            _ = LocalFree(Some(HLOCAL(name.0.cast())));
            found
        }
    }))
}

/// Windows Auto HDR for all games (Settings > System > Display > Graphics).
pub fn auto_hdr_on() -> bool {
    let key = Key::open(HKEY_CURRENT_USER, "Software\\Microsoft\\DirectX\\UserGpuPreferences");
    let text = key.and_then(|key| key.text("", "DirectXUserGlobalSettings"));
    text.is_some_and(|text| hdr::auto_hdr_on(&text))
}

/// Windows Auto HDR forced on for the game at this path.
pub fn auto_hdr_forced(game: &str) -> bool {
    auto_hdr_forced_in("Software\\Microsoft\\Direct3D", game)
}

fn auto_hdr_forced_in(place: &str, game: &str) -> bool {
    if game.is_empty() {
        return false;
    }
    let Some(root) = Key::open_for(HKEY_CURRENT_USER, place, KEY_READ) else { return false };
    let game = lower(game);
    root.keys().iter().filter(|name| lower(name).starts_with("application")).any(|name| {
        root.text(name, "Name").is_some_and(|path| lower(&path) == game)
            && root.text(name, "D3DBehaviors").is_some_and(|text| hdr::auto_hdr_forced(&text))
    })
}

// ---- links ----

/// Opens a web, Microsoft Store or Windows Settings link through the desktop's own Explorer, so the browser doesn't get
/// Flatline's administrator rights. False: another kind of link, or no Explorer; nothing is opened then.
pub fn open_link(url: &str) -> bool {
    let known = ["https://", "ms-windows-store://", "ms-settings:"].iter().any(|start| url.starts_with(start));
    known && open_as_user(url).is_ok()
}

/// The same for a .txt file, in the user's editor.
pub fn open_text_file(file: &Path) -> bool {
    file.extension().is_some_and(|e| e.eq_ignore_ascii_case("txt")) && open_as_user(&file.to_string_lossy()).is_ok()
}

/// Asks the running desktop to do it (Raymond Chen's way), because this program runs as administrator.
fn open_as_user(target: &str) -> Result<()> {
    // SAFETY: COM is initialized for the time it is used here; every object is dropped before CoUninitialize.
    unsafe {
        let init = CoInitializeEx(None, COINIT_APARTMENTTHREADED);
        let done = (|| {
            let windows: IShellWindows = CoCreateInstance(&ShellWindows, None, CLSCTX_LOCAL_SERVER)?;
            let (none, mut window) = (VARIANT::default(), 0);
            let desktop = windows.FindWindowSW(&none, &none, SWC_DESKTOP, &mut window, SWFO_NEEDDISPATCH)?;
            let browser: IShellBrowser = desktop.cast::<IServiceProvider>()?.QueryService(&SID_STopLevelBrowser)?;
            let view: IDispatch = browser.QueryActiveShellView()?.GetItemObject(SVGIO_BACKGROUND)?;
            let shell: IShellDispatch2 = view.cast::<IShellFolderViewDual>()?.Application()?.cast()?;
            shell.ShellExecute(&BSTR::from(target), &none, &none, &none, &none)
        })();
        if init.is_ok() {
            CoUninitialize();
        }
        done
    }
}

#[cfg(test)]
mod tests {
    use super::*;
    use appkit::sys::Wide;
    use windows::Win32::System::Registry::*;

    #[test]
    fn reads_without_hdr_or_a_display() {
        let display = read(HMONITOR::default());
        println!("{display:?}");
        assert!(display.is_none_or(|d| d.hdr_on || d.calibrated.is_none()));
        assert!(read(HMONITOR(0x7FFF_FFF0 as *mut _)).is_none());
        _ = (path_of(HMONITOR::default()).is_none(), auto_hdr_on());
        let path = DisplayPath { adapter: LUID::default(), source: 9, target: 9 };
        assert_eq!((sdr_white(&path), calibrated(&path).unwrap_or(false)), (0, false));
    }

    #[test]
    fn opens_only_links_and_texts() {
        for url in ["http://example.com", "file:///C:/a.exe", "C:\\a.exe", "", " https://example.com"] {
            assert!(!open_link(url), "{url}");
        }
        for file in ["a.exe", "a.txt.exe", "txt"] {
            assert!(!open_text_file(Path::new(file)), "{file}");
        }
    }

    #[test]
    fn finds_the_game_that_auto_hdr_is_forced_for() {
        let place = format!("Software\\Flatline-test-{}-auto-hdr", std::process::id());
        for (name, path, text) in [
            ("Application0", "C:\\Games\\One.exe", "BufferUpgradeOverride=1"),
            ("Application1", "C:\\Games\\Two.exe", "BufferUpgradeOverride=0"),
            ("Other", "C:\\Games\\Three.exe", "BufferUpgradeOverride=1"),
        ] {
            for (value, text) in [("Name", path), ("D3DBehaviors", text)] {
                let text = Wide::new(text);
                let (key, value) = (Wide::new(format!("{place}\\{name}")), Wide::new(value));
                let size = text.text().len() as u32 * 2 + 2;
                // SAFETY: writes a text with its closing zero to this test's own key.
                let ok = unsafe {
                    RegSetKeyValueW(HKEY_CURRENT_USER, key.p(), value.p(), REG_SZ.0, Some(text.p().0.cast()), size)
                };
                ok.ok().unwrap();
            }
        }
        assert!(auto_hdr_forced_in(&place, "c:\\games\\ONE.exe"));
        for other in ["C:\\Games\\Two.exe", "C:\\Games\\Three.exe", "One.exe", ""] {
            assert!(!auto_hdr_forced_in(&place, other), "{other}");
        }
        // SAFETY: removes this test's own key.
        unsafe { RegDeleteTreeW(HKEY_CURRENT_USER, Wide::new(&place).p()).ok().unwrap() };
    }
}
