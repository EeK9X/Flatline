//! Which files and folders Flatline trusts. It runs as administrator, so a folder, a settings file or a test switch
//! that another program can change must not decide what it runs or writes.

use crate::text::lower;

/// Lower case, backslashes, no slash at the end.
fn plain(path: &str) -> String {
    let path = lower(path).replace('/', "\\");
    path.trim_end_matches('\\').to_owned()
}

fn is_full(plain: &str) -> bool {
    let bytes = plain.as_bytes();
    plain.starts_with("\\\\") || (bytes.get(1) == Some(&b':') && matches!(bytes.get(2), None | Some(b'\\')))
}

/// Whether `path` is inside `folder` (not the folder itself). Both must be full Windows paths; case and the direction
/// of slashes don't matter. False for a path holding "..".
pub fn is_inside(folder: &str, path: &str) -> bool {
    let (outer, inner) = (plain(folder), plain(path));
    let usable = |p: &str| is_full(p) && !p.split('\\').any(|step| step == "..");
    usable(&outer)
        && usable(&inner)
        && inner.strip_prefix(&outer).is_some_and(|rest| rest.len() > 1 && rest.starts_with('\\'))
}

/// A full path on this PC: a drive letter first (C:\folder, or \\?\C:\folder). Anything else can lead to another
/// computer (\\server\share), and Windows signs in to that computer when the path is opened.
pub fn is_local(path: &str) -> bool {
    let plain = plain(path.trim());
    let rest = plain.strip_prefix("\\\\?\\").unwrap_or(&plain).as_bytes();
    rest.first().is_some_and(u8::is_ascii_lowercase)
        && rest.get(1) == Some(&b':')
        && matches!(rest.get(2), None | Some(b'\\'))
}

/// Two spellings of the same folder.
pub fn is_same(a: &str, b: &str) -> bool {
    plain(a) == plain(b)
}

/// The program a Task Scheduler task runs, from the task's XML: its <Command> without quotes. Empty when there is none.
pub fn task_command(xml: &str) -> String {
    let command = xml.split_once("<Command>").and_then(|(_, rest)| rest.split_once("</Command>"));
    let Some((command, _)) = command else { return String::new() };
    // "&amp;" last, so "&amp;lt;" stays the text "&lt;".
    let codes = [("&quot;", "\""), ("&apos;", "'"), ("&lt;", "<"), ("&gt;", ">"), ("&amp;", "&")];
    let text = codes.iter().fold(command.to_owned(), |text, (code, letter)| text.replace(code, letter));
    text.trim_matches([' ', '\t', '\r', '\n', '"']).to_owned()
}

/// Start with Windows points at the copy of Flatline that started last, so moving the folder keeps it working. Not when
/// it points at a copy in Program Files that still exists and this copy is somewhere less protected.
pub fn task_follows_this_copy(task_copy_protected: bool, task_copy_exists: bool, this_copy_protected: bool) -> bool {
    this_copy_protected || !task_copy_protected || !task_copy_exists
}
