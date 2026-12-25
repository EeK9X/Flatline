//! Key names, pressing keys for the user, and reading a shortcut from the keyboard.

use std::cell::{Cell, RefCell};

use windows::Win32::Foundation::*;
use windows::Win32::UI::Input::KeyboardAndMouse::*;
use windows::Win32::UI::WindowsAndMessaging::*;

use crate::sys::instance;

/// Names as written in settings files. The first name of a key is the one shown.
const NAMES: &[(&str, VIRTUAL_KEY)] = &[
    ("Win", VK_LWIN),
    ("Ctrl", VK_CONTROL),
    ("Control", VK_CONTROL),
    ("Alt", VK_MENU),
    ("Shift", VK_SHIFT),
    ("PrintScreen", VK_SNAPSHOT),
    ("PrtScn", VK_SNAPSHOT),
    ("Enter", VK_RETURN),
    ("Space", VK_SPACE),
    ("Tab", VK_TAB),
    ("Esc", VK_ESCAPE),
    ("Escape", VK_ESCAPE),
    ("Backspace", VK_BACK),
    ("Delete", VK_DELETE),
    ("Insert", VK_INSERT),
    ("Home", VK_HOME),
    ("End", VK_END),
    ("PageUp", VK_PRIOR),
    ("PageDown", VK_NEXT),
    ("ArrowUp", VK_UP),
    ("ArrowDown", VK_DOWN),
    ("ArrowLeft", VK_LEFT),
    ("ArrowRight", VK_RIGHT),
    ("CapsLock", VK_CAPITAL),
    ("VolumeUp", VK_VOLUME_UP),
    ("VolumeDown", VK_VOLUME_DOWN),
    ("Mute", VK_VOLUME_MUTE),
    ("PlayPause", VK_MEDIA_PLAY_PAUSE),
    ("NextTrack", VK_MEDIA_NEXT_TRACK),
    ("PrevTrack", VK_MEDIA_PREV_TRACK),
    ("BrowserBack", VK_BROWSER_BACK),
    ("BrowserForward", VK_BROWSER_FORWARD),
];

/// The key a name stands for, in any case.
pub fn parse(name: &str) -> Option<VIRTUAL_KEY> {
    if let Some(k) = NAMES.iter().find(|(n, _)| n.eq_ignore_ascii_case(name)) {
        return Some(k.1);
    }
    let up = name.to_ascii_uppercase();
    match up.as_bytes() {
        [c] if c.is_ascii_uppercase() || c.is_ascii_digit() => Some(VIRTUAL_KEY(*c as u16)),
        [b'F', rest @ ..] if !rest.is_empty() && rest.iter().all(u8::is_ascii_digit) => {
            let n: u16 = up[1..].parse().ok()?;
            (1..=24).contains(&n).then(|| VIRTUAL_KEY(VK_F1.0 + n - 1))
        }
        _ => None,
    }
}

pub fn name(vk: VIRTUAL_KEY) -> Option<String> {
    if let Some(k) = NAMES.iter().find(|(_, k)| *k == vk) {
        return Some(k.0.into());
    }
    match vk.0 {
        c @ (0x30..=0x39 | 0x41..=0x5A) => Some((c as u8 as char).into()),
        c if (VK_F1.0..=VK_F24.0).contains(&c) => Some(format!("F{}", c - VK_F1.0 + 1)),
        _ => None,
    }
}

/// Keys pressed together, such as Ctrl+Shift+T, in the order they go down.
#[derive(Clone, Debug, PartialEq, Eq, Default)]
pub struct Chord(pub Vec<VIRTUAL_KEY>);

pub const MAX_KEYS: usize = 8;

impl Chord {
    pub fn parse(text: &str) -> Result<Chord, String> {
        let mut keys = Vec::new();
        for part in text.split('+').map(str::trim) {
            if part.is_empty() {
                return Err("empty step".into());
            }
            let vk = parse(part).ok_or_else(|| format!("unknown key \"{part}\""))?;
            if keys.len() == MAX_KEYS {
                return Err("too many keys in one combo".into());
            }
            keys.push(vk);
        }
        Ok(Chord(keys))
    }

    pub fn press(&self) {
        send(&self.0.iter().map(|&k| key(k, false)).collect::<Vec<_>>());
    }
    /// In reverse, so modifiers come up last. False: Windows took none of it, as while the lock screen shows.
    pub fn release(&self) -> bool {
        send(&self.0.iter().rev().map(|&k| key(k, true)).collect::<Vec<_>>())
    }
    pub fn tap(&self) {
        self.press();
        self.release();
    }
}

impl std::fmt::Display for Chord {
    fn fmt(&self, f: &mut std::fmt::Formatter) -> std::fmt::Result {
        let names: Vec<String> = self.0.iter().filter_map(|&k| name(k)).collect();
        f.write_str(&names.join("+"))
    }
}

/// Types a text, any language, whatever the keyboard layout.
pub fn type_text(text: &str) {
    for u in text.encode_utf16() {
        let one = |flags| {
            let ki = KEYBDINPUT { wScan: u, dwFlags: KEYEVENTF_UNICODE | flags, ..Default::default() };
            INPUT { r#type: INPUT_KEYBOARD, Anonymous: INPUT_0 { ki } }
        };
        send(&[one(KEYBD_EVENT_FLAGS(0)), one(KEYEVENTF_KEYUP)]);
    }
}

fn key(vk: VIRTUAL_KEY, up: bool) -> INPUT {
    let extended = matches!(
        vk,
        VK_LWIN
            | VK_RWIN
            | VK_SNAPSHOT
            | VK_INSERT
            | VK_DELETE
            | VK_HOME
            | VK_END
            | VK_PRIOR
            | VK_NEXT
            | VK_UP
            | VK_DOWN
            | VK_LEFT
            | VK_RIGHT
    );
    let mut flags = KEYBD_EVENT_FLAGS(0);
    if up {
        flags |= KEYEVENTF_KEYUP;
    }
    if extended {
        flags |= KEYEVENTF_EXTENDEDKEY;
    }
    // SAFETY: translates a number.
    let scan = unsafe { MapVirtualKeyW(vk.0 as u32, MAPVK_VK_TO_VSC) } as u16;
    let ki = KEYBDINPUT { wVk: vk, wScan: scan, dwFlags: flags, ..Default::default() };
    INPUT { r#type: INPUT_KEYBOARD, Anonymous: INPUT_0 { ki } }
}

fn send(inputs: &[INPUT]) -> bool {
    // SAFETY: complete keyboard inputs with their real size.
    unsafe { SendInput(inputs, size_of::<INPUT>() as i32) > 0 }
}

// ---- reading a shortcut ----

/// What [`Capture`] saw.
#[derive(Clone, Debug, PartialEq)]
pub enum Caught {
    /// Done: a key with the modifiers held, or modifiers alone.
    Keys(Chord),
    /// Esc alone.
    Canceled,
    /// A key without a name here.
    Unknown,
}

/// The rules for reading a shortcut, without Windows, so they can be tested.
#[derive(Default)]
struct Reader {
    mods: Vec<VIRTUAL_KEY>,
    /// Keys that went down while reading. Only their releases are ours: the release of the Enter that started the
    /// capture still reaches the window.
    down: Vec<VIRTUAL_KEY>,
    /// Held before the start: their repeats are not a choice.
    held: Vec<VIRTUAL_KEY>,
}

fn modifier(vk: VIRTUAL_KEY) -> Option<VIRTUAL_KEY> {
    match vk {
        VK_LWIN | VK_RWIN => Some(VK_LWIN),
        VK_LCONTROL | VK_RCONTROL | VK_CONTROL => Some(VK_CONTROL),
        VK_LMENU | VK_RMENU | VK_MENU => Some(VK_MENU),
        VK_LSHIFT | VK_RSHIFT | VK_SHIFT => Some(VK_SHIFT),
        _ => None,
    }
}

impl Reader {
    /// Returns whether the key is hidden from other programs, and a result.
    fn key(&mut self, vk: VIRTUAL_KEY, down: bool) -> (bool, Option<Caught>) {
        if let Some(i) = self.held.iter().position(|&k| k == vk) {
            if !down {
                self.held.remove(i);
            }
            return (down, None);
        }
        if !down {
            let Some(i) = self.down.iter().position(|&k| k == vk) else {
                return (false, None);
            };
            self.down.remove(i);
            let only_mods = modifier(vk).is_some() && !self.mods.is_empty();
            return (true, only_mods.then(|| Caught::Keys(self.chord(None))));
        }
        if !self.down.contains(&vk) {
            self.down.push(vk);
        }
        if let Some(m) = modifier(vk) {
            if !self.mods.contains(&m) {
                self.mods.push(m);
            }
            return (true, None);
        }
        let caught = match vk {
            VK_ESCAPE if self.mods.is_empty() => Caught::Canceled,
            _ if name(vk).is_some() => Caught::Keys(self.chord(Some(vk))),
            _ => Caught::Unknown,
        };
        (true, Some(caught))
    }

    fn chord(&self, main: Option<VIRTUAL_KEY>) -> Chord {
        let order = [VK_LWIN, VK_CONTROL, VK_MENU, VK_SHIFT];
        Chord(order.into_iter().filter(|k| self.mods.contains(k)).chain(main).collect())
    }
}

struct Running {
    hook: HHOOK,
    reader: Reader,
    finished: bool,
    tell: Box<dyn Fn(Caught)>,
}

thread_local! {
    static RUNNING: RefCell<Option<Running>> = const { RefCell::new(None) };
    /// Dropped while the hook was running: the hook removes itself at its end.
    static STOP: Cell<bool> = const { Cell::new(false) };
}

/// Reads the next shortcut from the keyboard and hides it from Windows, so Win or Alt+Tab can be chosen too. Stops
/// when dropped: drop it when the panel closes or the window loses the focus.
pub struct Capture(());

impl Capture {
    /// `tell` is called on this thread, during the key press; post a message from it.
    pub fn start(tell: impl Fn(Caught) + 'static) -> Option<Capture> {
        RUNNING.with(|r| r.take().map(|old| unhook(&old)));
        // SAFETY: the hook function lives as long as the program, and the hook is removed in drop.
        let hook = unsafe { SetWindowsHookExW(WH_KEYBOARD_LL, Some(hook), Some(instance()), 0) }.ok()?;
        // SAFETY: reads which keys are down.
        let held = (8..255).map(VIRTUAL_KEY).filter(|k| unsafe { GetAsyncKeyState(k.0 as i32) } < 0).collect();
        let reader = Reader { held, ..Default::default() };
        let running = Running { hook, reader, finished: false, tell: Box::new(tell) };
        RUNNING.with(|r| *r.borrow_mut() = Some(running));
        Some(Capture(()))
    }
}

impl Drop for Capture {
    fn drop(&mut self) {
        RUNNING.with(|r| match r.try_borrow_mut() {
            Ok(mut r) => _ = r.take().map(|old| unhook(&old)),
            Err(_) => STOP.set(true),
        });
    }
}

fn unhook(r: &Running) {
    // SAFETY: our own hook, removed once.
    unsafe { _ = UnhookWindowsHookEx(r.hook) };
}

extern "system" fn hook(code: i32, wp: WPARAM, lp: LPARAM) -> LRESULT {
    if code == HC_ACTION as i32 {
        // SAFETY: for HC_ACTION Windows passes this structure.
        let k = unsafe { &*(lp.0 as *const KBDLLHOOKSTRUCT) };
        let down = matches!(wp.0 as u32, WM_KEYDOWN | WM_SYSKEYDOWN);
        let hidden = RUNNING.with(|r| {
            let mut r = r.try_borrow_mut().ok()?;
            let r = r.as_mut()?;
            if k.flags.contains(LLKHF_INJECTED) {
                return None;
            }
            let (mut hide, mut caught) = r.reader.key(VIRTUAL_KEY(k.vkCode as u16), down);
            if r.finished {
                // Only the rest of the caught keys is hidden now.
                caught = None;
                hide = hide && !down;
            }
            if let Some(c) = caught {
                r.finished = c != Caught::Unknown;
                (r.tell)(c);
            }
            Some(hide)
        });
        if STOP.take() {
            RUNNING.with(|r| r.take().map(|old| unhook(&old)));
        }
        if hidden == Some(true) {
            return LRESULT(1);
        }
    }
    // SAFETY: passes the event on.
    unsafe { CallNextHookEx(None, code, wp, lp) }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn names_round_trip() {
        for (n, k) in NAMES {
            assert_eq!(parse(&n.to_uppercase()), Some(*k));
            assert_eq!(parse(&name(*k).unwrap()), Some(*k));
        }
        assert_eq!(parse("t"), Some(VIRTUAL_KEY(b'T' as u16)));
        assert_eq!(parse("F24"), Some(VK_F24));
        for bad in ["", "F0", "F25", "F1x", "Ctrl ", "é", "F99999999999"] {
            assert_eq!(parse(bad), None, "{bad}");
        }
    }

    #[test]
    fn chords() {
        let c = Chord::parse(" ctrl + Shift+t").unwrap();
        assert_eq!(c.to_string(), "Ctrl+Shift+T");
        assert_eq!(Chord::parse("Foo+A").unwrap_err(), "unknown key \"Foo\"");
        assert_eq!(Chord::parse("").unwrap_err(), "empty step");
        assert_eq!(Chord::parse("A+").unwrap_err(), "empty step");
        assert!(Chord::parse("A+B+C+D+E+F+G+H+I").is_err());
    }

    fn read(events: &[(VIRTUAL_KEY, bool)]) -> (Vec<bool>, Vec<Caught>) {
        let mut r = Reader::default();
        let (mut hidden, mut out) = (Vec::new(), Vec::new());
        for &(k, down) in events {
            let (h, c) = r.key(k, down);
            hidden.push(h);
            out.extend(c);
        }
        (hidden, out)
    }

    #[test]
    fn capture_orders_modifiers_and_keeps_foreign_releases() {
        let t = VIRTUAL_KEY(b'T' as u16);
        let (hidden, got) = read(&[(VK_RETURN, false), (VK_LSHIFT, true), (VK_RCONTROL, true), (t, true)]);
        assert_eq!(hidden, [false, true, true, true]);
        assert_eq!(got, [Caught::Keys(Chord::parse("Ctrl+Shift+T").unwrap())]);
        assert_eq!(read(&[(VK_LWIN, true), (VK_LWIN, false)]).1, [Caught::Keys(Chord::parse("Win").unwrap())]);
        assert_eq!(read(&[(VK_ESCAPE, true)]).1, [Caught::Canceled]);
        assert_eq!(read(&[(VK_LMENU, true), (VK_ESCAPE, true)]).1, [Caught::Keys(Chord::parse("Alt+Esc").unwrap())]);
        assert_eq!(read(&[(VK_SLEEP, true)]).1, [Caught::Unknown]);
        // Enter started it and is still down: its repeats don't count, its release goes through.
        let mut r = Reader { held: vec![VK_RETURN], ..Default::default() };
        assert_eq!(r.key(VK_RETURN, true), (true, None));
        assert_eq!(r.key(VK_RETURN, false), (false, None));
        assert!(r.key(VK_RETURN, true).1.is_some());
    }
}
