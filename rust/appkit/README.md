# appkit

Shared parts of EeK9X's Windows apps, in Rust: window and tray, theme, text size, controls, dialogs, settings, first run, uninstall, shortcuts, updates, JSON, zip. Its only dependency is Microsoft's `windows` package, pinned.

The master is `rust/appkit` in EeK9X/dev-rules. Every app has a copy: `sh kit.sh copy <app>/rust` makes it, `sh rust/appkit/kit.sh check` in the app's checks fails when someone edited the copy. Need a change? Ask for it in the master, so every app gets it.

## The smallest app

`examples/smallest.rs` is a whole app in 80 lines: `cargo run --example smallest`. In short:

```rust
static INFO: AppInfo = AppInfo { name: "Smallest", id: "Smallest", version: "1.0.0", /* files, updates */ };

impl App for Smallest {
    fn frame(&mut self, ui: &mut Ui) {
        if ui.button(1, rect(24.0, 56.0, 160.0, 32.0), "Count", Kind::Primary) {
            self.clicks += 1;
        }
        ui.tip("Counts your clicks.");
    }
    fn event(&mut self, host: &'static Host, event: Event) {
        if let Event::Close = event { host.exit() }
    }
}

fn main() {
    let Some(started) = portable::start(&INFO, hooks) else { return };
    window::run(&INFO, options, |host| { host.show(); Smallest { s: started, clicks: 0 } });
}
```

`rust/app` on the `rust` branch of Clicky is a full app built this way.

## How it works

- **One function draws and answers.** `frame` lays out the page. It runs to paint, and once more when a control is used; then that control returns true (or its new value). Don't keep positions or hover state yourself, and change things only when a control answered.
- **Ids** are numbers you choose, one per control and the same every time. A control with parts (tabs, sliders, lists) uses `id`, `id + 1`, ... Tests press controls by id.
- **Sizes** are layout units: 1 unit is 1 pixel at 100%. Windows scaling and the text size are applied for you.
- **The window** changes after your call returns: `host.show()`, `hide()`, `exit()`, `repaint()`.
- **Other threads** never touch the app. Put the result in a shared place and call `sender.send(what, value)`; it arrives as `Event::Posted`.
- **Closing, tray, sleep and wake, a second start, theme changes, a changed settings file** come as `Event`s.

| Module | For |
|---|---|
| `portable` | command line, one running copy, first-run questions, start with Windows, uninstall |
| `settings` | reads and saves the settings file without ever losing a good one; changes one line of an INI text |
| `window`, `ui` | window, tray icon, menu, timers; all controls |
| `dialog` | questions and messages; never `MessageBox` |
| `theme`, `canvas` | colors, text sizes, drawing |
| `keys` | names of keys, pressing them, reading a shortcut |
| `update`, `net` | the updates row, the daily check, download, checksum, swap with undo |
| `json`, `zip`, `fsx`, `version`, `sys` | careful readers for outside data, file and Windows helpers |

## Rules it keeps, each with tests

1. Deletes only the app's own files, by exact name, in the app's own folder. Never follows links.
2. Saves settings to a new file first, then swaps. A file it can't read is kept under another name.
3. Nothing from the disk or the internet can crash it or fill the memory.
4. Zip files with paths that leave the folder, or that unpack too large, are refused.
5. An update is installed only when its checksum, its whole zip and the version in the new exe are right. When swapping the files fails halfway, the old version is put back.

## Your app needs

- The files in `template/` as its `rust` folder: workspace, compiler version, build settings, and `app/` with a `build.rs` that adds icon, version and manifest. Rename `my-app`, put your sources in `app/src/`, and commit `Cargo.lock`.
- `hooks.valid`: true only for a text that is surely this app's settings. A folder with another program's `settings.ini` is then left alone.
- `data_files` in `AppInfo`: every file the app writes in `Data`, or uninstall leaves it there. In a folder where people may put files of their own, name yours by how they start: `backups\MyApp-*.zip`, not `backups\*.zip`, which would delete theirs too.
- `home` from `portable::start`, kept until the app ends: it holds the lock against a second start.
- When `Updater::changed` answers true: wait until a running job is done, then call `restart`. It ends the app at once.
- `sh appkit/kit.sh build` for every release build.
- `Event::Exit`: undo what must not stay after the app ends. It also comes after an uninstall, so writing a file there must not make `Data` again.

## Tests

`cargo test` (from Linux: `CARGO_TARGET_X86_64_PC_WINDOWS_GNU_RUNNER=wine cargo test`) and `cargo clippy --all-targets -- -D warnings`. A test program can press any control of a running app with `WM_TEST_PRESS` (wParam: id) and ask with `WM_TEST_QUERY` for clipped texts, controls outside the window, duplicate ids, theme, text size and more; see `window::query`.
