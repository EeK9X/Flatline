//! AMD and Intel graphics cards, asked through their own drivers: AMD's ADL (atiadlxx.dll) and Intel's IGCL
//! (ControlLib.dll). Only reads. Nothing keeps running: each `read` asks once and lets go.
//!
//! AMD's layouts follow its public headers (MIT, Copyright (c) 2016 - 2022 Advanced Micro Devices, Inc.,
//! github.com/GPUOpen-LibrariesAndSDKs/display-library).

// Each field or variable already names the function's signature.
#![allow(clippy::missing_transmute_annotations)]

use crate::drs::ascii;
use appkit::sys::from_wide;
use flatline_core::other_gpu::{ARC_OFF, Chill, Display, Gpu, Vendor};
use std::ffi::{c_int, c_void};
use std::ptr::null_mut;
use windows::Win32::Foundation::HMODULE;
use windows::Win32::Graphics::Gdi::{DISPLAY_DEVICE_PRIMARY_DEVICE, DISPLAY_DEVICEW, EnumDisplayDevicesW};
use windows::Win32::System::LibraryLoader::{GetProcAddress, LOAD_LIBRARY_SEARCH_SYSTEM32, LoadLibraryExW};
use windows::core::{PCSTR, PCWSTR, s, w};

type Handle = *mut c_void;

/// The AMD card, else the Intel one. Ask only when there is no NVIDIA card.
pub fn read() -> Option<Gpu> {
    amd().or_else(intel)
}

/// From the System folder only. Never unloaded: both start threads of their own.
fn load(file: PCWSTR) -> Option<HMODULE> {
    // SAFETY: a driver's DLL from Windows' own folder.
    unsafe { LoadLibraryExW(file, None, LOAD_LIBRARY_SEARCH_SYSTEM32).ok() }
}

fn function(dll: HMODULE, name: PCSTR) -> Option<unsafe extern "system" fn() -> isize> {
    // SAFETY: only looks a name up.
    unsafe { GetProcAddress(dll, name) }
}

/// Fills a table of functions by name; without one of them there is no table.
macro_rules! table {
    ($dll:expr, $type:ident { $($field:ident: $name:literal),* $(,)? }) => {
        (|| Some($type { $(
            // SAFETY: the function of this name has the field's signature.
            $field: unsafe { std::mem::transmute(function($dll, s!($name))?) }
        ),* }))()
    };
}

// ---- AMD ----

mod adl {
    #[repr(C)]
    #[derive(Clone, Copy)]
    pub struct Adapter {
        pub size: i32,
        pub index: i32,
        pub id: [u8; 256],
        pub place: [i32; 3],
        pub vendor: i32,
        pub name: [u8; 256],
        pub display: [u8; 256],
        pub present: i32,
        pub exist: i32,
        pub paths: [[u8; 256]; 3],
        pub display_index: i32,
    }
    const _: () = assert!(size_of::<Adapter>() == 1572);

    #[repr(C)]
    #[derive(Clone, Copy)]
    pub struct Display {
        pub index: i32,
        pub physical_index: i32,
        pub adapter: i32,
        pub physical_adapter: i32,
        pub controller: i32,
        pub names: [[u8; 256]; 2],
        pub kinds: [i32; 3],
        pub mask: i32,
        pub state: i32,
    }
    const _: () = assert!(size_of::<Display>() == 552);

    #[repr(C)]
    #[derive(Clone, Copy, Default)]
    pub struct Chill {
        pub hotkey: i32,
        pub on: i32,
        pub min_fps: i32,
        pub max_fps: i32,
        pub limits: [i32; 3],
    }
    const _: () = assert!(size_of::<Chill>() == 28);
}

type Alloc = extern "system" fn(c_int) -> Handle;

struct Adl {
    create: unsafe extern "C" fn(Alloc, c_int, *mut Handle) -> c_int,
    destroy: unsafe extern "C" fn(Handle) -> c_int,
    count: unsafe extern "C" fn(Handle, *mut c_int) -> c_int,
    adapters: unsafe extern "C" fn(Handle, *mut adl::Adapter, c_int) -> c_int,
    displays: unsafe extern "C" fn(Handle, c_int, *mut c_int, *mut *mut adl::Display, c_int) -> c_int,
    free_sync: unsafe extern "C" fn(Handle, c_int, c_int, *mut c_int, *mut c_int, *mut c_int, *mut c_int) -> c_int,
}

/// Newer drivers only.
struct AdlChill {
    caps: unsafe extern "C" fn(Handle, c_int, *mut c_int, *mut c_int) -> c_int,
    get: unsafe extern "C" fn(Handle, c_int, *mut adl::Chill) -> c_int,
}

/// Bytes in front of each block, for its size.
const HEAD: usize = 16;

fn layout(size: usize) -> Option<std::alloc::Layout> {
    std::alloc::Layout::from_size_align(size.checked_add(HEAD)?, HEAD).ok()
}

/// ADL asks its caller for memory, which `Adl::displays` gives back.
extern "system" fn alloc(size: c_int) -> Handle {
    let size = usize::try_from(size).unwrap_or(0);
    let Some(layout) = layout(size).filter(|_| size > 0) else { return null_mut() };
    // SAFETY: the layout is never empty, and its first bytes hold its size for `free`.
    unsafe {
        let at = std::alloc::alloc_zeroed(layout);
        if at.is_null() {
            return null_mut();
        }
        at.cast::<usize>().write(size);
        at.add(HEAD).cast()
    }
}

/// # Safety
/// `at` must be null or come from `alloc`, and is gone after this.
unsafe fn free(at: Handle) {
    if at.is_null() {
        return;
    }
    // SAFETY: as promised above, so the size stands in front of it.
    unsafe {
        let start = at.cast::<u8>().sub(HEAD);
        if let Some(layout) = layout(start.cast::<usize>().read()) {
            std::alloc::dealloc(start, layout);
        }
    }
}

fn amd() -> Option<Gpu> {
    let dll = load(w!("atiadlxx.dll"))?;
    let adl = table!(
        dll,
        Adl {
            create: "ADL2_Main_Control_Create",
            destroy: "ADL2_Main_Control_Destroy",
            count: "ADL2_Adapter_NumberOfAdapters_Get",
            adapters: "ADL2_Adapter_AdapterInfo_Get",
            displays: "ADL2_Display_DisplayInfo_Get",
            free_sync: "ADL2_Display_FreeSyncState_Get",
        }
    )?;
    let chill = table!(dll, AdlChill { caps: "ADL2_Chill_Caps_Get", get: "ADL2_CHILL_SettingsX2_Get" });
    read_amd(&adl, chill.as_ref())
}

/// ADL's answers: 0 is fine, above it are remarks, below it are errors.
fn read_amd(adl: &Adl, chill: Option<&AdlChill>) -> Option<Gpu> {
    let mut context = null_mut();
    // SAFETY: starts ADL with the memory function above; 1: only adapters that are there.
    if unsafe { (adl.create)(alloc, 1, &mut context) } < 0 || context.is_null() {
        return None;
    }
    let gpu = adl.gpu(context, chill);
    // SAFETY: made above, and not used after this.
    unsafe { (adl.destroy)(context) };
    gpu
}

impl Adl {
    fn gpu(&self, context: Handle, chill: Option<&AdlChill>) -> Option<Gpu> {
        let adapters = self.adapters(context);
        let mut name = ascii(&adapters.first()?.name);
        let mut displays = Vec::new();
        for adapter in &adapters {
            for display in self.displays(context, adapter.index) {
                if displays.is_empty() {
                    // The card that shows the picture.
                    name = ascii(&adapter.name);
                }
                displays.push(self.free_sync(context, adapter.index, display));
            }
        }
        let chill = chill.and_then(|chill| adapters.iter().find_map(|a| chill.read(context, a.index)));
        Some(Gpu { vendor: Vendor::Amd, name, displays, chill })
    }

    /// One entry for each picture output; a card has several.
    fn adapters(&self, context: Handle) -> Vec<adl::Adapter> {
        let mut count = 0;
        // SAFETY: writes one number.
        if unsafe { (self.count)(context, &mut count) } < 0 || !(1..=256).contains(&count) {
            return Vec::new();
        }
        // SAFETY: only numbers and letters inside, so all zeros is a valid value.
        let mut all = vec![unsafe { std::mem::zeroed::<adl::Adapter>() }; count as usize];
        let bytes = size_of_val(&all[..]) as c_int;
        // SAFETY: the list and its size in bytes match.
        if unsafe { (self.adapters)(context, all.as_mut_ptr(), bytes) } < 0 {
            return Vec::new();
        }
        // ADL gives AMD's vendor number, 0x1002, as 1002.
        all.retain(|a| a.present != 0 && matches!(a.vendor, 1002 | 0x1002));
        all
    }

    /// The numbers of the displays in use on one output.
    fn displays(&self, context: Handle, adapter: c_int) -> Vec<c_int> {
        /// Connected, and showing a picture.
        const IN_USE: i32 = 3;
        let (mut count, mut list) = (0, null_mut());
        // SAFETY: ADL makes the list with `alloc`; it is copied before `free`, which takes null too.
        unsafe {
            let ok = (self.displays)(context, adapter, &mut count, &mut list, 0) >= 0;
            let mut found = Vec::new();
            if ok && !list.is_null() && (1..=256).contains(&count) {
                let all = std::slice::from_raw_parts(list, count as usize);
                found
                    .extend(all.iter().filter(|d| d.state & IN_USE == IN_USE && d.adapter == adapter).map(|d| d.index));
            }
            free(list.cast());
            found
        }
    }

    fn free_sync(&self, context: Handle, adapter: c_int, display: c_int) -> Display {
        let (mut now, mut wanted, mut min, mut max) = (0, 0, 0, 0);
        // SAFETY: writes four numbers. The rates are in millionths of a hertz.
        let status = unsafe { (self.free_sync)(context, adapter, display, &mut now, &mut wanted, &mut min, &mut max) };
        if status < 0 || max <= 0 {
            return Display::default();
        }
        let hz = |micro: c_int| f64::from(micro) / 1e6;
        Display { supported: true, on: now != 0, min_hz: hz(min), max_hz: hz(max), arc_profile: 0 }
    }
}

impl AdlChill {
    fn read(&self, context: Handle, adapter: c_int) -> Option<Chill> {
        let (mut supported, mut checked) = (0, 0);
        let mut chill = adl::Chill::default();
        // SAFETY: writes two numbers, then one layout.
        unsafe {
            if (self.caps)(context, adapter, &mut supported, &mut checked) >= 0 && checked != 0 && supported == 0 {
                return None;
            }
            if (self.get)(context, adapter, &mut chill) < 0 {
                return None;
            }
        }
        Some(Chill { on: chill.on != 0, min_fps: chill.min_fps, max_fps: chill.max_fps })
    }
}

// ---- Intel ----

mod igcl {
    #[repr(C)]
    #[derive(Default)]
    pub struct Init {
        pub size: u32,
        pub version: u8,
        pub app_version: u32,
        pub flags: u32,
        pub supported_version: u32,
        pub app: [u32; 4],
    }
    const _: () = assert!(size_of::<Init>() == 36);

    #[repr(C)]
    #[derive(Default)]
    pub struct Monitor {
        pub size: u32,
        pub version: u8,
        pub supported: u8,
        pub min_hz: f32,
        pub max_hz: f32,
        pub steps: [u32; 2],
    }
    const _: () = assert!(size_of::<Monitor>() == 24);

    #[repr(C)]
    #[derive(Default)]
    pub struct Profile {
        pub size: u32,
        pub version: u8,
        pub profile: i32,
        pub max_hz: f32,
        pub min_hz: f32,
        pub steps: [u32; 2],
    }
    const _: () = assert!(size_of::<Profile>() == 28);
}

type List = unsafe extern "C" fn(Handle, *mut u32, *mut Handle) -> u32;

struct Igcl {
    init: unsafe extern "C" fn(*mut igcl::Init, *mut Handle) -> u32,
    close: unsafe extern "C" fn(Handle) -> u32,
    devices: List,
    outputs: List,
    monitor: unsafe extern "C" fn(Handle, *mut igcl::Monitor) -> u32,
    profile: unsafe extern "C" fn(Handle, *mut igcl::Profile) -> u32,
}

fn intel() -> Option<Gpu> {
    let igcl = table!(
        load(w!("ControlLib.dll"))?,
        Igcl {
            init: "ctlInit",
            close: "ctlClose",
            devices: "ctlEnumerateDevices",
            outputs: "ctlEnumerateDisplayOutputs",
            monitor: "ctlGetIntelArcSyncInfoForMonitor",
            profile: "ctlGetIntelArcSyncProfile",
        }
    )?;
    read_intel(&igcl)
}

fn read_intel(igcl: &Igcl) -> Option<Gpu> {
    // Interface 1.1.
    let mut args = igcl::Init { size: size_of::<igcl::Init>() as u32, app_version: 1 << 16 | 1, ..Default::default() };
    let mut api = null_mut();
    // SAFETY: `args` says its size; the answer is closed below.
    if unsafe { (igcl.init)(&mut args, &mut api) } != 0 || api.is_null() {
        return None;
    }
    let devices = handles(igcl.devices, api);
    let displays = devices.iter().flat_map(|d| handles(igcl.outputs, *d)).filter_map(|o| igcl.display(o)).collect();
    // SAFETY: opened above, and not used after this.
    unsafe { (igcl.close)(api) };
    let name = || display_card("VEN_8086").unwrap_or_else(|| "Intel graphics".into());
    (!devices.is_empty()).then(|| Gpu { vendor: Vendor::Intel, name: name(), displays, chill: None })
}

fn handles(list: List, of: Handle) -> Vec<Handle> {
    let mut count = 0;
    // SAFETY: without a list, it says how many there are.
    if unsafe { list(of, &mut count, null_mut()) } != 0 || !(1..=64).contains(&count) {
        return Vec::new();
    }
    let mut out = vec![null_mut(); count as usize];
    // SAFETY: the list has room for `count`.
    if unsafe { list(of, &mut count, out.as_mut_ptr()) } != 0 {
        return Vec::new();
    }
    out.truncate(count as usize);
    out
}

impl Igcl {
    /// None: an output without a screen.
    fn display(&self, output: Handle) -> Option<Display> {
        let mut monitor = igcl::Monitor { size: size_of::<igcl::Monitor>() as u32, ..Default::default() };
        let mut profile = igcl::Profile { size: size_of::<igcl::Profile>() as u32, ..Default::default() };
        // SAFETY: each layout says its size.
        unsafe {
            if (self.monitor)(output, &mut monitor) != 0 {
                return None;
            }
            if monitor.supported == 0 || monitor.max_hz.is_nan() || monitor.max_hz <= 0.0 {
                return Some(Display::default());
            }
            if (self.profile)(output, &mut profile) != 0 {
                profile.profile = 0;
            }
        }
        Some(Display {
            supported: true,
            on: profile.profile != ARC_OFF,
            min_hz: monitor.min_hz.into(),
            max_hz: monitor.max_hz.into(),
            arc_profile: profile.profile,
        })
    }
}

/// Windows' name for the card of one maker, by its hardware id: the one with the main display, else the first.
fn display_card(vendor: &str) -> Option<String> {
    let mut name = None;
    for i in 0..64 {
        let mut d = DISPLAY_DEVICEW { cb: size_of::<DISPLAY_DEVICEW>() as u32, ..Default::default() };
        // SAFETY: cb says how much may be written.
        if !unsafe { EnumDisplayDevicesW(None, i, &mut d, 0) }.as_bool() {
            break;
        }
        let main = d.StateFlags.contains(DISPLAY_DEVICE_PRIMARY_DEVICE);
        if from_wide(&d.DeviceID).contains(vendor) && (name.is_none() || main) {
            name = Some(from_wide(&d.DeviceString));
        }
    }
    name
}

#[cfg(test)]
mod tests {
    use super::*;

    unsafe extern "C" fn create(alloc: Alloc, _: c_int, out: *mut Handle) -> c_int {
        assert!(alloc(-1).is_null() && alloc(0).is_null());
        // SAFETY: the caller's handle.
        unsafe { *out = 1 as Handle };
        0
    }
    unsafe extern "C" fn destroy(_: Handle) -> c_int {
        0
    }
    unsafe extern "C" fn count(_: Handle, out: *mut c_int) -> c_int {
        // SAFETY: the caller's number.
        unsafe { *out = 3 };
        0
    }
    unsafe extern "C" fn too_many(_: Handle, out: *mut c_int) -> c_int {
        // SAFETY: the caller's number.
        unsafe { *out = i32::MAX };
        0
    }
    /// An Intel output first, then two of an AMD card; the screens are on the last one.
    unsafe extern "C" fn adapters(_: Handle, out: *mut adl::Adapter, bytes: c_int) -> c_int {
        assert_eq!(bytes, 3 * 1572);
        // SAFETY: the caller's list of three.
        for (i, a) in unsafe { std::slice::from_raw_parts_mut(out, 3) }.iter_mut().enumerate() {
            (a.index, a.present, a.vendor) = (i as i32, 1, if i == 0 { 8086 } else { 1002 });
            a.name[..6].copy_from_slice(if i == 2 { b"Card B" } else { b"Card A" });
        }
        0
    }
    unsafe extern "C" fn displays(
        _: Handle,
        adapter: c_int,
        count: *mut c_int,
        out: *mut *mut adl::Display,
        _: c_int,
    ) -> c_int {
        let list = alloc(4 * 552).cast::<adl::Display>();
        // SAFETY: room for four, and the caller's two places.
        unsafe {
            for i in 0..4 {
                let state = if i == 1 { 1 } else { 0x13 };
                (*list.add(i)).index = i as i32;
                (*list.add(i)).adapter = if i == 2 { 0 } else { 2 };
                (*list.add(i)).state = state;
            }
            (*count, *out) = (4, list);
        }
        if adapter == 2 { 0 } else { -1 }
    }
    unsafe extern "C" fn free_sync(
        _: Handle,
        _: c_int,
        display: c_int,
        now: *mut c_int,
        _: *mut c_int,
        min: *mut c_int,
        max: *mut c_int,
    ) -> c_int {
        // SAFETY: the caller's numbers.
        unsafe { (*now, *min, *max) = (1, 48_000_000, 144_000_000) };
        if display == 0 { 0 } else { -8 }
    }
    unsafe extern "C" fn caps(_: Handle, adapter: c_int, supported: *mut c_int, checked: *mut c_int) -> c_int {
        // SAFETY: the caller's numbers.
        unsafe { (*supported, *checked) = ((adapter == 2).into(), 1) };
        0
    }
    unsafe extern "C" fn chill(_: Handle, _: c_int, out: *mut adl::Chill) -> c_int {
        // SAFETY: the caller's layout.
        unsafe { *out = adl::Chill { on: 1, min_fps: 60, max_fps: 120, ..Default::default() } };
        0
    }

    #[test]
    fn reads_an_amd_card() {
        let mut api = Adl { create, destroy, count, adapters, displays, free_sync };
        let gpu = read_amd(&api, Some(&AdlChill { caps, get: chill })).unwrap();
        assert_eq!((gpu.vendor, gpu.name.as_str()), (Vendor::Amd, "Card B"));
        let [first, second] = gpu.displays[..] else { panic!("{:?}", gpu.displays) };
        assert_eq!((first.supported, first.on, first.min_hz, first.max_hz), (true, true, 48.0, 144.0));
        assert!(!second.supported);
        let chill = gpu.chill.unwrap();
        assert_eq!((chill.on, chill.min_fps, chill.max_fps), (true, 60, 120));
        assert!(read_amd(&api, None).unwrap().chill.is_none());
        api.count = too_many;
        assert!(read_amd(&api, None).is_none());
    }

    unsafe extern "C" fn init(args: *mut igcl::Init, out: *mut Handle) -> u32 {
        // SAFETY: the caller's layout and handle.
        unsafe {
            assert_eq!((*args).size, 36);
            *out = 1 as Handle;
        }
        0
    }
    unsafe extern "C" fn close(_: Handle) -> u32 {
        0
    }
    unsafe extern "C" fn two(_: Handle, count: *mut u32, out: *mut Handle) -> u32 {
        // SAFETY: the caller's number, and room for two when there is a list.
        unsafe {
            *count = 2;
            if !out.is_null() {
                (*out, *out.add(1)) = (1 as Handle, 2 as Handle);
            }
        }
        0
    }
    unsafe extern "C" fn none(_: Handle, count: *mut u32, _: *mut Handle) -> u32 {
        // SAFETY: the caller's number.
        unsafe { *count = 0 };
        0
    }
    unsafe extern "C" fn monitor(output: Handle, out: *mut igcl::Monitor) -> u32 {
        // SAFETY: the caller's layout.
        let out = unsafe { &mut *out };
        (out.supported, out.min_hz, out.max_hz) = (1, 48.0, 165.0);
        (output as usize - 1) as u32
    }
    unsafe extern "C" fn profile(_: Handle, out: *mut igcl::Profile) -> u32 {
        // SAFETY: the caller's layout.
        unsafe { (*out).profile = ARC_OFF };
        0
    }

    #[test]
    fn reads_an_intel_card() {
        let mut api = Igcl { init, close, devices: two, outputs: two, monitor, profile };
        let gpu = read_intel(&api).unwrap();
        assert_eq!(gpu.vendor, Vendor::Intel);
        assert_eq!(gpu.displays.len(), 2, "one screen on each device, one output empty");
        let d = gpu.displays[0];
        assert_eq!((d.supported, d.on, d.max_hz, d.arc_profile), (true, false, 165.0, ARC_OFF));
        api.devices = none;
        assert!(read_intel(&api).is_none());
    }

    #[test]
    fn nothing_here_is_not_an_error() {
        if let Some(gpu) = read() {
            eprintln!("this PC has {gpu:?}");
        }
    }
}
