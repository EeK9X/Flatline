//! Shared parts of EeK9X's Windows apps. See `README.md` for the smallest app that uses it.
//!
//! Pure logic (no Windows calls): [`json`], [`zip`], [`version`], [`geom`], parts of [`settings`] and [`update`].
//! Everything else is a thin, safe layer over Win32: [`window`] runs the message loop and calls the app's
//! [`window::App::frame`], which lays out and draws the page with [`ui::Ui`].

pub mod canvas;
pub mod crash;
pub mod dialog;
pub mod fsx;
pub mod geom;
pub mod json;
pub mod keys;
pub mod net;
pub mod portable;
pub mod settings;
pub mod sys;
pub mod theme;
pub mod ui;
pub mod update;
pub mod version;
pub mod window;
pub mod zip;

pub use windows;

/// What is different between two apps. One `static` per app; every name the app uses outside its folder comes
/// from here, so nothing can clash with another app.
pub struct AppInfo {
    /// Shown to people: title bar, dialogs, About.
    pub name: &'static str,
    /// Safe for file names: the exe is `<id>.exe`, and the window classes, mutex, startup entry and settings-copy
    /// folder are made from it.
    pub id: &'static str,
    pub version: &'static str,
    /// The app's settings file inside `Data`.
    pub settings_file: &'static str,
    /// Other files the app itself writes in `Data` (relative names). Uninstall deletes exactly these.
    /// `folder\*.ext` stands for all files of that kind in a folder of the app, `folder\MyApp-*.ext` for those whose
    /// name starts like that. Use a start when people may put files of their own there. A `+` in front ("+Apps\*.txt") marks
    /// files that belong to the settings: they go into the settings copy and come back with it.
    /// `|safety copies` at the end is what people call them; the uninstall question then names them.
    pub data_files: &'static [&'static str],
    /// Files of the zip next to the exe, and a text each holds. Updates replace and uninstall deletes them only when it
    /// is there. An empty text is for programs with a name nobody else uses (`myapp_layer.dll`): the name is enough.
    pub shipped: &'static [(&'static str, &'static str)],
    /// Names of apps whose saved settings may be imported (`<name> Settings` folders). Only ever read.
    pub import_from: &'static [&'static str],
    /// Public repo and branch that hold `latest.json` and the zip.
    pub update_repo: &'static str,
    pub update_branch: &'static str,
}

impl AppInfo {
    pub fn title(&self) -> String {
        format!("{} {}", self.name, self.version)
    }
    pub fn exe(&self) -> String {
        format!("{}.exe", self.id)
    }
    /// Class of the hidden window that owns the tray icon and gets commands.
    pub fn tray_class(&self) -> String {
        format!("{}.Tray", self.id)
    }
    pub fn main_class(&self) -> String {
        format!("{}.Main", self.id)
    }
    pub fn mutex(&self) -> String {
        format!("Local\\{}.SingleInstance", self.id)
    }
    /// Name of the folder that holds a settings copy outside the app folder.
    pub fn copy_folder(&self) -> String {
        format!("{} Settings", self.id)
    }
}
