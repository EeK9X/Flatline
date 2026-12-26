//! Start with Windows. Windows doesn't start an administrator program from the Run key, so this is a Task Scheduler
//! task at sign-in: elevated without a question, in the tray, and with no time limit.

use appkit::sys::exe_path;
use flatline_core::paths;
use std::path::{Path, PathBuf};
use windows::Win32::Foundation::{ERROR_FILE_NOT_FOUND, ERROR_PATH_NOT_FOUND};
use windows::Win32::System::Com::*;
use windows::Win32::System::TaskScheduler::*;
use windows::Win32::System::Variant::VARIANT;
use windows::Win32::UI::Shell::{FOLDERID_ProgramFiles, FOLDERID_ProgramFilesX86};
use windows::core::{BSTR, Error, Result};

const TASK: &str = "Flatline-Rust";

/// Runs `f` with the folder the task is in.
fn with_tasks<T>(f: impl FnOnce(&ITaskFolder) -> Result<T>) -> Result<T> {
    // SAFETY: COM is initialized for the time it is used here; every object is dropped before CoUninitialize.
    unsafe {
        let init = CoInitializeEx(None, COINIT_APARTMENTTHREADED);
        let done = (|| {
            let service: ITaskService = CoCreateInstance(&TaskScheduler, None, CLSCTX_INPROC_SERVER)?;
            let none = VARIANT::default();
            service.Connect(&none, &none, &none, &none)?;
            let folder = service.GetFolder(&BSTR::from("\\"))?;
            f(&folder)
        })();
        if init.is_ok() {
            CoUninitialize();
        }
        done
    }
}

/// Program Files: only an administrator can change what is in it.
pub fn is_protected(path: &Path) -> bool {
    // The real path, because a link in Program Files can lead out of it.
    let Ok(real) = path.canonicalize() else { return false };
    [&FOLDERID_ProgramFiles, &FOLDERID_ProgramFilesX86].into_iter().any(|id| {
        appkit::sys::known_folder(id)
            .and_then(|f| f.canonicalize().ok())
            .is_some_and(|f| paths::is_inside(&f.to_string_lossy(), &real.to_string_lossy()))
    })
}

/// Whether there is a task and this copy may change it: a copy in Program Files keeps its task when another starts.
pub fn is_on() -> bool {
    task_program().is_some()
}

/// The same, and the task follows when Flatline was moved.
pub fn check() -> bool {
    let program = task_program();
    if program.as_ref().is_some_and(|p| *p != exe_path()) {
        _ = turn_on();
    }
    program.is_some()
}

/// What the task starts, if it is this copy's.
fn task_program() -> Option<PathBuf> {
    // SAFETY: reads one task's text.
    let xml = with_tasks(|folder| unsafe { folder.GetTask(&BSTR::from(TASK))?.Xml() });
    let xml = xml.ok()?;
    let program = paths::task_command(&String::from_utf16_lossy(&xml));
    let program = PathBuf::from(program);
    paths::task_follows_this_copy(is_protected(&program), program.exists(), is_protected(&exe_path()))
        .then_some(program)
}

/// Makes the task, or brings its path up to date.
pub fn turn_on() -> Result<()> {
    let user = |name| std::env::var(name).unwrap_or_default();
    let xml = task_xml(&format!("{}\\{}", user("USERDOMAIN"), user("USERNAME")), &exe_path().to_string_lossy());
    with_tasks(|folder| {
        let (none, create) = (VARIANT::default(), TASK_CREATE_OR_UPDATE.0);
        // SAFETY: plain texts; Windows checks the XML.
        unsafe {
            let how = TASK_LOGON_INTERACTIVE_TOKEN;
            folder.RegisterTask(&BSTR::from(TASK), &BSTR::from(xml), create, &none, &none, how, &none)?;
        }
        Ok(())
    })
}

pub fn turn_off() -> Result<()> {
    // SAFETY: deletes the task of this name only.
    let gone = with_tasks(|folder| unsafe { folder.DeleteTask(&BSTR::from(TASK), 0) });
    let missing = |e: &Error| [ERROR_FILE_NOT_FOUND, ERROR_PATH_NOT_FOUND].iter().any(|c| e.code() == c.to_hresult());
    match gone {
        Err(e) if !missing(&e) => Err(e),
        _ => Ok(()),
    }
}

fn task_xml(account: &str, exe: &str) -> String {
    let safe = |text: &str| text.replace('&', "&amp;").replace('<', "&lt;").replace('>', "&gt;");
    let (account, exe) = (safe(account), safe(exe));
    format!(
        "<?xml version=\"1.0\" encoding=\"UTF-16\"?>\
<Task version=\"1.2\" xmlns=\"http://schemas.microsoft.com/windows/2004/02/mit/task\">\
<RegistrationInfo><Description>Starts Flatline (Rust preview) in the tray when you sign in.</Description></RegistrationInfo>\
<Triggers><LogonTrigger><Enabled>true</Enabled><UserId>{account}</UserId><Delay>PT5S</Delay></LogonTrigger></Triggers>\
<Principals><Principal id=\"Author\"><UserId>{account}</UserId><LogonType>InteractiveToken</LogonType>\
<RunLevel>HighestAvailable</RunLevel></Principal></Principals>\
<Settings><MultipleInstancesPolicy>IgnoreNew</MultipleInstancesPolicy>\
<DisallowStartIfOnBatteries>false</DisallowStartIfOnBatteries><StopIfGoingOnBatteries>false</StopIfGoingOnBatteries>\
<ExecutionTimeLimit>PT0S</ExecutionTimeLimit><Priority>5</Priority></Settings>\
<Actions Context=\"Author\"><Exec><Command>\"{exe}\"</Command><Arguments>/autostart</Arguments></Exec></Actions></Task>"
    )
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn the_task_names_this_program() {
        for exe in ["C:\\Games & more\\Flatline-Rust.exe", "D:\\a<b>\\Flatline-Rust.exe"] {
            assert_eq!(paths::task_command(&task_xml("PC\\R&D", exe)), exe);
        }
    }
}
