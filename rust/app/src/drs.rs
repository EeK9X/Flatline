//! NVIDIA driver settings (DRS) through the driver's own nvapi64.dll: the driver's frame cap, fixed refresh for apps
//! that flicker, the Vulkan/OpenGL present method, and what the driver does with DLSS. Nothing touches a game: the
//! driver reads these values itself, as if they were set in NVIDIA Control Panel.
//!
//! Before a value is changed, what was there goes into an undo note in the Data folder. The note stays until the driver
//! has saved the undo. Layouts follow NVIDIA's public headers (MIT, `third_party/nvapi`).
//!
//! Calls take up to hundreds of milliseconds, so the app asks through `Worker`. Uninstall uses `Drs` directly.

// Each field or variable already names the function's signature.
#![allow(clippy::missing_transmute_annotations)]

use appkit::fsx::{self, ReadError};
use appkit::sys::{copy_wide, from_wide};
use flatline_core::gsync::PRESENT_LAYERED;
use flatline_core::rules::{DriverBackup, DriverValue};
use flatline_core::text::lower;
use std::collections::VecDeque;
use std::ffi::c_void;
use std::path::{Path, PathBuf};
use std::sync::{Arc, Condvar, Mutex, MutexGuard, PoisonError};
use std::thread::JoinHandle;
use windows::Win32::System::LibraryLoader::{GetProcAddress, LOAD_LIBRARY_SEARCH_SYSTEM32, LoadLibraryExW};
use windows::core::{s, w};

/// The undo notes, in the Data folder.
pub const CAPS_NOTE: &str = "driver-backup.ini";
pub const FIXED_NOTE: &str = "fixed-refresh-backup.ini";
pub const PRESENT_NOTE: &str = "present-method-backup.ini";

/// Max Frame Rate, as NVIDIA Control Panel shows it.
const FRAME_CAP: u32 = 0x1083_5002;
const FRAME_CAP_MAX: u32 = 0x3FF;
/// "Monitor Technology" of one app: two values that belong together.
const MONITOR_TECHNOLOGY: [u32; 2] = [0x10A8_79CF, 0x10A8_79AC];
const FIXED_REFRESH: u32 = 4;
const PRESENT_METHOD: u32 = 0x20D6_90F8;
const PRESENT_AUTO: i32 = 2;
/// The NVIDIA app's DLSS override: a preset for each part, and whether the driver supplies its own file.
const SR_PRESET: u32 = 0x10E4_1DF3;
const RR_PRESET: u32 = 0x10E4_1DF7;
const FG_PRESET: u32 = 0x10E4_1DF1;
const SR_DRIVER: u32 = 0x10E4_1E01;
const RR_DRIVER: u32 = 0x10E4_1E02;
const FG_DRIVER: u32 = 0x10E4_1E03;
const RTX_HDR: u32 = 0x00DD_48FB;

// ---- the driver's own functions ----

/// Asks nvapi64.dll for a function by number.
pub type Query = unsafe extern "C" fn(u32) -> *const c_void;

const LIBRARY_NOT_FOUND: i32 = -2;
const NO_IMPLEMENTATION: i32 = -3;
const DEVICE_NOT_FOUND: i32 = -6;
const WRONG_VERSION: i32 = -9;
const SETTING_NOT_FOUND: i32 = -160;
const PROFILE_NOT_FOUND: i32 = -163;
const EXECUTABLE_NOT_FOUND: i32 = -166;

/// Starts nvapi64.dll. The error is NVIDIA's status number. The file is never unloaded: it runs threads of its own.
pub fn connect() -> Result<Query, i32> {
    // SAFETY: the driver's DLL, from the System folder only. The one name it exports has this signature.
    let query: Query = unsafe {
        let dll =
            LoadLibraryExW(w!("nvapi64.dll"), None, LOAD_LIBRARY_SEARCH_SYSTEM32).map_err(|_| LIBRARY_NOT_FOUND)?;
        std::mem::transmute(GetProcAddress(dll, s!("nvapi_QueryInterface")).ok_or(LIBRARY_NOT_FOUND)?)
    };
    // SAFETY: 0x0150E828 is NvAPI_Initialize, which takes nothing and may be called many times.
    let status = unsafe {
        let start = query(0x0150_E828);
        if start.is_null() {
            return Err(NO_IMPLEMENTATION);
        }
        std::mem::transmute::<*const c_void, extern "C" fn() -> i32>(start)()
    };
    if status == 0 { Ok(query) } else { Err(status) }
}

/// NVIDIA's layouts, and the version word each starts with: its size, and its version from bit 16 up.
mod raw {
    pub const LONG: usize = 2048;
    pub type Name = [u16; LONG];
    pub type Handle = *mut std::ffi::c_void;

    pub const fn version<T>(number: u32) -> u32 {
        size_of::<T>() as u32 | number << 16
    }

    /// NVDRS_SETTING_V1. Its two values are unions of 4,100 bytes; Flatline uses the number at their start.
    #[repr(C)]
    pub struct Setting {
        pub version: u32,
        pub name: Name,
        pub id: u32,
        /// 0: a number.
        pub kind: u32,
        pub location: u32,
        pub predefined: u32,
        pub predefined_valid: u32,
        pub default: u32,
        default_rest: [u8; 4096],
        pub value: u32,
        value_rest: [u8; 4096],
    }
    const _: () = assert!(size_of::<Setting>() == 12_320 && std::mem::offset_of!(Setting, value) == 8_220);

    /// NVDRS_PROFILE_V1
    #[repr(C)]
    pub struct Profile {
        pub version: u32,
        pub name: Name,
        pub gpus: u32,
        pub predefined: u32,
        pub apps: u32,
        pub settings: u32,
    }
    const _: () = assert!(size_of::<Profile>() == 4_116);

    /// NVDRS_APPLICATION_V4
    #[repr(C)]
    pub struct App {
        pub version: u32,
        pub predefined: u32,
        pub name: Name,
        pub friendly_name: Name,
        pub launcher: Name,
        pub file_in_folder: Name,
        pub flags: u32,
        pub command_line: Name,
    }
    const _: () = assert!(size_of::<App>() == 20_492);

    /// NV_NGX_DLSS_OVERRIDE_GET_STATE_PARAMS_V2. The first version ends 32 bytes earlier and starts the same.
    #[repr(C)]
    #[derive(Default)]
    pub struct Dlss {
        pub version: u32,
        pub pid: u32,
        pub sr: u64,
        pub rr: u64,
        pub fg: u64,
        pub scale: f32,
        pub mode: u32,
        pub preset: u32,
        pub fg_count: u32,
        pub fg_preset: u32,
        pub fg_mode: u32,
        pub reserved: [u64; 5],
    }
    pub const DLSS_V1: u32 = 64 | 1 << 16;
    const _: () = assert!(size_of::<Dlss>() == 96);

    /// A zeroed layout, made on the heap: these are up to 20 KB.
    pub fn zeroed<T: Plain>() -> Box<T> {
        // SAFETY: `Plain` promises that all zeros is a valid value.
        unsafe { Box::<T>::new_zeroed().assume_init() }
    }

    /// # Safety
    /// Only for layouts of numbers, where all zeros is a valid value.
    pub unsafe trait Plain {}
    // SAFETY: only numbers inside.
    unsafe impl Plain for Setting {}
    // SAFETY: only numbers inside.
    unsafe impl Plain for Profile {}
    // SAFETY: only numbers inside.
    unsafe impl Plain for App {}
}
use raw::Handle;

/// The functions Flatline calls, as nvapi.h declares them.
struct Api {
    error_text: unsafe extern "C" fn(i32, *mut [u8; 64]) -> i32,
    driver_version: unsafe extern "C" fn(*mut u32, *mut [u8; 64]) -> i32,
    create_session: unsafe extern "C" fn(*mut Handle) -> i32,
    destroy_session: unsafe extern "C" fn(Handle) -> i32,
    load: unsafe extern "C" fn(Handle) -> i32,
    save: unsafe extern "C" fn(Handle) -> i32,
    create_profile: unsafe extern "C" fn(Handle, *mut raw::Profile, *mut Handle) -> i32,
    delete_profile: unsafe extern "C" fn(Handle, Handle) -> i32,
    global_profile: unsafe extern "C" fn(Handle, *mut Handle) -> i32,
    base_profile: unsafe extern "C" fn(Handle, *mut Handle) -> i32,
    profile_info: unsafe extern "C" fn(Handle, Handle, *mut raw::Profile) -> i32,
    find_profile: unsafe extern "C" fn(Handle, *const u16, *mut Handle) -> i32,
    create_app: unsafe extern "C" fn(Handle, Handle, *mut raw::App) -> i32,
    find_app: unsafe extern "C" fn(Handle, *const u16, *mut Handle, *mut raw::App) -> i32,
    set: unsafe extern "C" fn(Handle, Handle, *mut raw::Setting) -> i32,
    get: unsafe extern "C" fn(Handle, Handle, u32, *mut raw::Setting) -> i32,
    unset: unsafe extern "C" fn(Handle, Handle, u32) -> i32,
    reset: unsafe extern "C" fn(Handle, Handle, u32) -> i32,
    /// Driver 570 and newer.
    dlss: Option<unsafe extern "C" fn(*mut raw::Dlss) -> i32>,
}

impl Api {
    fn load(query: Query) -> Option<Api> {
        macro_rules! f {
            ($id:literal) => {{
                // SAFETY: only looks the number up.
                let found = unsafe { query($id) };
                if found.is_null() {
                    return None;
                }
                // SAFETY: the number stands for the function of this field, which has this signature.
                unsafe { std::mem::transmute(found) }
            }};
        }
        // SAFETY: only looks the number up.
        let dlss = unsafe { query(0x3FD9_6FBA) };
        Some(Api {
            error_text: f!(0x6C2D_048C),
            driver_version: f!(0x2926_AAAD),
            create_session: f!(0x0694_D52E),
            destroy_session: f!(0xDAD9_CFF8),
            load: f!(0x375D_BD6B),
            save: f!(0xFCBC_7E14),
            create_profile: f!(0xCC17_6068),
            delete_profile: f!(0x1709_3206),
            global_profile: f!(0x617B_FF9F),
            base_profile: f!(0xDA84_66A0),
            profile_info: f!(0x61CD_6FD6),
            find_profile: f!(0x7E4A_9A0B),
            create_app: f!(0x4347_A9DE),
            find_app: f!(0xEEE5_66B2),
            set: f!(0x577D_D202),
            get: f!(0x73BF_8338),
            unset: f!(0xE4A2_6362),
            reset: f!(0x53F0_381E),
            // SAFETY: as above; null becomes None.
            dlss: unsafe {
                std::mem::transmute::<*const c_void, Option<unsafe extern "C" fn(*mut raw::Dlss) -> i32>>(dlss)
            },
        })
    }

    fn check(&self, status: i32) -> Result<(), String> {
        if status == 0 { Ok(()) } else { Err(self.text(status)) }
    }

    /// The driver's own words for a status, and its number.
    fn text(&self, status: i32) -> String {
        let mut text = [0u8; 64];
        // SAFETY: the buffer has the 64 bytes NvAPI_ShortString asks for.
        unsafe { (self.error_text)(status, &mut text) };
        let text = ascii(&text);
        format!("{} ({status})", if text.is_empty() { "NVAPI error" } else { &text })
    }

    /// "581.57"; empty when the driver doesn't say.
    fn version(&self) -> String {
        let (mut version, mut branch) = (0, [0u8; 64]);
        // SAFETY: a number and the 64 bytes NvAPI_ShortString asks for.
        let status = unsafe { (self.driver_version)(&mut version, &mut branch) };
        if status == 0 && version != 0 { format!("{}.{:02}", version / 100, version % 100) } else { String::new() }
    }
}

/// The text of a driver's fixed-size buffer.
pub fn ascii(text: &[u8]) -> String {
    text.iter().take_while(|c| **c != 0).map(|c| char::from(*c)).collect()
}

fn name(text: &str) -> Box<raw::Name> {
    let mut out = Box::new([0; raw::LONG]);
    copy_wide(&mut out[..], text);
    out
}

// ---- one look at the driver's settings ----

/// The driver's settings, loaded. Changes count only after `save`; dropped without it, nothing has happened.
struct Session<'a> {
    api: &'a Api,
    handle: Handle,
}

impl Drop for Session<'_> {
    fn drop(&mut self) {
        // SAFETY: made in `open`, ended only here.
        unsafe { (self.api.destroy_session)(self.handle) };
    }
}

struct Found {
    value: u32,
    predefined: bool,
    /// Set in the profile that was asked, not in one it inherits from.
    own: bool,
}

impl<'a> Session<'a> {
    fn open(api: &'a Api) -> Result<Self, String> {
        let mut handle = std::ptr::null_mut();
        // SAFETY: writes one handle; `session` ends it from here on, also when loading fails.
        let loaded = unsafe {
            api.check((api.create_session)(&mut handle)).and_then(|()| {
                let session = Self { api, handle };
                api.check((api.load)(handle)).map(|()| session)
            })
        };
        loaded.map_err(|e| format!("Could not open the NVIDIA driver settings: {e}"))
    }

    fn save(&self) -> Result<(), String> {
        // SAFETY: the session is open.
        self.api.check(unsafe { (self.api.save)(self.handle) })
    }

    fn found(&self, status: i32, profile: Handle) -> Result<Option<Handle>, String> {
        match status {
            PROFILE_NOT_FOUND | EXECUTABLE_NOT_FOUND => Ok(None),
            _ => self.api.check(status).map(|()| Some(profile)),
        }
    }

    fn profile_named(&self, profile: &str) -> Result<Option<Handle>, String> {
        let mut handle = std::ptr::null_mut();
        let profile = name(profile);
        // SAFETY: the name is a whole NvAPI_UnicodeString.
        let status = unsafe { (self.api.find_profile)(self.handle, profile.as_ptr(), &mut handle) };
        self.found(status, handle)
    }

    /// The profile the driver uses for a program.
    fn profile_of(&self, exe: &str) -> Result<Option<Handle>, String> {
        let mut handle = std::ptr::null_mut();
        let exe = name(exe);
        let mut app = raw::zeroed::<raw::App>();
        app.version = raw::version::<raw::App>(4);
        // SAFETY: the name is a whole NvAPI_UnicodeString, and `app` says its version and size.
        let status = unsafe { (self.api.find_app)(self.handle, exe.as_ptr(), &mut handle, &mut *app) };
        self.found(status, handle)
    }

    /// The same, or a new one of Flatline's own. True: made now.
    fn profile_for(&self, exe: &str) -> Result<(Handle, bool), String> {
        if let Some(profile) = self.profile_of(exe)? {
            return Ok((profile, false));
        }
        let own = own_profile(exe);
        let (profile, made) = match self.profile_named(&own)? {
            Some(profile) => (profile, false),
            None => {
                let mut info = raw::zeroed::<raw::Profile>();
                info.version = raw::version::<raw::Profile>(1);
                copy_wide(&mut info.name, &own);
                let mut profile = std::ptr::null_mut();
                // SAFETY: `info` says its version and size.
                self.api.check(unsafe { (self.api.create_profile)(self.handle, &mut *info, &mut profile) })?;
                (profile, true)
            }
        };
        let mut app = raw::zeroed::<raw::App>();
        app.version = raw::version::<raw::App>(4);
        copy_wide(&mut app.name, exe);
        copy_wide(&mut app.friendly_name, exe);
        // SAFETY: `app` says its version and size.
        self.api.check(unsafe { (self.api.create_app)(self.handle, profile, &mut *app) })?;
        Ok((profile, made))
    }

    fn global_profile(&self) -> Result<Handle, String> {
        let mut profile = std::ptr::null_mut();
        // SAFETY: writes one handle.
        self.api.check(unsafe { (self.api.global_profile)(self.handle, &mut profile) })?;
        Ok(profile)
    }

    fn base_profile(&self) -> Result<Handle, String> {
        let mut profile = std::ptr::null_mut();
        // SAFETY: writes one handle.
        self.api.check(unsafe { (self.api.base_profile)(self.handle, &mut profile) })?;
        Ok(profile)
    }

    fn info(&self, profile: Handle) -> Result<Box<raw::Profile>, String> {
        let mut info = raw::zeroed::<raw::Profile>();
        info.version = raw::version::<raw::Profile>(1);
        // SAFETY: `info` says its version and size.
        self.api.check(unsafe { (self.api.profile_info)(self.handle, profile, &mut *info) })?;
        Ok(info)
    }

    /// None: not set anywhere, or not a number.
    fn get(&self, profile: Handle, id: u32) -> Result<Option<Found>, String> {
        let mut setting = raw::zeroed::<raw::Setting>();
        setting.version = raw::version::<raw::Setting>(1);
        // SAFETY: `setting` says its version and size.
        match unsafe { (self.api.get)(self.handle, profile, id, &mut *setting) } {
            SETTING_NOT_FOUND => return Ok(None),
            status => self.api.check(status)?,
        }
        Ok((setting.kind == 0).then_some(Found {
            value: setting.value,
            predefined: setting.predefined != 0,
            own: setting.location == 0,
        }))
    }

    fn set(&self, profile: Handle, id: u32, value: u32) -> Result<(), String> {
        let mut setting = raw::zeroed::<raw::Setting>();
        setting.version = raw::version::<raw::Setting>(1);
        setting.id = id;
        setting.value = value;
        // SAFETY: `setting` says its version and size.
        self.api.check(unsafe { (self.api.set)(self.handle, profile, &mut *setting) })
    }

    /// What `profile` holds itself, for the undo note.
    fn note(&self, profile: Handle, profile_name: &str, id: u32, created: bool) -> Result<DriverValue, String> {
        let before = if created { None } else { self.get(profile, id)?.filter(|found| found.own) };
        Ok(DriverValue {
            profile: profile_name.into(),
            created,
            predefined: before.as_ref().is_some_and(|b| b.predefined),
            before: before.map(|b| b.value),
        })
    }

    /// Puts one value back as its note says.
    fn put_back(&self, profile: Handle, id: u32, note: &DriverValue) -> Result<(), String> {
        let change = match note.before {
            Some(_) if note.predefined => self.api.reset,
            Some(value) => return self.set(profile, id, value),
            None => self.api.unset,
        };
        // SAFETY: both functions take a session, a profile and a setting's number.
        match unsafe { change(self.handle, profile, id) } {
            SETTING_NOT_FOUND => Ok(()),
            status => self.api.check(status),
        }
    }

    /// Undoes Flatline's values for one program. `shared`: its profile also holds another change of Flatline's.
    fn undo(&self, exe: &str, values: &[(u32, &DriverValue)], shared: bool) -> Result<(), String> {
        let Some((_, first)) = values.first() else { return Ok(()) };
        // Never another profile in place of Flatline's own: undoing that one deletes it.
        let own = first.created && lower(&first.profile) == lower(&own_profile(exe));
        let mut profile = self.profile_named(&first.profile)?;
        if profile.is_none() && !first.created {
            // Renamed since, by a driver update for example.
            profile = self.profile_of(exe)?;
        }
        // Gone, and Flatline's values with it.
        let Some(profile) = profile else { return Ok(()) };
        if own && !shared {
            let info = self.info(profile)?;
            // More in it than Flatline put there is the user's, so the profile stays.
            if info.apps <= 1 && info.settings as usize <= values.len() {
                // SAFETY: the profile was just found in this session, and isn't used after this.
                return self.api.check(unsafe { (self.api.delete_profile)(self.handle, profile) });
            }
        }
        values.iter().try_for_each(|(id, note)| self.put_back(profile, *id, note))
    }
}

fn own_profile(exe: &str) -> String {
    format!("Flatline {exe}")
}

// ---- undo notes ----

/// An undo note's text; None: there is no note. A note that can't be read is an error, never "nothing to undo".
pub fn read_note(data: &Path, file: &str) -> Result<Option<String>, String> {
    match fsx::read_limited(&data.join(file), 1 << 20) {
        Ok(bytes) => match String::from_utf8(bytes) {
            Ok(text) if text.ends_with('\n') => Ok(Some(text)),
            _ => Err(damaged(file)),
        },
        Err(ReadError::Missing) => Ok(None),
        Err(_) => Err(damaged(file)),
    }
}

pub fn damaged(file: &str) -> String {
    format!(
        "Flatline can't read {file} in its Data folder, its note of the driver's old values, so the driver was not \
         changed."
    )
}

/// None removes the note.
pub fn write_note(data: &Path, file: &str, text: Option<&str>) -> Result<(), String> {
    let path = data.join(file);
    let done = match text {
        Some(text) => std::fs::create_dir_all(data).and_then(|()| fsx::write_replace(&path, text.as_bytes())),
        None => fsx::delete_file(&path),
    };
    done.map_err(|e| format!("Flatline couldn't write {file} in its Data folder ({e})."))
}

fn read_backup(data: &Path, file: &str) -> Result<DriverBackup, String> {
    let Some(text) = read_note(data, file)? else { return Ok(DriverBackup::default()) };
    let backup = DriverBackup::read(&text);
    let lines = text.lines().filter(|line| !line.is_empty() && !line.starts_with('#')).count();
    if lines == 0 || lines != backup.iter().count() { Err(damaged(file)) } else { Ok(backup) }
}

fn write_backup(data: &Path, file: &str, backup: &DriverBackup) -> Result<(), String> {
    write_note(data, file, (!backup.is_empty()).then(|| backup.write()).as_deref())
}

const UNCHANGED: &str = "So the driver was not changed.";

/// Fixed refresh has two values for each app, so two lines in its note.
fn fixed_key(exe: &str, value: usize) -> String {
    lower(exe) + if value == 0 { "" } else { ":request" }
}

/// Programs with a cap from Flatline in the driver, by lower case name.
pub fn capped_games(data: &Path) -> Result<Vec<String>, String> {
    Ok(read_backup(data, CAPS_NOTE)?.iter().map(|(exe, _)| lower(exe)).collect())
}

/// Apps Flatline set to fixed refresh, by lower case name.
pub fn fixed_refresh_apps(data: &Path) -> Vec<String> {
    let notes = read_backup(data, FIXED_NOTE).unwrap_or_default();
    notes.iter().map(|(key, _)| key).filter(|key| !key.contains(':')).map(str::to_owned).collect()
}

/// Flatline's change to the present method is in place.
pub fn present_method_changed(data: &Path) -> bool {
    data.join(PRESENT_NOTE).exists()
}

// ---- what Flatline does with it ----

#[derive(Clone, Debug, Default, PartialEq, Eq)]
pub enum Driver {
    /// Not asked yet.
    #[default]
    Unknown,
    /// Its version, such as "581.57".
    Here(String),
    /// Why not.
    Missing(String),
}

#[derive(Clone, Debug, PartialEq, Eq)]
pub struct Cap {
    pub fps: i32,
    /// The driver profile that holds it.
    pub profile: String,
}

/// The three parts of DLSS.
#[derive(Clone, Copy, Debug, Default, PartialEq, Eq)]
pub struct Parts {
    pub sr: bool,
    pub rr: bool,
    pub fg: bool,
}

/// What the driver has set for one game. Presets are numbers for `core::upscaler::PresetSource::forced`; -1: none.
#[derive(Clone, Debug, PartialEq, Eq)]
pub struct Profile {
    /// Empty: the driver has no profile for it.
    pub name: String,
    /// The driver's cap, whoever set it; 0: none.
    pub cap: i32,
    pub sr_preset: i32,
    pub rr_preset: i32,
    pub fg_preset: i32,
    /// Parts the driver supplies itself, in place of the game's file.
    pub driver_dlss: Parts,
    pub rtx_hdr: bool,
}

/// What the driver did with DLSS in a running game. Presets: -1: none applied.
#[derive(Clone, Debug, PartialEq, Eq)]
pub struct DlssState {
    pub sr_preset: i32,
    pub rr_preset: i32,
    pub fg_preset: i32,
    /// Parts that run from the driver's own file.
    pub from_driver: Parts,
    /// Parts the game has started so far.
    pub started: Parts,
}

/// The driver's settings and Flatline's undo notes. Use one at a time for a Data folder.
pub struct Drs {
    data: PathBuf,
    api: Option<Api>,
}

impl Drs {
    pub fn new(data: PathBuf) -> Self {
        Self { data, api: None }
    }

    /// Looks for the driver again each time it wasn't there.
    pub fn driver(&mut self) -> Driver {
        match self.connect() {
            Ok(()) => Driver::Here(self.api.as_ref().map(Api::version).unwrap_or_default()),
            Err(reason) => Driver::Missing(reason),
        }
    }

    fn connect(&mut self) -> Result<(), String> {
        if self.api.is_none() {
            self.api = Some(match connect() {
                Ok(query) => Api::load(query).ok_or("This NVIDIA driver doesn't have what Flatline needs.")?,
                Err(LIBRARY_NOT_FOUND | DEVICE_NOT_FOUND) => {
                    return Err("No NVIDIA driver found. The driver cap needs an NVIDIA GPU.".into());
                }
                Err(status) => return Err(format!("The NVIDIA driver did not respond ({status}).")),
            });
        }
        Ok(())
    }

    fn session(&mut self) -> Result<(PathBuf, Session<'_>), String> {
        self.connect()?;
        let api = self.api.as_ref().ok_or("No NVIDIA driver found.")?;
        Ok((self.data.clone(), Session::open(api)?))
    }

    /// Sets the driver's cap for a game. It applies the next time the game starts.
    pub fn cap(&mut self, exe: &str, fps: i32) -> Result<Cap, String> {
        let (data, s) = self.session()?;
        let fps = fps.clamp(1, FRAME_CAP_MAX as i32);
        let profile = change(&data, &s, CAPS_NOTE, FIXED_NOTE, exe, &[(FRAME_CAP, fps as u32)])
            .map_err(|e| e.told("The driver refused the frame-rate cap"))?;
        Ok(Cap { fps, profile })
    }

    /// Puts a game's cap back as it was before Flatline.
    pub fn uncap(&mut self, exe: &str) -> Result<(), String> {
        self.undo_caps(Some(exe)).map(|_| ())
    }

    /// The same for every game. The answer is a sentence for the user.
    pub fn uncap_all(&mut self) -> Result<String, String> {
        let games = self.undo_caps(None)?;
        Ok(match &games[..] {
            [] => "Nothing to restore: Flatline has not changed the driver settings.".into(),
            [game] => format!("Driver settings restored for {game}."),
            _ => format!("Driver settings restored for {} games.", games.len()),
        })
    }

    fn undo_caps(&mut self, only: Option<&str>) -> Result<Vec<String>, String> {
        let notes = read_backup(&self.data, CAPS_NOTE)?;
        let only = only.map(lower);
        let games: Vec<String> =
            notes.iter().map(|(exe, _)| exe.to_owned()).filter(|exe| only.as_ref().is_none_or(|o| o == exe)).collect();
        if games.is_empty() {
            return Ok(games);
        }
        let (data, s) = self.session()?;
        undo_all(&data, &s, CAPS_NOTE, FIXED_NOTE, &games, &[FRAME_CAP])
            .map_err(|e| e.told("Some driver settings could not be restored"))?;
        Ok(games)
    }

    /// G-SYNC off for one app ("Monitor Technology: Fixed Refresh"), or back as it was. It applies the next time the
    /// app starts. Turning it on again repairs one that a driver install removed.
    pub fn fixed_refresh(&mut self, exe: &str, on: bool) -> Result<(), String> {
        if on {
            let (data, s) = self.session()?;
            let values = MONITOR_TECHNOLOGY.map(|id| (id, FIXED_REFRESH));
            change(&data, &s, FIXED_NOTE, CAPS_NOTE, exe, &values)
                .map_err(|e| e.told(&format!("The driver refused fixed refresh for {exe}")))?;
            return Ok(());
        }
        self.undo_fixed(Some(exe)).map(|_| ())
    }

    /// Undoes it for every app; how many.
    pub fn fixed_refresh_off(&mut self) -> Result<usize, String> {
        self.undo_fixed(None)
    }

    fn undo_fixed(&mut self, only: Option<&str>) -> Result<usize, String> {
        read_backup(&self.data, FIXED_NOTE)?;
        let mut apps = fixed_refresh_apps(&self.data);
        apps.retain(|app| only.is_none_or(|o| lower(o) == *app));
        if apps.is_empty() {
            return Ok(0);
        }
        let (data, s) = self.session()?;
        undo_all(&data, &s, FIXED_NOTE, CAPS_NOTE, &apps, &MONITOR_TECHNOLOGY)
            .map_err(|e| e.told("Could not undo fixed refresh"))?;
        Ok(apps.len())
    }

    /// The apps of `fixed_refresh_apps` whose value is still in the driver: a clean driver install removes it.
    pub fn fixed_refresh_now(&mut self) -> Result<Vec<String>, String> {
        let mut apps = fixed_refresh_apps(&self.data);
        if !apps.is_empty() {
            let (_, s) = self.session()?;
            apps.retain(|app| {
                let profile = s.profile_of(app).ok().flatten();
                let found = profile.and_then(|p| s.get(p, MONITOR_TECHNOLOGY[0]).ok().flatten());
                found.is_some_and(|f| f.value == FIXED_REFRESH)
            });
        }
        Ok(apps)
    }

    /// The global "Vulkan/OpenGL present method", a number for `core::gsync::present_method_status`.
    pub fn present_method(&mut self) -> Result<i32, String> {
        let (_, s) = self.session()?;
        read_present(&s, s.global_profile().map_err(no_global)?)
    }

    /// Sets it to Prefer layered on DXGI swapchain, or puts it back as it was. The answer is the value now.
    pub fn prefer_layered(&mut self, on: bool) -> Result<i32, String> {
        const KEY: &str = "global";
        let mut notes = read_backup(&self.data, PRESENT_NOTE)?;
        let (data, s) = self.session()?;
        let global = s.global_profile().map_err(no_global)?;
        let note = notes.get(KEY).cloned();
        match (on, note) {
            (true, note) => {
                let fresh = note.is_none();
                if fresh {
                    let note = s.note(global, &profile_name(&s, global)?, PRESENT_METHOD, false);
                    notes.set(KEY, note.map_err(no_global)?);
                    write_backup(&data, PRESENT_NOTE, &notes).map_err(|e| format!("{e} {UNCHANGED}"))?;
                }
                if let Err(e) = s.set(global, PRESENT_METHOD, PRESENT_LAYERED as u32) {
                    if fresh {
                        _ = write_note(&data, PRESENT_NOTE, None);
                    }
                    return Err(format!("The driver refused the change: {e}"));
                }
                s.save().map_err(|e| format!("The driver refused the change: {e}"))?;
            }
            (false, Some(note)) => {
                // The profile that was changed: another one can be the global one by now.
                let changed = if note.profile.is_empty() { None } else { s.profile_named(&note.profile)? };
                s.put_back(changed.unwrap_or(global), PRESENT_METHOD, &note)
                    .and_then(|()| s.save())
                    .map_err(|e| format!("Could not put the Vulkan/OpenGL present method back: {e}"))?;
                write_note(&data, PRESENT_NOTE, None)?;
            }
            (false, None) => {}
        }
        read_present(&s, global)
    }

    /// What the driver has set for a game.
    pub fn profile(&mut self, exe: &str) -> Result<Profile, String> {
        let (_, s) = self.session()?;
        let game = s.profile_of(exe).ok().flatten();
        let chain = [game, s.global_profile().ok(), s.base_profile().ok()];
        // The game's own value, 0 included, so a game can turn a global one off; else the first that isn't 0.
        let read = |id| {
            let value = |profile| s.get(profile, id).ok().flatten().filter(|f| f.value != 0 || f.own);
            chain.into_iter().flatten().find_map(value).map_or(-1, |found| found.value as i32)
        };
        let cap = game.and_then(|profile| s.get(profile, FRAME_CAP).ok().flatten());
        Ok(Profile {
            name: game.and_then(|profile| profile_name(&s, profile).ok()).unwrap_or_default(),
            cap: cap.map_or(0, |found| found.value.min(FRAME_CAP_MAX) as i32),
            sr_preset: read(SR_PRESET),
            rr_preset: read(RR_PRESET),
            fg_preset: read(FG_PRESET),
            driver_dlss: Parts { sr: read(SR_DRIVER) == 1, rr: read(RR_DRIVER) == 1, fg: read(FG_DRIVER) == 1 },
            rtx_hdr: read(RTX_HDR) == 1,
        })
    }

    /// Asks the driver, not the game, so it also works with anti-cheat. Driver 570 and newer.
    pub fn dlss_state(&mut self, pid: u32) -> Result<DlssState, String> {
        self.connect()?;
        let api = self.api.as_ref().ok_or("No NVIDIA driver found.")?;
        let ask = api.dlss.ok_or("This NVIDIA driver doesn't say what it does with DLSS.")?;
        let mut state = raw::Dlss::default();
        let mut status = WRONG_VERSION;
        for version in [raw::version::<raw::Dlss>(2), raw::DLSS_V1] {
            state = raw::Dlss { version, pid, ..Default::default() };
            // SAFETY: `state` says its version and size, and has room for both versions.
            status = unsafe { ask(&mut state) };
            if status != WRONG_VERSION {
                break;
            }
        }
        api.check(status)?;
        Ok(read_dlss(&state))
    }
}

fn read_dlss(state: &raw::Dlss) -> DlssState {
    /// The override is on and its DLL loaded.
    const LOADED: u64 = 1 << 1 | 1 << 3;
    const PRESET: u64 = 1 << 5;
    const CREATED: u64 = 1 << 9;
    /// Failed, denied, not found, didn't load.
    const FAILED: u64 = 1 << 16 | 1 << 17 | 1 << 19 | 1 << 20;
    let loaded = |mask: u64| mask & LOADED == LOADED && mask & FAILED == 0;
    let created = |mask: u64| mask & CREATED != 0;
    let preset = |mask: u64, preset: u32| match i32::try_from(preset) {
        Ok(p @ 1..=0xFF_FFFF) if mask & PRESET != 0 => p,
        _ => -1,
    };
    DlssState {
        sr_preset: preset(state.sr, state.preset),
        rr_preset: preset(state.rr, state.preset),
        fg_preset: preset(state.fg, state.fg_preset),
        from_driver: Parts { sr: loaded(state.sr), rr: loaded(state.rr), fg: loaded(state.fg) },
        started: Parts { sr: created(state.sr), rr: created(state.rr), fg: created(state.fg) },
    }
}

fn no_global(e: String) -> String {
    format!("Could not read the NVIDIA global settings: {e}")
}

fn read_present(s: &Session, global: Handle) -> Result<i32, String> {
    let found = s.get(global, PRESENT_METHOD);
    let found = found.map_err(|e| format!("Could not read the Vulkan/OpenGL present method: {e}"))?;
    Ok(found.map_or(PRESENT_AUTO, |f| i32::try_from(f.value).unwrap_or(PRESENT_AUTO)))
}

fn profile_name(s: &Session, profile: Handle) -> Result<String, String> {
    Ok(from_wide(&s.info(profile)?.name))
}

/// Who said no: the driver, whose words need a sentence around them, or Flatline itself.
enum Refused {
    Driver(String),
    Flatline(String),
}

impl Refused {
    fn told(self, what: &str) -> String {
        match self {
            Refused::Driver(e) => format!("{what}: {e}"),
            Refused::Flatline(e) => e,
        }
    }
}

/// Writes `values` into the profile of `exe`, made when the driver has none, after noting what was there in `file`.
/// `other` is the note of Flatline's other change that can be in the same profile. The answer is the profile's name.
fn change(
    data: &Path,
    s: &Session,
    file: &str,
    other: &str,
    exe: &str,
    values: &[(u32, u32)],
) -> Result<String, Refused> {
    let mut notes = read_backup(data, file).map_err(Refused::Flatline)?;
    let others = read_backup(data, other).map_err(Refused::Flatline)?;
    let no_profile = |e| Refused::Flatline(format!("Could not find or create the driver profile for {exe}: {e}"));
    let (profile, made) = s.profile_for(exe).map_err(no_profile)?;
    let name = profile_name(s, profile).map_err(no_profile)?;
    // A note from before the first change stays while the driver uses the same profile for the program.
    let moved = match notes.get(exe) {
        Some(note) if note.profile != name => Some((note.created, s.profile_named(&note.profile).map_err(no_profile)?)),
        _ => None,
    };
    if let Some((_, Some(_))) = moved {
        // The profile that was changed is still there, and only its note says how to put it back.
        let keys: Vec<String> = (0..values.len()).map(|i| fixed_key(exe, i)).collect();
        let old: Vec<_> = values.iter().zip(&keys).filter_map(|((id, _), key)| Some((*id, notes.get(key)?))).collect();
        s.undo(exe, &old, others.get(exe).is_some()).and_then(|()| s.save()).map_err(Refused::Driver)?;
    }
    // One for a profile of Flatline's that is gone has nothing left to undo. Another one was renamed: its note stays.
    let fresh = made || notes.get(exe).is_none() || matches!(moved, Some((_, Some(_)) | (true, None)));
    if fresh {
        // The last of the two changes to be undone takes Flatline's own profile with it.
        let created = made || others.get(exe).is_some_and(|note| note.created && note.profile == name);
        for (i, (id, _)) in values.iter().enumerate() {
            let note = s.note(profile, &name, *id, made).map_err(Refused::Driver)?;
            notes.set(&fixed_key(exe, i), DriverValue { created, ..note });
        }
        write_backup(data, file, &notes).map_err(|e| Refused::Flatline(format!("{e} {UNCHANGED}")))?;
    }
    if let Err(e) = values.iter().try_for_each(|(id, value)| s.set(profile, *id, *value)) {
        // Nothing was saved, so there is nothing to undo either.
        if fresh {
            (0..values.len()).for_each(|i| notes.remove(&fixed_key(exe, i)));
            _ = write_backup(data, file, &notes);
        }
        return Err(Refused::Driver(e));
    }
    // When saving fails, the driver may hold some of it: the note stays.
    s.save().map_err(Refused::Driver)?;
    Ok(name)
}

/// Undoes the changes noted in `file` for each of `programs`. A note goes once the driver has saved its undo.
fn undo_all(
    data: &Path,
    s: &Session,
    file: &str,
    other: &str,
    programs: &[String],
    ids: &[u32],
) -> Result<(), Refused> {
    let mut notes = read_backup(data, file).map_err(Refused::Flatline)?;
    let others = read_backup(data, other).map_err(Refused::Flatline)?;
    let mut failed: Vec<String> = Vec::new();
    for exe in programs {
        let keys: Vec<String> = (0..ids.len()).map(|i| fixed_key(exe, i)).collect();
        let values: Vec<(u32, &DriverValue)> =
            ids.iter().zip(&keys).filter_map(|(id, key)| Some((*id, notes.get(key)?))).collect();
        match s.undo(exe, &values, others.get(exe).is_some()) {
            Ok(()) => keys.iter().for_each(|key| notes.remove(key)),
            Err(e) => failed.push(format!("{exe}: {e}")),
        }
    }
    let unsaved = |e| Refused::Flatline(format!("The driver did not save the restored settings: {e}"));
    s.save().map_err(unsaved)?;
    write_backup(data, file, &notes).map_err(Refused::Flatline)?;
    if failed.is_empty() { Ok(()) } else { Err(Refused::Driver(failed.join("; "))) }
}

// ---- on a thread of its own ----

#[derive(Clone, Debug, PartialEq, Eq)]
pub enum Job {
    Cap { exe: String, fps: i32 },
    Uncap { exe: String },
    UncapAll,
    Profile { exe: String },
    DlssState { pid: u32 },
    FixedRefresh { exe: String, on: bool },
    FixedRefreshNow,
    PresentMethod,
    PreferLayered { on: bool },
}

impl Job {
    /// Work that puts something back: done even when Flatline closes.
    fn is_undo(&self) -> bool {
        matches!(
            self,
            Job::Uncap { .. } | Job::UncapAll | Job::FixedRefresh { on: false, .. } | Job::PreferLayered { on: false }
        )
    }

    /// With this one asked, `older` needs no answer any more.
    fn replaces(&self, older: &Job) -> bool {
        let same = |a: &str, b: &str| lower(a) == lower(b);
        match (self, older) {
            (Job::Cap { exe: a, .. } | Job::Uncap { exe: a }, Job::Cap { exe: b, .. } | Job::Uncap { exe: b })
            | (Job::Profile { exe: a }, Job::Profile { exe: b })
            | (Job::FixedRefresh { exe: a, .. }, Job::FixedRefresh { exe: b, .. }) => same(a, b),
            _ => self == older,
        }
    }
}

/// An answer, with what it is about.
#[derive(Clone, Debug, PartialEq, Eq)]
pub enum Done {
    /// The worker looked for the driver; see `Worker::driver`.
    Driver,
    Cap {
        exe: String,
        result: Result<Cap, String>,
    },
    Uncap {
        exe: String,
        result: Result<(), String>,
    },
    /// Either way a sentence for the user.
    UncapAll(Result<String, String>),
    Profile {
        exe: String,
        result: Result<Profile, String>,
    },
    DlssState {
        pid: u32,
        result: Result<DlssState, String>,
    },
    FixedRefresh {
        exe: String,
        on: bool,
        result: Result<(), String>,
    },
    FixedRefreshNow(Result<Vec<String>, String>),
    /// `asked`: Flatline was asked to change it.
    PresentMethod {
        asked: bool,
        result: Result<i32, String>,
    },
}

fn run(drs: &mut Drs, job: Job) -> Done {
    match job {
        Job::Cap { exe, fps } => Done::Cap { result: drs.cap(&exe, fps), exe },
        Job::Uncap { exe } => Done::Uncap { result: drs.uncap(&exe), exe },
        Job::UncapAll => Done::UncapAll(drs.uncap_all()),
        Job::Profile { exe } => Done::Profile { result: drs.profile(&exe), exe },
        Job::DlssState { pid } => Done::DlssState { pid, result: drs.dlss_state(pid) },
        Job::FixedRefresh { exe, on } => Done::FixedRefresh { result: drs.fixed_refresh(&exe, on), exe, on },
        Job::FixedRefreshNow => Done::FixedRefreshNow(drs.fixed_refresh_now()),
        Job::PresentMethod => Done::PresentMethod { asked: false, result: drs.present_method() },
        Job::PreferLayered { on } => Done::PresentMethod { asked: true, result: drs.prefer_layered(on) },
    }
}

#[derive(Default)]
struct Queue {
    jobs: VecDeque<Job>,
    done: Vec<Done>,
    driver: Driver,
    stop: bool,
}

impl Queue {
    fn add(&mut self, job: Job) {
        self.jobs.retain(|older| !job.replaces(older));
        self.jobs.push_back(job);
    }
}

#[derive(Default)]
struct Desk {
    queue: Mutex<Queue>,
    wake: Condvar,
}

impl Desk {
    fn lock(&self) -> MutexGuard<'_, Queue> {
        self.queue.lock().unwrap_or_else(PoisonError::into_inner)
    }
}

/// Does the driver work on its own thread, one job after the other.
pub struct Worker {
    desk: Arc<Desk>,
    thread: Option<JoinHandle<()>>,
}

impl Worker {
    /// `news` runs on the worker's thread when answers wait; the first one says whether there is a driver.
    pub fn start(data: PathBuf, news: impl Fn() + Send + 'static) -> Self {
        Self::with(Drs::new(data), news)
    }

    fn with(mut drs: Drs, news: impl Fn() + Send + 'static) -> Self {
        let desk = Arc::new(Desk::default());
        let theirs = desk.clone();
        let thread = std::thread::Builder::new().name("driver".into()).spawn(move || {
            let mut answer = Done::Driver;
            loop {
                let driver = drs.driver();
                {
                    let mut queue = theirs.lock();
                    queue.driver = driver;
                    queue.done.push(answer);
                }
                news();
                let job = {
                    let queue = theirs.lock();
                    let mut queue = theirs
                        .wake
                        .wait_while(queue, |q| q.jobs.is_empty() && !q.stop)
                        .unwrap_or_else(PoisonError::into_inner);
                    queue.jobs.pop_front()
                };
                let Some(job) = job else { return };
                answer = run(&mut drs, job);
            }
        });
        Self { desk, thread: thread.ok() }
    }

    /// A newer request for the same thing takes the place of one still waiting.
    pub fn ask(&self, job: Job) {
        self.desk.lock().add(job);
        self.desk.wake.notify_one();
    }

    /// Everything answered since the last call.
    pub fn take(&self) -> Vec<Done> {
        std::mem::take(&mut self.desk.lock().done)
    }

    pub fn driver(&self) -> Driver {
        self.desk.lock().driver.clone()
    }
}

impl Drop for Worker {
    fn drop(&mut self) {
        {
            let mut queue = self.desk.lock();
            queue.stop = true;
            queue.jobs.retain(Job::is_undo);
        }
        self.desk.wake.notify_one();
        if let Some(thread) = self.thread.take() {
            _ = thread.join();
        }
    }
}

/// A worker with a made-up driver that has a profile for "Game.exe", with the user's own cap if not 0. The other end
/// gets the cap the driver has after each answer.
#[cfg(test)]
pub fn made_up(data: PathBuf, own_cap: u32) -> (Worker, std::sync::mpsc::Receiver<Option<u32>>) {
    let (send, news) = std::sync::mpsc::channel();
    let first = std::cell::Cell::new(true);
    let worker = Worker::with(Drs { data, api: Api::load(fake::query) }, move || {
        if first.replace(false) {
            let own = [(FRAME_CAP, own_cap, false)];
            fake::add("Base", &[], &[]);
            fake::add("Some Game", &["game.exe"], &own[..usize::from(own_cap > 0)]);
        }
        _ = send.send(fake::with(|d| d.named("Some Game").and_then(|p| p.settings.get(&FRAME_CAP).map(|v| v.0))));
    });
    (worker, news)
}

/// A made-up driver behind the same function numbers, one for each test thread.
#[cfg(test)]
mod fake {
    use super::*;
    use std::cell::RefCell;
    use std::collections::BTreeMap;

    #[derive(Clone, Default)]
    pub struct Profile {
        pub name: String,
        pub apps: Vec<String>,
        /// Number: value, NVIDIA's own.
        pub settings: BTreeMap<u32, (u32, bool)>,
    }

    #[derive(Default)]
    pub struct Driver {
        /// What the driver keeps, and what the open session sees. The first profile is the global one.
        pub saved: Vec<Option<Profile>>,
        open: Vec<Option<Profile>>,
        pub sessions: i32,
        /// The setting it refuses, and whether it refuses to save.
        pub refuse: u32,
        pub refuse_saving: bool,
    }

    impl Driver {
        pub fn named(&self, name: &str) -> Option<&Profile> {
            self.saved.iter().flatten().find(|p| p.name == name)
        }
    }

    thread_local!(pub static DRIVER: RefCell<Driver> = RefCell::default());

    pub fn with<T>(f: impl FnOnce(&mut Driver) -> T) -> T {
        DRIVER.with_borrow_mut(f)
    }

    pub fn add(name: &str, apps: &[&str], settings: &[(u32, u32, bool)]) {
        let settings = settings.iter().map(|(id, value, own)| (*id, (*value, *own))).collect();
        let apps = apps.iter().map(|a| a.to_string()).collect();
        with(|d| d.saved.push(Some(Profile { name: name.into(), apps, settings })));
    }

    fn profile(d: &mut Driver, handle: Handle) -> Option<&mut Profile> {
        d.open.get_mut((handle as usize).wrapping_sub(1))?.as_mut()
    }

    fn find(out: *mut Handle, missing: i32, is: impl Fn(&Profile) -> bool) -> i32 {
        with(|d| match d.open.iter().position(|p| p.as_ref().is_some_and(&is)) {
            // SAFETY: the caller's handle.
            Some(at) => unsafe {
                *out = (at + 1) as Handle;
                0
            },
            None => missing,
        })
    }

    fn text(at: *const u16) -> String {
        // SAFETY: names are always whole NvAPI_UnicodeStrings.
        from_wide(unsafe { std::slice::from_raw_parts(at, raw::LONG) })
    }

    extern "C" fn error_text(status: i32, out: *mut [u8; 64]) -> i32 {
        // SAFETY: the caller's buffer.
        unsafe { (&mut *out)[..3].copy_from_slice(if status == -1 { b"BAD" } else { b"NVA" }) };
        0
    }
    extern "C" fn version(out: *mut u32, _: *mut [u8; 64]) -> i32 {
        // SAFETY: the caller's number.
        unsafe { *out = 58105 };
        0
    }
    extern "C" fn create_session(out: *mut Handle) -> i32 {
        // SAFETY: the caller's handle.
        unsafe { *out = 1 as Handle };
        with(|d| d.sessions += 1);
        0
    }
    extern "C" fn destroy_session(_: Handle) -> i32 {
        with(|d| d.sessions -= 1);
        0
    }
    extern "C" fn load(_: Handle) -> i32 {
        with(|d| d.open = d.saved.clone());
        0
    }
    extern "C" fn save(_: Handle) -> i32 {
        with(|d| {
            if d.refuse_saving {
                return -1;
            }
            d.saved = d.open.clone();
            0
        })
    }
    extern "C" fn create_profile(_: Handle, info: *mut raw::Profile, out: *mut Handle) -> i32 {
        // SAFETY: the caller's layout and handle.
        let info = unsafe { &*info };
        assert_eq!(info.version, 0x1_1014);
        with(|d| {
            d.open.push(Some(Profile { name: from_wide(&info.name), ..Default::default() }));
            // SAFETY: as above.
            unsafe { *out = d.open.len() as Handle };
        });
        0
    }
    extern "C" fn delete_profile(_: Handle, handle: Handle) -> i32 {
        with(|d| d.open[handle as usize - 1] = None);
        0
    }
    extern "C" fn global_profile(_: Handle, out: *mut Handle) -> i32 {
        find(out, -1, |_| true)
    }
    extern "C" fn profile_info(_: Handle, handle: Handle, out: *mut raw::Profile) -> i32 {
        with(|d| {
            let Some(p) = profile(d, handle) else { return -1 };
            // SAFETY: the caller's layout.
            let out = unsafe { &mut *out };
            assert_eq!(out.version, 0x1_1014);
            copy_wide(&mut out.name, &p.name);
            (out.apps, out.settings) = (p.apps.len() as u32, p.settings.len() as u32);
            0
        })
    }
    extern "C" fn find_profile(_: Handle, name: *const u16, out: *mut Handle) -> i32 {
        find(out, PROFILE_NOT_FOUND, |p| p.name == text(name))
    }
    extern "C" fn create_app(_: Handle, handle: Handle, app: *mut raw::App) -> i32 {
        // SAFETY: the caller's layout.
        let app = unsafe { &*app };
        assert_eq!(app.version, 0x4_500C);
        with(|d| {
            let Some(p) = profile(d, handle) else { return -1 };
            p.apps.push(from_wide(&app.name));
            0
        })
    }
    extern "C" fn find_app(_: Handle, name: *const u16, out: *mut Handle, app: *mut raw::App) -> i32 {
        // SAFETY: the caller's layout.
        assert_eq!(unsafe { (*app).version }, 0x4_500C);
        find(out, EXECUTABLE_NOT_FOUND, |p| p.apps.iter().any(|a| lower(a) == lower(&text(name))))
    }
    extern "C" fn set(_: Handle, handle: Handle, setting: *mut raw::Setting) -> i32 {
        // SAFETY: the caller's layout.
        let setting = unsafe { &*setting };
        assert_eq!((setting.version, setting.kind), (0x1_3020, 0));
        with(|d| {
            if d.refuse == setting.id {
                return -1;
            }
            let Some(p) = profile(d, handle) else { return -1 };
            p.settings.insert(setting.id, (setting.value, false));
            0
        })
    }
    extern "C" fn get(_: Handle, handle: Handle, id: u32, out: *mut raw::Setting) -> i32 {
        with(|d| {
            let own = profile(d, handle).and_then(|p| p.settings.get(&id).copied());
            let global = d.open.first().and_then(|p| p.as_ref()?.settings.get(&id).copied());
            let Some((value, predefined)) = own.or(global) else { return SETTING_NOT_FOUND };
            // SAFETY: the caller's layout.
            let out = unsafe { &mut *out };
            assert_eq!(out.version, 0x1_3020);
            (out.value, out.predefined, out.location) = (value, predefined.into(), own.is_none().into());
            0
        })
    }
    extern "C" fn unset(_: Handle, handle: Handle, id: u32) -> i32 {
        with(|d| match profile(d, handle).and_then(|p| p.settings.remove(&id)) {
            Some(_) => 0,
            None => SETTING_NOT_FOUND,
        })
    }
    /// NVIDIA's own value for everything is 77.
    extern "C" fn reset(_: Handle, handle: Handle, id: u32) -> i32 {
        with(|d| {
            let Some(p) = profile(d, handle) else { return -1 };
            p.settings.insert(id, (77, true));
            0
        })
    }
    /// A driver from before the second version of the layout.
    extern "C" fn dlss(state: *mut raw::Dlss) -> i32 {
        // SAFETY: the caller's layout.
        let state = unsafe { &mut *state };
        if state.version != 0x1_0040 {
            return WRONG_VERSION;
        }
        assert_eq!(state.pid, 42);
        (state.sr, state.rr, state.fg) = (0b10_0010_1010, 1 << 9, 0b1010 | 1 << 17);
        (state.preset, state.fg_preset) = (11, 2);
        0
    }

    pub unsafe extern "C" fn query(id: u32) -> *const c_void {
        match id {
            0x6C2D_048C => error_text as *const c_void,
            0x2926_AAAD => version as *const c_void,
            0x0694_D52E => create_session as *const c_void,
            0xDAD9_CFF8 => destroy_session as *const c_void,
            0x375D_BD6B => load as *const c_void,
            0xFCBC_7E14 => save as *const c_void,
            0xCC17_6068 => create_profile as *const c_void,
            0x1709_3206 => delete_profile as *const c_void,
            0x617B_FF9F | 0xDA84_66A0 => global_profile as *const c_void,
            0x61CD_6FD6 => profile_info as *const c_void,
            0x7E4A_9A0B => find_profile as *const c_void,
            0x4347_A9DE => create_app as *const c_void,
            0xEEE5_66B2 => find_app as *const c_void,
            0x577D_D202 => set as *const c_void,
            0x73BF_8338 => get as *const c_void,
            0xE4A2_6362 => unset as *const c_void,
            0x53F0_381E => reset as *const c_void,
            0x3FD9_6FBA => dlss as *const c_void,
            _ => std::ptr::null(),
        }
    }
}

#[cfg(test)]
pub fn test_folder(name: &str) -> PathBuf {
    let dir = std::env::temp_dir().join(format!("flatline-test-{}-{name}", std::process::id()));
    fsx::remove_work_folder(&dir);
    dir
}

#[cfg(test)]
mod tests {
    use super::*;

    const GAME: &str = "Game.exe";

    fn drs(name: &str) -> Drs {
        fake::add("Base", &[], &[]);
        Drs { data: test_folder(name), api: Api::load(fake::query) }
    }

    fn setting(profile: &str, id: u32) -> Option<(u32, bool)> {
        fake::with(|d| d.named(profile).and_then(|p| p.settings.get(&id).copied()))
    }

    #[test]
    fn without_a_card_everything_says_so_and_keeps_the_notes() {
        if connect().is_ok() {
            eprintln!("SKIP: this PC has an NVIDIA driver");
            return;
        }
        let data = test_folder("no-card");
        let note = "# x\ngame.exe|Flatline game.exe|1|0|0|0\n";
        write_note(&data, CAPS_NOTE, Some(note)).unwrap();
        let mut drs = Drs::new(data.clone());
        assert!(matches!(drs.driver(), Driver::Missing(_)));
        let reason = "No NVIDIA driver found. The driver cap needs an NVIDIA GPU.";
        assert_eq!(drs.cap(GAME, 60).unwrap_err(), reason);
        assert_eq!(drs.uncap_all().unwrap_err(), reason);
        assert_eq!(drs.uncap("other.exe"), Ok(()), "nothing to undo needs no driver");
        assert!(drs.fixed_refresh(GAME, true).is_err());
        assert_eq!(drs.fixed_refresh_off(), Ok(0));
        assert!(drs.prefer_layered(false).is_err());
        assert!(drs.dlss_state(1).is_err());
        assert_eq!(read_note(&data, CAPS_NOTE).unwrap().unwrap(), note);
        fsx::remove_work_folder(&data);
    }

    #[test]
    fn a_cap_in_nvidias_profile_goes_back_as_it_was() {
        let mut drs = drs("cap");
        assert_eq!(drs.driver(), Driver::Here("581.05".into()));
        for (before, after) in
            [(None, None), (Some((90, false)), Some((90, false))), (Some((5, true)), Some((77, true)))]
        {
            fake::with(|d| d.saved.truncate(1));
            let own: Vec<_> = before.into_iter().map(|(v, p)| (FRAME_CAP, v, p)).collect();
            fake::add("Some Game", &["game.exe"], &own);
            assert_eq!(drs.cap(GAME, 141), Ok(Cap { fps: 141, profile: "Some Game".into() }));
            assert_eq!(drs.cap(GAME, 5000).unwrap().fps, 1023);
            assert_eq!(setting("Some Game", FRAME_CAP), Some((1023, false)));
            assert_eq!(drs.profile(GAME).unwrap().cap, 1023);
            assert_eq!(capped_games(&drs.data).unwrap(), ["game.exe"]);
            assert_eq!(drs.uncap("GAME.EXE"), Ok(()));
            assert_eq!(setting("Some Game", FRAME_CAP), after);
            assert!(!drs.data.join(CAPS_NOTE).exists());
        }
        assert_eq!(fake::with(|d| d.sessions), 0);
        fsx::remove_work_folder(&drs.data);
    }

    #[test]
    fn flatlines_own_profile_goes_with_the_last_of_its_changes() {
        let mut drs = drs("own");
        for cap_first in [true, false] {
            for uncap_first in [true, false] {
                if cap_first {
                    drs.cap(GAME, 60).unwrap();
                    drs.fixed_refresh(GAME, true).unwrap();
                } else {
                    drs.fixed_refresh(GAME, true).unwrap();
                    drs.cap(GAME, 60).unwrap();
                }
                assert_eq!(fixed_refresh_apps(&drs.data), ["game.exe"]);
                assert_eq!(drs.fixed_refresh_now().unwrap(), ["game.exe"]);
                let own = "Flatline Game.exe";
                if uncap_first {
                    drs.uncap(GAME).unwrap();
                    assert_eq!(setting(own, FRAME_CAP), None);
                    assert_eq!(setting(own, MONITOR_TECHNOLOGY[1]), Some((4, false)));
                    drs.fixed_refresh(GAME, false).unwrap();
                } else {
                    drs.fixed_refresh(GAME, false).unwrap();
                    assert_eq!(setting(own, MONITOR_TECHNOLOGY[0]), None);
                    assert_eq!(setting(own, FRAME_CAP), Some((60, false)));
                    drs.uncap(GAME).unwrap();
                }
                assert!(fake::with(|d| d.named(own).is_none()));
                assert_eq!(std::fs::read_dir(&drs.data).unwrap().count(), 0);
            }
        }
        fsx::remove_work_folder(&drs.data);
    }

    #[test]
    fn a_profile_with_a_setting_of_the_users_stays() {
        let mut drs = drs("users");
        drs.cap(GAME, 60).unwrap();
        let own = "Flatline Game.exe";
        fake::with(|d| {
            let p = d.saved.iter_mut().flatten().find(|p| p.name == own).unwrap();
            p.settings.insert(9, (1, false));
        });
        assert_eq!(drs.uncap_all().unwrap(), "Driver settings restored for game.exe.");
        assert_eq!((setting(own, FRAME_CAP), setting(own, 9)), (None, Some((1, false))));
        fsx::remove_work_folder(&drs.data);
    }

    #[test]
    fn a_note_never_deletes_nvidias_profile() {
        let mut drs = drs("nvidia");
        fake::add("Some Game", &["game.exe"], &[(FRAME_CAP, 60, false)]);
        write_note(&drs.data, CAPS_NOTE, Some("game.exe|Some Game|1|0|0|0\n")).unwrap();
        drs.uncap(GAME).unwrap();
        assert!(fake::with(|d| d.named("Some Game").is_some()));
        assert_eq!(setting("Some Game", FRAME_CAP), None);
        fsx::remove_work_folder(&drs.data);
    }

    #[test]
    fn a_change_the_driver_refuses_leaves_nothing_behind() {
        let mut drs = drs("refused");
        fake::with(|d| d.refuse = FRAME_CAP);
        assert_eq!(drs.cap(GAME, 60).unwrap_err(), "The driver refused the frame-rate cap: BAD (-1)");
        fake::with(|d| d.refuse = MONITOR_TECHNOLOGY[1]);
        let e = drs.fixed_refresh(GAME, true).unwrap_err();
        assert_eq!(e, "The driver refused fixed refresh for Game.exe: BAD (-1)");
        assert_eq!(std::fs::read_dir(&drs.data).unwrap().count(), 0);
        assert_eq!(fake::with(|d| (d.saved.len(), d.sessions)), (1, 0));
        fsx::remove_work_folder(&drs.data);
    }

    #[test]
    fn a_note_stays_until_the_driver_saved_the_undo() {
        let mut drs = drs("unsaved");
        drs.cap(GAME, 60).unwrap();
        drs.fixed_refresh(GAME, true).unwrap();
        fake::with(|d| d.refuse_saving = true);
        assert!(drs.uncap(GAME).unwrap_err().contains("did not save"));
        assert!(drs.fixed_refresh_off().is_err());
        assert_eq!((capped_games(&drs.data).unwrap().len(), fixed_refresh_apps(&drs.data).len()), (1, 1));
        fake::with(|d| d.refuse_saving = false);
        assert_eq!((drs.uncap(GAME), drs.fixed_refresh_off()), (Ok(()), Ok(1)));
        assert_eq!(fake::with(|d| d.saved.iter().flatten().count()), 1);
        fsx::remove_work_folder(&drs.data);
    }

    #[test]
    fn a_clean_driver_install_is_noticed_and_repaired() {
        let mut drs = drs("reinstall");
        drs.fixed_refresh(GAME, true).unwrap();
        fake::with(|d| d.saved.truncate(1));
        assert_eq!(fixed_refresh_apps(&drs.data), ["game.exe"]);
        assert!(drs.fixed_refresh_now().unwrap().is_empty());
        drs.fixed_refresh(GAME, true).unwrap();
        assert_eq!(drs.fixed_refresh_now().unwrap(), ["game.exe"]);
        fake::with(|d| d.saved.truncate(1));
        assert_eq!(drs.fixed_refresh_off(), Ok(1), "a profile that is gone needs no undo");
        fsx::remove_work_folder(&drs.data);
    }

    #[test]
    fn a_damaged_note_stops_every_change() {
        let mut drs = drs("damaged");
        let good = "# x\na.exe|P|0|1|90|0\ngame.exe|P|0|1|90|0\n";
        for bad in ["", "# x\n", &good[..good.len() - 1], &good[..good.len() - 6], "# x\nsomething else\n"] {
            write_note(&drs.data, CAPS_NOTE, Some(bad)).unwrap();
            for e in [drs.cap(GAME, 60).unwrap_err(), drs.uncap(GAME).unwrap_err(), drs.uncap_all().unwrap_err()] {
                assert!(e.contains(CAPS_NOTE), "{e}");
            }
            assert!(drs.fixed_refresh(GAME, true).is_err(), "its profile may be one the cap made");
            assert_eq!(std::fs::read_to_string(drs.data.join(CAPS_NOTE)).unwrap(), bad);
        }
        assert_eq!(fake::with(|d| d.saved.len()), 1);
        fsx::remove_work_folder(&drs.data);
    }

    #[test]
    fn present_method_goes_back_in_the_profile_it_was_changed_in() {
        let mut drs = drs("present");
        assert_eq!(drs.present_method(), Ok(2));
        assert_eq!(drs.prefer_layered(false), Ok(2), "nothing of Flatline's to undo");
        fake::with(|d| d.saved[0].as_mut().unwrap().settings.insert(PRESENT_METHOD, (0, false)));
        assert_eq!(drs.prefer_layered(true), Ok(PRESENT_LAYERED));
        assert_eq!(drs.prefer_layered(true), Ok(PRESENT_LAYERED));
        assert!(present_method_changed(&drs.data));
        // Another profile becomes the global one.
        fake::with(|d| d.saved.insert(0, Some(fake::Profile { name: "Other".into(), ..Default::default() })));
        assert_eq!(drs.prefer_layered(false), Ok(2));
        assert_eq!(setting("Base", PRESENT_METHOD), Some((0, false)));
        assert!(!present_method_changed(&drs.data));
        fake::with(|d| d.refuse = PRESENT_METHOD);
        assert!(drs.prefer_layered(true).is_err());
        assert!(!present_method_changed(&drs.data));
        fsx::remove_work_folder(&drs.data);
    }

    #[test]
    fn reads_dlss_settings_from_the_game_then_the_global_profile() {
        let mut drs = drs("dlss");
        let global = [(SR_PRESET, 0xFF_FFFF), (RR_DRIVER, 1), (FG_DRIVER, 1), (RTX_HDR, 1)];
        fake::with(|d| {
            d.saved[0].as_mut().unwrap().settings = global.map(|(id, value)| (id, (value, false))).into();
        });
        let read = drs.profile(GAME).unwrap();
        assert_eq!((read.name.as_str(), read.cap, read.sr_preset, read.rr_preset), ("", 0, 0xFF_FFFF, -1));
        assert!(read.rtx_hdr);
        fake::add("Some Game", &["game.exe"], &[(RTX_HDR, 0, false), (SR_PRESET, 11, false), (FG_DRIVER, 0, false)]);
        let read = drs.profile(GAME).unwrap();
        assert_eq!((read.name.as_str(), read.sr_preset, read.rtx_hdr), ("Some Game", 11, false));
        assert_eq!(read.driver_dlss, Parts { sr: false, rr: true, fg: false });
        assert_eq!(
            drs.dlss_state(42),
            Ok(DlssState {
                sr_preset: 11,
                rr_preset: -1,
                fg_preset: -1,
                from_driver: Parts { sr: true, ..Default::default() },
                started: Parts { sr: true, rr: true, fg: false },
            })
        );
    }

    #[test]
    fn the_newest_wish_for_a_game_counts() {
        let mut q = Queue::default();
        let exe = || GAME.to_owned();
        for job in [
            Job::Cap { exe: exe(), fps: 60 },
            Job::Profile { exe: exe() },
            Job::Uncap { exe: "game.exe".into() },
            Job::Cap { exe: "b.exe".into(), fps: 30 },
            Job::Profile { exe: exe() },
            Job::Cap { exe: exe(), fps: 90 },
        ] {
            q.add(job);
        }
        let left =
            [Job::Cap { exe: "b.exe".into(), fps: 30 }, Job::Profile { exe: exe() }, Job::Cap { exe: exe(), fps: 90 }];
        assert_eq!(q.jobs, left);
    }

    #[test]
    fn closing_finishes_what_is_to_be_undone() {
        let data = test_folder("worker");
        write_note(&data, CAPS_NOTE, Some("game.exe|Gone|0|0|0|0\n")).unwrap();
        let (go, wait) = std::sync::mpsc::channel::<()>();
        // The worker waits in its first news until the work is lined up.
        let worker = Worker::with(Drs { data: data.clone(), api: Api::load(fake::query) }, move || _ = wait.recv());
        worker.ask(Job::Uncap { exe: GAME.into() });
        worker.ask(Job::Cap { exe: "b.exe".into(), fps: 60 });
        std::thread::scope(|s| {
            let desk = worker.desk.clone();
            s.spawn(move || {
                while !desk.lock().stop {
                    std::thread::yield_now();
                }
                drop(go);
            });
            drop(worker);
        });
        assert!(capped_games(&data).unwrap().is_empty(), "the undo ran and the cap didn't");
        fsx::remove_work_folder(&data);
    }

    #[test]
    fn the_worker_answers() {
        let data = test_folder("answers");
        let (news, wait) = std::sync::mpsc::channel();
        let drs = Drs { data: data.clone(), api: Api::load(fake::query) };
        let worker = Worker::with(drs, move || _ = news.send(()));
        worker.ask(Job::PresentMethod);
        let mut answers = Vec::new();
        while answers.len() < 2 {
            wait.recv_timeout(std::time::Duration::from_secs(10)).unwrap();
            answers.extend(worker.take());
        }
        assert_eq!(answers[0], Done::Driver);
        assert!(matches!(&answers[1], Done::PresentMethod { asked: false, result: Err(_) }), "{answers:?}");
        assert_eq!(worker.driver(), Driver::Here("581.05".into()));
    }

    #[test]
    fn a_profile_that_replaced_flatlines_own_is_noted_anew() {
        let mut drs = drs("replaced");
        drs.cap(GAME, 141).unwrap();
        // A driver update removed Flatline's profile and brought one for the game.
        fake::with(|d| d.saved.truncate(1));
        fake::add("Some Game", &["game.exe"], &[]);
        drs.cap(GAME, 120).unwrap();
        assert_eq!(setting("Some Game", FRAME_CAP), Some((120, false)));
        drs.uncap(GAME).unwrap();
        assert_eq!(setting("Some Game", FRAME_CAP), None);
        assert!(capped_games(&drs.data).unwrap().is_empty());
    }

    #[test]
    fn a_game_that_moved_to_another_profile_leaves_nothing_in_either() {
        let mut drs = drs("moved");
        let take = |from: &str| {
            fake::with(|d| {
                d.saved.iter_mut().flatten().filter(|p| p.name == from).for_each(|p| p.apps.clear());
            });
        };
        fake::add("Old", &["game.exe"], &[(FRAME_CAP, 90, false)]);
        drs.cap(GAME, 141).unwrap();
        drs.fixed_refresh(GAME, true).unwrap();
        take("Old");
        fake::add("New", &["game.exe"], &[(FRAME_CAP, 100, false)]);
        drs.cap(GAME, 120).unwrap();
        drs.fixed_refresh(GAME, true).unwrap();
        assert_eq!((setting("Old", FRAME_CAP), setting("New", FRAME_CAP)), (Some((90, false)), Some((120, false))));
        assert_eq!(MONITOR_TECHNOLOGY.map(|id| setting("Old", id)), [None; 2]);
        // Refused in the new one: nothing of it stays noted.
        take("New");
        fake::add("Newest", &["game.exe"], &[]);
        fake::with(|d| d.refuse = FRAME_CAP);
        assert!(drs.cap(GAME, 60).is_err());
        assert_eq!(setting("New", FRAME_CAP), Some((120, false)));
        assert_eq!(capped_games(&drs.data).unwrap(), ["game.exe"], "its undo was refused too");
        fake::with(|d| d.refuse = 0);
        drs.cap(GAME, 60).unwrap();
        drs.uncap(GAME).unwrap();
        drs.fixed_refresh(GAME, false).unwrap();
        assert_eq!((setting("New", FRAME_CAP), setting("Newest", FRAME_CAP)), (Some((100, false)), None));
        assert_eq!(MONITOR_TECHNOLOGY.map(|id| setting("New", id)), [None; 2]);
        // Flatline's own profile, next to one the driver has got since.
        take("Newest");
        drs.cap(GAME, 60).unwrap();
        take("Flatline Game.exe");
        fake::add("Last", &["game.exe"], &[]);
        drs.cap(GAME, 70).unwrap();
        assert!(fake::with(|d| d.named("Flatline Game.exe").is_none()));
        drs.uncap(GAME).unwrap();
        assert_eq!(setting("Last", FRAME_CAP), None);
        assert_eq!(std::fs::read_dir(&drs.data).unwrap().count(), 0);
        fsx::remove_work_folder(&drs.data);
    }
}
