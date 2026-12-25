//! "Send feedback" in Settings > About: opens a new GitHub issue with the app, its version and the Windows version
//! filled in. Flatline sends nothing; the person reads the page and submits it on GitHub, or doesn't.

/// "10.0.26100.4652" gives "Windows 11 (10.0.26100.4652)": builds from 22000 on are Windows 11.
pub fn windows_name(version: &str) -> String {
    let parts: Vec<Option<u32>> = version.splitn(4, '.').take(3).map(|part| part.parse().ok()).collect();
    let name = match parts[..] {
        [Some(10), Some(_), Some(build)] if build >= 22000 => "Windows 11",
        [Some(10), Some(_), Some(_)] => "Windows 10",
        _ => "Windows",
    };
    format!("{name} ({version})")
}

/// Percent-encoding for a URL query value: letters, digits and -._~ stay, every other UTF-8 byte is %XX.
pub fn query_encode(text: &str) -> String {
    let mut out = String::new();
    for byte in text.bytes() {
        if byte.is_ascii_alphanumeric() || b"-._~".contains(&byte) {
            out.push(byte.into());
        } else {
            out.push_str(&format!("%{byte:02X}"));
        }
    }
    out
}

/// The new-issue page with two questions, the version and the Windows line. No title or labels: labels need write
/// access, or GitHub answers 404.
pub fn feedback_url(repo: &str, version: &str, windows: &str) -> String {
    let body = format!(
        "**What happened, or what would you like?**\n\n\n**Steps to see it (for a bug)**\n\n\n---\nFlatline {version}\n{windows}\n"
    );
    format!("https://github.com/{repo}/issues/new?body={}", query_encode(&body))
}
