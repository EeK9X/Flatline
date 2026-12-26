//! When the app crashes it leaves `Data\crash.txt`: the version and the place in the code, nothing else. The text
//! of the error isn't written, because it could hold a path or something the user typed.

use std::path::PathBuf;

use crate::fsx;

pub const FILE: &str = "crash.txt";
pub(crate) const MARK: &str = "Place in the code: ";

pub fn install(title: String, data_dir: PathBuf) {
    std::panic::set_hook(Box::new(move |info| {
        if !data_dir.is_dir() {
            return;
        }
        let place = info.location().map_or("unknown place".into(), |l| format!("{}:{}", l.file(), l.line()));
        let text = format!("{title} stopped unexpectedly.\r\n{MARK}{place}\r\n");
        let file = data_dir.join(FILE);
        if fsx::is_own(&file, MARK) {
            _ = std::fs::write(file, text);
        }
    }));
}
