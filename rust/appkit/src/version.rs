//! Version numbers: `2.8.1`, `v2.8.1`, `2.8.1-rust.3`.

/// `2.8.1-rust.3` as (2, 8, 1, 3). A plain version has 0 as its last part, so `2.8.1-rust.1` is newer than
/// `2.8.1`: a preview is always built on top of the version it is named after.
pub fn parts(v: &str) -> [u32; 4] {
    let v = v.trim().trim_start_matches(['v', 'V']);
    let (main, extra) = v.split_once('-').unwrap_or((v, ""));
    let mut out = [0; 4];
    for (slot, part) in out.iter_mut().zip(main.split('.').take(3)) {
        *slot = number(part);
    }
    out[3] = number(extra.rsplit('.').next().unwrap_or(""));
    out
}

fn number(s: &str) -> u32 {
    let digits = &s[..s.bytes().take_while(u8::is_ascii_digit).count()];
    if digits.is_empty() { 0 } else { digits.parse().unwrap_or(u32::MAX) }
}

pub fn is_newer(candidate: &str, than: &str) -> bool {
    parts(candidate) > parts(than)
}

/// A version is only trusted when it looks like one: digits first, at most 40 plain characters.
pub fn is_valid(v: &str) -> bool {
    let v = v.trim_start_matches(['v', 'V']);
    v.len() <= 40
        && v.starts_with(|c: char| c.is_ascii_digit())
        && v.bytes().all(|b| b.is_ascii_alphanumeric() || b == b'.' || b == b'-')
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn numeric_order() {
        assert!(is_newer("2.10.0", "2.9.9"));
        assert!(is_newer("v2.8.2", "2.8.1"));
        assert!(!is_newer("2.8.1", "2.8.1"));
        assert!(!is_newer("2.8", "2.8.0"));
        assert!(is_newer("2.8.1-rust.10", "2.8.1-rust.9"));
        assert!(is_newer("2.8.2-rust.1", "2.8.1-rust.9"));
        assert!(is_newer("2.8.1-rust.1", "2.8.1"));
    }

    #[test]
    fn odd_text() {
        assert_eq!(parts(""), [0; 4]);
        assert_eq!(parts("x.y"), [0; 4]);
        assert_eq!(parts("99999999999.1"), [u32::MAX, 1, 0, 0]);
        assert!(is_valid("2.8.1-rust.1") && is_valid("v1.0"));
        assert!(!is_valid("") && !is_valid("latest") && !is_valid("1.0/../x") && !is_valid("1 0"));
    }
}
