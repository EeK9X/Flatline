//! The G-SYNC values the NVIDIA driver reads as it starts, from its own key in the registry. `core::gsync` knows what
//! they mean. A change counts after a restart of the driver, or of Windows.
//!
//! What was there goes into an undo note before the first change. A value's note stays until that value is back.

use crate::drs::{damaged, read_note, write_note};
use crate::win::{Key, filetime};
use appkit::sys::{Wide, from_wide};
use flatline_core::gsync::{self, TWEAKS};
use flatline_core::settings::GsyncSaved;
use std::collections::BTreeMap;
use std::fmt::Write as _;
use std::path::Path;
use windows::Win32::Devices::DeviceAndDriverInstallation::*;
use windows::Win32::Foundation::{ERROR_FILE_NOT_FOUND, ERROR_SUCCESS};
use windows::Win32::System::Registry::*;
use windows::Win32::System::SystemInformation::{GetSystemTimeAsFileTime, GetTickCount64};
use windows::core::PCWSTR;

/// The undo note, in the Data folder.
pub const NOTE: &str = "gsync-backup.ini";
const CLASS: &str = "SYSTEM\\CurrentControlSet\\Control\\Class";
const NO_CARD: &str = "No NVIDIA graphics card found.";

pub type Tweaks = [Option<u32>; TWEAKS.len()];

/// What the driver has.
#[derive(Clone, Debug, Default, PartialEq, Eq)]
pub struct Values {
    /// The graphics card's name.
    pub card: String,
    /// In the order of `core::gsync::TWEAKS`; None: not set, so the driver uses its default.
    pub tweaks: Tweaks,
    /// What other tools changed: "name = value (meaning)".
    pub others: Vec<String>,
}

// ---- graphics cards ----

struct Card {
    name: String,
    /// `{4d36e968-e325-11ce-bfc1-08002be10318}\0001`
    driver: String,
    root: HKEY,
    /// Where its driver's values are.
    path: String,
}

impl Card {
    fn open(&self, access: REG_SAM_FLAGS) -> Option<Key> {
        Key::open_for(self.root, &self.path, access)
    }
}

/// Windows' list of the display adapters that are present.
struct Adapters(HDEVINFO);

impl Drop for Adapters {
    fn drop(&mut self) {
        // SAFETY: made in `all`, ended only here.
        unsafe { _ = SetupDiDestroyDeviceInfoList(self.0) }
    }
}

impl Adapters {
    fn all() -> Option<Self> {
        // SAFETY: asks for a list; Drop ends it.
        unsafe {
            SetupDiGetClassDevsW(Some(&GUID_DEVCLASS_DISPLAY), PCWSTR::null(), None, DIGCF_PRESENT).ok().map(Self)
        }
    }

    /// The NVIDIA cards.
    fn nvidia(&self) -> Vec<(SP_DEVINFO_DATA, Card)> {
        let mut out = Vec::new();
        for i in 0..64 {
            let mut at = SP_DEVINFO_DATA { cbSize: size_of::<SP_DEVINFO_DATA>() as u32, ..Default::default() };
            // SAFETY: the list is open, and `at` says its size.
            if unsafe { SetupDiEnumDeviceInfo(self.0, i, &mut at) }.is_err() {
                break;
            }
            let driver = self.text(&at, SPDRP_DRIVER);
            if self.text(&at, SPDRP_HARDWAREID).to_ascii_uppercase().contains("VEN_10DE") && !driver.is_empty() {
                let path = format!("{CLASS}\\{driver}");
                out.push((at, Card { name: self.text(&at, SPDRP_DEVICEDESC), driver, root: HKEY_LOCAL_MACHINE, path }));
            }
        }
        out
    }

    /// The first text of a property. Hardware ids are several, the first is the most exact one.
    fn text(&self, at: &SP_DEVINFO_DATA, property: SETUP_DI_REGISTRY_PROPERTY) -> String {
        let mut bytes = [0u8; 4096];
        // SAFETY: the list is open, and the buffer says its own size.
        let ok = unsafe { SetupDiGetDeviceRegistryPropertyW(self.0, at, property, None, Some(&mut bytes), None) };
        let letters: Vec<u16> = bytes.as_chunks::<2>().0.iter().map(|b| u16::from_le_bytes(*b)).collect();
        if ok.is_ok() { from_wide(&letters) } else { String::new() }
    }
}

fn cards() -> Vec<Card> {
    Adapters::all().map(|list| list.nvidia().into_iter().map(|(_, card)| card).collect()).unwrap_or_default()
}

// ---- registry values ----

/// The driver takes a number, or the first four bytes of a binary value.
fn read_value(key: &Key, name: &str) -> Option<u32> {
    let name = Wide::new(name);
    let mut bytes = [0u8; 8];
    let mut size = bytes.len() as u32;
    let kinds = RRF_RT_REG_DWORD | RRF_RT_REG_BINARY;
    // SAFETY: the buffer and its size match.
    let ok = unsafe {
        RegGetValueW(key.raw(), None, name.p(), kinds, None, Some(bytes.as_mut_ptr().cast()), Some(&mut size))
    };
    let [a, b, c, d, ..] = bytes;
    (ok == ERROR_SUCCESS && size >= 4).then(|| u32::from_le_bytes([a, b, c, d]))
}

/// None removes the value.
fn write_value(key: &Key, name: &str, value: Option<u32>) -> bool {
    let name = Wide::new(name);
    // SAFETY: the key is open for writing, and the four bytes are what a DWORD needs.
    let status = unsafe {
        match value {
            Some(value) => RegSetValueExW(key.raw(), name.p(), None, REG_DWORD, Some(&value.to_le_bytes())),
            None => RegDeleteValueW(key.raw(), name.p()),
        }
    };
    status == ERROR_SUCCESS || (value.is_none() && status == ERROR_FILE_NOT_FOUND)
}

// ---- the undo note ----

/// (driver key, value name): what was there; None: nothing.
type Notes = BTreeMap<(String, String), Option<u32>>;

fn parse(text: &str) -> Option<Notes> {
    let mut notes = Notes::new();
    for line in text.lines().filter(|line| !line.is_empty() && !line.starts_with(';')) {
        let (place, value) = line.rsplit_once('=')?;
        let (driver, name) = place.split_once('|')?;
        let value = match value.strip_prefix("0x") {
            Some(hex) => Some(u32::from_str_radix(hex, 16).ok()?),
            None if value == "absent" => None,
            None => return None,
        };
        notes.insert((driver.into(), name.into()), value);
    }
    (!notes.is_empty()).then_some(notes)
}

fn read_notes(data: &Path) -> Result<Notes, String> {
    match read_note(data, NOTE)? {
        Some(text) => parse(&text).ok_or_else(|| damaged(NOTE)),
        None => Ok(Notes::new()),
    }
}

fn write_notes(data: &Path, notes: &Notes) -> Result<(), String> {
    if notes.is_empty() {
        return write_note(data, NOTE, None);
    }
    let mut text = String::from("; Flatline: G-SYNC driver values as they were before Flatline changed them.\n");
    for ((driver, name), value) in notes {
        let value = value.map_or("absent".into(), |v| format!("0x{v:08X}"));
        _ = writeln!(text, "{driver}|{name}={value}");
    }
    write_note(data, NOTE, Some(&text))
}

/// Flatline has changed something that it can put back.
pub fn changed(data: &Path) -> bool {
    data.join(NOTE).exists()
}

// ---- read, change, undo ----

/// None: no NVIDIA card. With several cards, the first speaks for all: they get the same values.
pub fn read() -> Option<Values> {
    cards().first().map(read_card)
}

/// The tweaks that have a value on any NVIDIA card, by their place in `core::gsync::TWEAKS`.
pub fn changed_on_any_card() -> Vec<usize> {
    let all: Vec<_> = cards().iter().map(|card| read_card(card).tweaks).collect();
    (0..TWEAKS.len()).filter(|i| all.iter().any(|tweaks| tweaks[*i].is_some())).collect()
}

fn read_card(card: &Card) -> Values {
    let key = card.open(KEY_QUERY_VALUE);
    let value = |name| read_value(key.as_ref()?, name);
    let others = gsync::WATCHED.iter().filter_map(|(name, default, meaning)| {
        value(name).filter(|v| v != default).map(|v| format!("{name} = {v} ({meaning})"))
    });
    Values { card: card.name.clone(), others: others.collect(), tweaks: TWEAKS.map(|t| value(t.value_name)) }
}

/// Writes these tweaks, by their place in `core::gsync::TWEAKS`, on every NVIDIA card. None: the driver's default.
pub fn write(data: &Path, changes: &[(usize, Option<u32>)]) -> Result<(), String> {
    write_on(&cards(), data, changes)
}

fn write_on(cards: &[Card], data: &Path, changes: &[(usize, Option<u32>)]) -> Result<(), String> {
    if cards.is_empty() {
        return Err(NO_CARD.into());
    }
    let changes: Vec<(&str, Option<u32>)> =
        changes.iter().filter_map(|(i, value)| Some((TWEAKS.get(*i)?.value_name, *value))).collect();
    let mut notes = read_notes(data)?;
    let mut keys = Vec::new();
    for card in cards {
        let Some(key) = card.open(KEY_QUERY_VALUE | KEY_SET_VALUE) else {
            return Err(format!("Windows didn't let Flatline open the driver settings of {}.", card.name));
        };
        for (name, _) in &changes {
            let place = (card.driver.clone(), (*name).to_owned());
            notes.entry(place).or_insert_with(|| read_value(&key, name));
        }
        keys.push((card, key));
    }
    write_notes(data, &notes).map_err(|e| format!("{e} So nothing was changed."))?;
    for (card, key) in &keys {
        if !changes.iter().all(|(name, value)| write_value(key, name, *value)) {
            return Err(format!("Windows didn't accept the change to {}.", card.name));
        }
    }
    Ok(())
}

/// Puts every value back as it was. What could not be put back stays in the note.
pub fn restore(data: &Path) -> Result<(), String> {
    if !changed(data) {
        return Ok(());
    }
    restore_on(&cards(), data)
}

fn restore_on(cards: &[Card], data: &Path) -> Result<(), String> {
    let mut notes = read_notes(data)?;
    let mut refused = false;
    for card in cards {
        let key = card.open(KEY_QUERY_VALUE | KEY_SET_VALUE);
        notes.retain(|(driver, name), before| {
            if *driver != card.driver {
                return true;
            }
            // Only Flatline's own values, whatever the note says.
            let done = !gsync::is_tweak_value(name) || key.as_ref().is_some_and(|key| write_value(key, name, *before));
            refused |= !done;
            !done
        });
    }
    write_notes(data, &notes)?;
    if refused {
        Err("Some G-SYNC driver values could not be put back.".into())
    } else if !notes.is_empty() {
        Err("Some G-SYNC driver values belong to a graphics card that isn't there now, so they could not be put back."
            .into())
    } else {
        Ok(())
    }
}

/// Restarts the NVIDIA driver: screens go black for a few seconds. True: Windows needs a restart to finish it.
pub fn restart_driver() -> Result<bool, String> {
    let list = Adapters::all().ok_or(NO_CARD)?;
    let cards = list.nvidia();
    if cards.is_empty() {
        return Err(NO_CARD.into());
    }
    let mut needs_restart = false;
    let mut result = Ok(());
    for (at, card) in &cards {
        match list.restart(at) {
            Ok(restart) => needs_restart |= restart,
            Err(e) => result = Err(format!("Windows didn't restart {} (error {}).", card.name, e.code().0 & 0xFFFF)),
        }
    }
    result.map(|()| needs_restart)
}

impl Adapters {
    fn restart(&self, at: &SP_DEVINFO_DATA) -> windows::core::Result<bool> {
        let mut change = SP_PROPCHANGE_PARAMS::default();
        change.ClassInstallHeader.cbSize = size_of::<SP_CLASSINSTALL_HEADER>() as u32;
        change.ClassInstallHeader.InstallFunction = DIF_PROPERTYCHANGE;
        change.StateChange = DICS_PROPCHANGE;
        change.Scope = DICS_FLAG_GLOBAL;
        let mut after =
            SP_DEVINSTALL_PARAMS_W { cbSize: size_of::<SP_DEVINSTALL_PARAMS_W>() as u32, ..Default::default() };
        // SAFETY: the device is in this open list, and each layout says its size.
        unsafe {
            let size = size_of::<SP_PROPCHANGE_PARAMS>() as u32;
            SetupDiSetClassInstallParamsW(self.0, Some(at), Some(&change.ClassInstallHeader), size)?;
            SetupDiCallClassInstaller(DIF_PROPERTYCHANGE, self.0, Some(at))?;
            let read = SetupDiGetDeviceInstallParamsW(self.0, Some(at), &mut after).is_ok();
            Ok(read && (after.Flags.0 & (DI_NEEDREBOOT.0 | DI_NEEDRESTART.0)) != 0)
        }
    }
}

// ---- the choices in the settings ----

/// Now, as a FILETIME (UTC), for `GsyncSaved::changed_at`.
pub fn now() -> u64 {
    // SAFETY: only reads the clock.
    filetime(unsafe { GetSystemTimeAsFileTime() })
}

/// When Windows started, on the same clock.
pub fn windows_started() -> u64 {
    // SAFETY: only reads a counter.
    now().saturating_sub(unsafe { GetTickCount64() } * 10_000)
}

/// Brings the saved choices in line with the driver after a read. The first time, Flatline takes over what is there.
/// Later, a Windows start a minute or more after the last change means that the driver has loaded it.
pub fn settle(saved: &mut Option<GsyncSaved>, tweaks: &Tweaks, windows_started: u64) {
    let saved = saved.get_or_insert_with(|| {
        let mut choice = [None; TWEAKS.len()];
        for ((choice, tweak), value) in choice.iter_mut().zip(&TWEAKS).zip(tweaks) {
            *choice = tweak.choice_for(*value);
        }
        GsyncSaved { choice, pending: false, changed_at: 0 }
    });
    if saved.pending && saved.changed_at != 0 && windows_started > saved.changed_at.saturating_add(600_000_000) {
        saved.pending = false;
    }
}

/// The saved choices that the driver no longer has, as changes for `write`: a clean driver install removes them.
pub fn missing(saved: &GsyncSaved, tweaks: &Tweaks) -> Vec<(usize, Option<u32>)> {
    let wanted = saved.choice.iter().zip(&TWEAKS).zip(tweaks).enumerate();
    wanted
        .filter(|(_, ((choice, tweak), value))| choice.is_some() && tweak.choice_for(**value) != **choice)
        .filter_map(|(i, ((choice, tweak), _))| Some((i, tweak.choices.get((*choice)?)?.1)))
        .collect()
}

#[cfg(test)]
mod tests {
    use super::*;
    use crate::drs::test_folder;
    use appkit::fsx;

    /// A key of its own for one test, in the user's part of the registry.
    struct Place(String);

    impl Place {
        fn new(name: &str) -> Self {
            Self(format!("Software\\Flatline-test-{}-{name}", std::process::id()))
        }

        fn card(&self, number: u32) -> Card {
            let driver = format!("{{class}}\\{number:04}");
            let path = format!("{}\\{driver}", self.0);
            let mut key = HKEY::default();
            // SAFETY: makes a key for this test and closes it.
            unsafe {
                RegCreateKeyW(HKEY_CURRENT_USER, Wide::new(&path).p(), &mut key).ok().unwrap();
                RegCloseKey(key).ok().unwrap();
            }
            Card { name: format!("Card {number}"), driver, root: HKEY_CURRENT_USER, path }
        }
    }

    impl Drop for Place {
        fn drop(&mut self) {
            // SAFETY: removes this test's own key.
            unsafe { _ = RegDeleteTreeW(HKEY_CURRENT_USER, Wide::new(&self.0).p()) }
        }
    }

    fn set(card: &Card, name: &str, value: Option<u32>) {
        assert!(write_value(&card.open(KEY_SET_VALUE).unwrap(), name, value));
    }

    #[test]
    fn without_a_card_nothing_is_changed_and_the_note_stays() {
        if !cards().is_empty() {
            eprintln!("SKIP: this PC has an NVIDIA card");
            return;
        }
        let data = test_folder("vrr-none");
        assert_eq!(read(), None);
        assert_eq!(write(&data, &[(0, Some(1))]).unwrap_err(), NO_CARD);
        assert_eq!(restart_driver().unwrap_err(), NO_CARD);
        assert_eq!(restore(&data), Ok(()));
        assert!(!data.exists());
    }

    #[test]
    fn values_go_back_as_they_were_on_every_card() {
        let place = Place::new("back");
        let data = test_folder("vrr-back");
        let cards = [place.card(1), place.card(2)];
        let [split, smoothing] = [TWEAKS[0].value_name, TWEAKS[1].value_name];
        set(&cards[1], smoothing, Some(7));
        write_on(&cards, &data, &[(0, Some(gsync::SPLIT_LOWEST)), (1, Some(0))]).unwrap();
        write_on(&cards, &data, &[(1, None)]).unwrap();
        for card in &cards {
            assert_eq!(read_card(card).tweaks[..2], [Some(gsync::SPLIT_LOWEST), None]);
        }
        assert!(changed(&data));
        restore_on(&cards, &data).unwrap();
        assert_eq!(read_card(&cards[0]).tweaks, [None; 5]);
        assert_eq!(read_card(&cards[1]).tweaks[..2], [None, Some(7)]);
        assert!(!changed(&data));
        set(&cards[0], split, Some(1));
        assert_eq!(read_card(&cards[0]).tweaks[0], Some(1));
        fsx::remove_work_folder(&data);
    }

    #[test]
    fn a_card_that_is_away_keeps_its_note() {
        let place = Place::new("away");
        let data = test_folder("vrr-away");
        let cards = [place.card(1), place.card(2)];
        write_on(&cards, &data, &[(2, Some(1000))]).unwrap();
        let e = restore_on(&cards[..1], &data).unwrap_err();
        assert!(e.contains("isn't there now"), "{e}");
        assert_eq!(read_notes(&data).unwrap().len(), 1);
        assert_eq!(read_card(&cards[1]).tweaks[2], Some(1000));
        restore_on(&cards, &data).unwrap();
        assert_eq!(read_card(&cards[1]).tweaks[2], None);
        assert!(!changed(&data));
        fsx::remove_work_folder(&data);
    }

    #[test]
    fn undo_touches_only_flatlines_values() {
        let place = Place::new("only");
        let data = test_folder("vrr-only");
        let card = place.card(1);
        set(&card, "Other", Some(5));
        write_note(&data, NOTE, Some(&format!("{}|Other=absent\n", card.driver))).unwrap();
        restore_on(&[card], &data).unwrap();
        let card = place.card(1);
        assert_eq!(read_value(&card.open(KEY_QUERY_VALUE).unwrap(), "Other"), Some(5));
        assert!(!changed(&data));
        fsx::remove_work_folder(&data);
    }

    #[test]
    fn a_damaged_note_stops_every_change() {
        let place = Place::new("damaged");
        let data = test_folder("vrr-damaged");
        let cards = [place.card(1)];
        for bad in ["", "; x\n", "a|vrrMonAdj=0x0000", "a|vrrMonAdj=\n", "a|vrrMonAdj=0xZZ\n", "vrrMonAdj=0x1\n"] {
            write_note(&data, NOTE, Some(bad)).unwrap();
            assert!(write_on(&cards, &data, &[(0, Some(1))]).unwrap_err().contains(NOTE));
            assert!(restore_on(&cards, &data).unwrap_err().contains(NOTE));
            assert_eq!(std::fs::read_to_string(data.join(NOTE)).unwrap(), bad);
        }
        assert_eq!(read_card(&cards[0]).tweaks, [None; 5]);
        fsx::remove_work_folder(&data);
    }

    #[test]
    fn binary_values_and_other_tools_are_read() {
        let place = Place::new("binary");
        let card = place.card(1);
        set(&card, "VRRAlwaysOn", Some(1));
        set(&card, "vrrDecayCoefficient", Some(30));
        let key = card.open(KEY_SET_VALUE).unwrap();
        for (tweak, bytes) in [(3, &[75u8, 0, 0, 0][..]), (4, &[10u8, 0][..])] {
            let name = Wide::new(TWEAKS[tweak].value_name);
            // SAFETY: writes these bytes to this test's own key.
            unsafe { RegSetValueExW(key.raw(), name.p(), None, REG_BINARY, Some(bytes)).ok().unwrap() };
        }
        let read = read_card(&card);
        assert_eq!(read.tweaks, [None, None, None, Some(75), None]);
        assert_eq!(read.others, [format!("VRRAlwaysOn = 1 ({})", gsync::WATCHED[0].2)]);
    }

    #[test]
    fn saved_choices_follow_the_driver() {
        let mut saved = None;
        let tweaks = [Some(gsync::SPLIT_LOWEST), None, Some(1234), None, None];
        settle(&mut saved, &tweaks, 0);
        let mut known = saved.unwrap();
        assert_eq!(known.choice, [Some(1), Some(0), None, Some(0), Some(0)]);
        assert!(missing(&known, &tweaks).is_empty());
        // A clean install took everything out; a choice that isn't Flatline's stays out.
        assert_eq!(missing(&known, &[None; 5]), [(0, Some(gsync::SPLIT_LOWEST))]);
        known.pending = true;
        known.changed_at = 1_000;
        for (started, pending) in [(600_001_000, true), (600_001_001, false)] {
            let mut saved = Some(known);
            settle(&mut saved, &tweaks, started);
            assert_eq!(saved.unwrap().pending, pending);
        }
        assert!(windows_started() < now());
    }
}
