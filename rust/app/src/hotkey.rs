//! Shortcuts as people write them ("Ctrl+Alt+D") and as Windows wants them.

use windows::Win32::Foundation::HWND;
use windows::Win32::UI::Input::KeyboardAndMouse::*;

/// Modifiers and key; None when the text is no shortcut.
pub fn parse(text: &str) -> Option<(HOT_KEY_MODIFIERS, u32)> {
    let (mut mods, mut key) = (MOD_NOREPEAT, None);
    for part in text.split('+') {
        let part = part.trim().to_ascii_lowercase();
        match part.as_str() {
            "ctrl" | "control" => mods |= MOD_CONTROL,
            "alt" => mods |= MOD_ALT,
            "shift" => mods |= MOD_SHIFT,
            "win" | "windows" => mods |= MOD_WIN,
            "plus" => key = Some(VK_OEM_PLUS.0),
            "minus" => key = Some(VK_OEM_MINUS.0),
            _ => {
                let number = part.strip_prefix('f').filter(|n| n.len() < 3).and_then(|n| n.parse::<u16>().ok());
                key = Some(match (part.as_bytes(), number) {
                    (&[c], _) if c.is_ascii_alphanumeric() => c.to_ascii_uppercase().into(),
                    (_, Some(n @ 1..=24)) => VK_F1.0 + n - 1,
                    _ => return None,
                });
            }
        }
    }
    Some((mods, key?.into()))
}

/// Whether no other program holds this shortcut: takes it for a moment.
pub fn is_free(window: HWND, text: &str) -> bool {
    const TRY: i32 = 0x0F1A;
    let Some((mods, key)) = parse(text) else { return false };
    // SAFETY: a hotkey of our own window, given back at once.
    unsafe { RegisterHotKey(Some(window), TRY, mods, key).is_ok() && UnregisterHotKey(Some(window), TRY).is_ok() }
}

/// What a key press in a shortcut field means.
#[derive(Debug, PartialEq)]
pub enum Pressed {
    /// A modifier alone, or a key that can't be used: wait for another.
    Wait,
    /// Would take a key away from every game, or belongs to Windows.
    Refused,
    Keys(String),
}

pub fn pressed(vk: u16, ctrl: bool, alt: bool, shift: bool, win: bool) -> Pressed {
    let key = VIRTUAL_KEY(vk);
    let name = match key {
        VK_OEM_PLUS => "Plus".into(),
        VK_OEM_MINUS => "Minus".into(),
        _ if (VK_F1.0..=VK_F24.0).contains(&vk) => format!("F{}", vk - VK_F1.0 + 1),
        _ => match u8::try_from(vk) {
            Ok(c @ (b'A'..=b'Z' | b'0'..=b'9')) => char::from(c).to_string(),
            _ => return Pressed::Wait,
        },
    };
    let free_alone = (VK_F13.0..=VK_F24.0).contains(&vk);
    // Windows' debugger holds F12.
    if win || key == VK_F12 || !(ctrl || alt || free_alone) {
        return Pressed::Refused;
    }
    let mods = [(ctrl, "Ctrl+"), (alt, "Alt+"), (shift, "Shift+")];
    Pressed::Keys(mods.iter().filter(|m| m.0).map(|m| m.1).chain([name.as_str()]).collect())
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn reads_what_it_writes() {
        for vk in 0..=255 {
            for mods in 0..16 {
                let on = |bit: u16| mods & bit != 0;
                if let Pressed::Keys(text) = pressed(vk, on(1), on(2), on(4), on(8)) {
                    let (m, key) = parse(&text).unwrap();
                    assert_eq!(key, u32::from(vk), "{text}");
                    assert_eq!(m.contains(MOD_CONTROL), on(1), "{text}");
                    assert_eq!(m.contains(MOD_ALT), on(2), "{text}");
                    assert_eq!(m.contains(MOD_SHIFT), on(4), "{text}");
                }
            }
        }
    }

    #[test]
    fn defaults_and_nonsense() {
        assert_eq!(parse("Alt+F"), Some((MOD_NOREPEAT | MOD_ALT, b'F'.into())));
        assert_eq!(parse("ctrl + alt + 0").map(|k| k.1), Some(b'0'.into()));
        assert_eq!(parse("Alt+Plus").map(|k| k.1), Some(VK_OEM_PLUS.0.into()));
        for bad in ["", "Alt", "Alt+", "Alt+F25", "Alt+F0", "Alt+F1x", "Alt+F111", "Alt+F001", "Alt+é", "Alt+Home", "+"]
        {
            assert_eq!(parse(bad), None, "{bad}");
        }
        assert_eq!(pressed(b'F'.into(), false, false, true, false), Pressed::Refused);
        assert_eq!(pressed(VK_F12.0, true, true, false, false), Pressed::Refused);
        assert_eq!(pressed(VK_F13.0, false, false, false, false), Pressed::Keys("F13".into()));
        assert_eq!(pressed(VK_MENU.0, false, true, false, false), Pressed::Wait);
    }
}
