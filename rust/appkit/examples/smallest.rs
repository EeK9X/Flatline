//! The smallest app: a window, one button, a theme, settings, first run and uninstall.
#![windows_subsystem = "windows"]

use appkit::canvas::Font;
use appkit::geom::rect;
use appkit::portable::{self, Hooks, Started};
use appkit::settings::{set_line, split_line};
use appkit::theme::{self, Mode};
use appkit::ui::{Kind, Ui};
use appkit::window::{self, App, Event, Host, Options};
use appkit::{AppInfo, dialog};

static INFO: AppInfo = AppInfo {
    name: "Smallest",
    id: "Smallest",
    version: "1.0.0",
    settings_file: "settings.ini",
    data_files: &[],
    shipped: &[],
    import_from: &[],
    update_repo: "",
    update_branch: "",
};

struct Smallest {
    s: Started,
    clicks: u32,
}

/// Theme and text size from the settings text.
fn look(text: &str) -> (Mode, u32) {
    let get = |name: &str| text.lines().filter_map(split_line).rfind(|(k, _)| *k == name).map(|(_, v)| v);
    let size = get("TextSize").and_then(|v| theme::text_stop(v.parse().ok()?));
    (get("Theme").and_then(Mode::parse).unwrap_or_default(), size.unwrap_or(100))
}

impl App for Smallest {
    fn frame(&mut self, ui: &mut Ui) {
        let p = ui.colors();
        ui.text("Hello", rect(24.0, 16.0, 200.0, 28.0), Font::Title, p.text, Default::default());
        if ui.button(1, rect(24.0, 56.0, 160.0, 32.0), "Count", Kind::Primary) {
            self.clicks += 1;
            if self.clicks == 3 {
                dialog::info(ui.host().main_window(), INFO.name, "Three clicks", "That's all this app does.");
            }
        }
        ui.tip("Counts your clicks.");
        let text = format!("{} clicks", self.clicks);
        ui.text(&text, rect(200.0, 56.0, 100.0, 32.0), Font::Body, p.text2, Default::default());
        if let Some(mode) = ui.theme_choice(10, rect(24.0, 108.0, 300.0, 32.0)) {
            let text = self.s.settings.clone().unwrap_or_default();
            let text = set_line(&text, |k| k == "Theme", "Theme", mode.name());
            if self.s.store.save(&text).is_ok() {
                self.s.settings = Some(text);
                ui.apply_look(mode, theme::text_size());
            }
        }
        if ui.button(2, rect(24.0, 160.0, 130.0, 32.0), "Uninstall...", Kind::Normal) {
            let owner = ui.host().main_window();
            if self.s.home.uninstall(owner) {
                ui.host().exit();
            }
        }
    }

    fn event(&mut self, host: &'static Host, event: Event) {
        match event {
            Event::Close | Event::Escape | Event::Command(portable::CMD_EXIT) => host.exit(),
            Event::SecondStart => host.show(),
            _ => {}
        }
    }
}

fn main() {
    let hooks = Hooks { valid: |_| true, look, revert: |_| Ok(()) };
    let Some(s) = portable::start(&INFO, hooks) else {
        return;
    };
    let options = Options { design: (400.0, 216.0), ..Options::default() };
    window::run(&INFO, options, |host| {
        host.show();
        Smallest { s, clicks: 0 }
    });
}
