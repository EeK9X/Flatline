# Changes

## 0.4.10

Take this one before you publish: several of the points below can lose settings or files in rare cases. Look at this in your app:

- `Hooks::revert` isn't called when `Data` belongs to another program (uninstall started in a folder where the app never ran). If your hook deletes files in `Data`, nothing else is needed.
- A start with a damaged settings file, or with one that is gone while a copy is noted, shows a question now, also without a copy. A test that starts the app that way has to answer it, or start with `/autostart`.

- A preview doesn't start on a `Data` folder with settings but without "about this folder.txt": it is the normal version's. Tests that write a settings file before the first start have to write that file too: `Settings and data of <id>. Uninstall in the app removes them.`

Settings and their copy:

- The copy is never replaced by settings that didn't come from it. When it holds others than the ones last seen here, for example because its drive was away while the app started with defaults, they stay as "settings (previous)". A copy this version can't read stays as "settings (unreadable)". When the new file can't be written, the old one is put back.
- Settings that changed outside the app a moment before it saves are kept the same way.
- Files marked `+` that the copy missed are brought up to date at the next start. `extra_changed` copies the file whatever its time says. One file that can't be copied no longer stops the others.
- "Use the saved copy" brings back the `+` files too. Files that were kept as "(previous)" in the copy are not restored.
- `+` files in OneDrive folders are copied. They were taken for links.
- Picking the "<id> Settings" folder itself no longer makes a second one inside it.
- Changing the place of the copy while the settings file can't be read leaves the old copy as it is.

First start:

- After a first start by Windows, or one that ended while a question was open, the questions come at the next start. After Cancel in the folder picker, or a folder without settings, the question comes back.
- The newest saved settings come first, and the question says how old they are.
- When settings are lost, the app says so, and offers to try again when another program holds the file or the drive of the copy is missing.
- A damaged "about this folder.txt" is written again. A preview (a version with "-rust.") unzipped next to the normal version doesn't take over its `Data`, whatever `import_from` says.
- The app's own `Data` is accepted in more states: without "about this folder.txt" and with missing or empty settings, as long as nothing of someone else is in it. A folder with only Explorer's `desktop.ini` counts as empty.
- The file every start writes to see whether the folder is writable has the app's name in it: "<id> write test.tmp".
- The entry for Start with Windows stays when it leads to a drive that isn't connected now.

Updates:

- A new version that closes within a second of its start is undone, and the app says so.
- An update whose exe disappeared before the restart (Cancel in the zip question, a virus scanner) is refused. The old version restarted and called itself updated.
- Undoing an update deletes the files that were new in it.
- An answer that comes late no longer replaces the state of a newer check or download.
- When a network blocks one of GitHub's two addresses, the other one is tried.
- Turning the daily check on or off no longer clears the other notes in `update.ini` when that can't be read.

Uninstall:

- Without a settings file but with `+` files, the question about keeping them comes too.

Window and controls:

- In a panel, letting go of a slider or of a `drag` area reaches the app (`Input::Drop`, `Drag::End`), and keys pressed quickly one after the other all arrive.
- Space and Enter leave a slider where it is. It jumped to where the mouse pointer happened to be.
- A long drop-down list opens with the chosen line on the screen, and the wheel scrolls it to its end. The click that opens it no longer picks another line under the pointer.
- When Windows is too busy at sign-in to take the tray icon, it is tried again every 2 seconds.
- A dialog without an owner has the right size on a screen with another scale, and one over another dialog no longer switches the window behind on.
- `Host::focus` scrolls to the control at once. When only a part of the window was drawn again and the page scrolled, the rest follows.
- Copying text waits a moment for a program that holds the clipboard.

## 0.4.9

Nothing to do in the app code.

- When another program shares the `Data` folder, its `update.ini`, `backup.txt`, `startup.txt`, `crash.txt` and `update` folder are neither changed nor deleted. Uninstall deleted them, saving our own replaced them, and every start emptied the folder. The app tells its own files by their text, and its work folder in `Data` is now "<id> update": change that name in your tests if they look for it.
- "Install from .zip file..." fits at 70% text size with Segoe UI.

## 0.4.8

Look at this in your app: a button that calls `Home::ask_copy` calls `Home::change_copy(owner, &mut store)` now. With `ask_copy` alone the open store went on updating the old place, unless the app called `store.set_copy` itself.

- A `+` file of only zeros, which a power cut can leave, counts as empty: it never replaces a good one in the settings copy, and a good one replaces it there.

## 0.4.7

Only a test: `draws_and_measures` failed where the installed fonts are larger.

## 0.4.6

Look at this in your app: load your own DLLs by their full path. By name alone they are no longer found.

- DLLs come from Windows' System folder only, never from the app's folder, where a file with the name of one of Windows' DLLs could have been put. `portable::start` sees to the ones loaded while the app runs, `kit.sh build` to the ones in the import list of every 64-bit exe it builds (Windows 10 1607 and later). Programs that don't call `portable::start` can call `sys::only_windows_dlls` first thing.
- A long path or address in wrapped text breaks at a letter when it is wider than a line, in dialogs and pages. It ran out of the dialog.
- `Store::trouble` is also true when the last `changed` found the file in use and it is free again since. A change could be missed at that moment.
- An update download that the server cuts off says that the connection was lost, not that the file is damaged.

## 0.4.5

Nothing to do in the apps.

- `theme::set_palettes(Some(&PAIR))` changes the colors at any time, `None` brings the standard ones back; call `Host::apply_look` afterwards. `use_palettes` works as before.
- An open text box takes the new colors at once when the look changes.
- `kit.sh build` finds the exe when `CARGO_TARGET_DIR` is set.

## 0.4.4

Nothing to do in the apps.

- A new settings copy in a folder that already holds such files (`+` in `data_files`) keeps the ones that differ as "name (previous)". They were replaced without a word.
- "Uninstall and keep": what `revert` changes in the settings and the `+` files is in the kept copy too.
- "Delete everything" also deletes the app's "(previous)" and "(unreadable)" files in the settings copy, and says when other files are left there.
- `--uninstall` waits about two minutes for a running copy that is still finishing its work, and offers to try again.
- After a look at another window the text box that had the keyboard has it again.
- `tests/window.rs` ends with a message when there is no desktop.

## 0.4.3

Look at these two in your app:

- `data_files` takes the start of a name: `+backups\MyApp-*.zip`. With `backups\*.zip` uninstall also deletes zips people put there themselves, here and in the settings copy.
- `Store::set_copy` now fails when the copy can't be written there, and then keeps the old one. Show the error if you call it yourself.

Fixed, nothing to do:

- "No copy (default)" turns off a copy that was on. Esc changes nothing.
- The settings copy can't be put inside the app's own folder, where it would go with the app.
- Controls that are off show their tip. `segmented` and `pill` look gray when they are off.
- The update button at the top also shows while the update downloads and after that failed.
- With the keyboard in a text box, F keys, Alt+Enter and, with one line, Page Up and Page Down reach the app.
- A letter typed right after the app gave a text box the keyboard is no longer replaced by the next one.
- After a menu the keyboard goes back to the window.
- Timers no longer pile up while a dialog is open.
- A folder on a disk that was unplugged can't keep the app busy forever.
- The lock against a second start is part of `Home`, so taking `Started` apart doesn't drop it.
- `kit.sh build` leaves the build time out: the same code gives the same file.

## 0.4.2

**Build with it before you publish anything.** Rust 1.101.0 with MinGW's linker makes exes and DLLs that crash when Windows loads them at another address, which it normally does; Wine doesn't show it.

- In your app: `channel = "1.100.1"` in rust-toolchain.toml, no `trim-paths` in Cargo.toml, delete `target` once.
- `kit.sh build` is the release build now: it takes the build paths out, then runs `check-exe.py` on every exe and DLL. Use it for the exe you test and the one you publish.
- `check-exe.py --move` writes an exe as Windows loads it, for your tests under Wine.

The rest needs no change, but look at your window once more at the largest text size:

- A window that was hidden opens at its default size again, in the middle of the screen the pointer is on, also after it was dragged or maximized. Full screen stays.
- `Options.min_h` is a promise now: a page that isn't fluid is drawn smaller when the window is too low for it, also at the default size on a small screen. `ui.w` is then more than the design width, so lay out by `ui.w`. With the default of 240 you won't notice.
- Ctrl+Tab and Ctrl+Shift+Tab switch the page's `tabs` from anywhere; Left and Right do on a tab.
- Up and Down scroll the page until the keyboard has moved the focus to a control.
- The watch on the settings folder starts again when Windows drops it.
- `kit.sh copy` run on the folder it is in deleted that folder; now it refuses.
- `kit.sh copy` says when the app's .gitignore leaves files of this crate out (a line `build/` does that, and then a fresh clone doesn't build).
- `tests/window.rs` runs a small app in a real window: add `--tests` to your `cargo test` line to have it run.

## 0.4.1

From an independent review of the file handling; all fixes, nothing breaks:

- `--uninstall` in a folder whose Data belongs to another program leaves that Data folder alone.
- Data next to an exe named in `import_from` belongs to that app.
- Uninstall without a settings file here keeps the settings copy and says where it is. A damaged settings file never takes the place of a good copy.
- Uninstall stops when the running copy can't be closed, for example because it shows a question.
- A settings file that was locked while the app started is not replaced by defaults: it is kept as "settings (previous)". Loading waits up to a second for it.
- Uninstall and keep: files that belong to the settings and differ from those in the copy are both kept; read-only ones no longer stop it.
- Files another program holds for a moment are tried again (sharing violations too).
- An update keeps the name of a renamed exe.
- New: `sys::front_is_elevated`, for apps that send keys.

## 0.4.0

- Fixed: a text box that `set_focus` or `Host::focus` asked for before it was drawn for the first time now gets the keyboard.
- Fixed: `Store::save` looks at the file once more, so a file that became too large, locked or something else in the meantime is never written over. New: `Store::trouble`, true while the file is there but can't be used; tell the user when it lasts.
- Start with Windows: the choice made in Windows Settings or Task Manager is only read, never changed. The switch then offers to open the right page of Windows Settings.
- Uninstall hides the app's window as soon as the choice is made.
- `THIRD-PARTY.txt`: the license texts for Microsoft's packages, Rust and MinGW-w64. Put it in your zip and add `("THIRD-PARTY.txt", "Third-party software in this app")` to `shipped`.
- `Chord::release` tells whether Windows took the keys (it doesn't while the lock screen shows).

## 0.3.0

- Fixed: "Uninstall and keep my settings" went on when a "+" file couldn't be copied (unreadable, or over 4 MB). Now nothing is removed then, and files of any size are copied.
- `data_files` entries can end with a name for people ("+backups\*.zip|safety copies"); the uninstall question then names them.
- `Started::restored`: the folder the settings came from in the first run.
- Up and Down in a text box with one line go to `App::input` and then move the focus.
- A test press (`WM_TEST_PRESS`) also takes the keyboard focus, like a click.

## 0.2.0

New, nothing breaks:

- `update`: `Updater::new(host, &home)` in your app, `update::row` on the options page (`UPDATE_ROW_H` high), `update::pill` at the top, `updater.check_and_notify()` for the tray menu, and this in `event`:
  `Event::Posted(update::CHANGED, _) => if self.up.changed(host) { self.up.restart(host) }`. Checks once a day at the start when the switch is on. Reads `latest.json` (`version`, `notes`, `zip`, `sha256`) from `update_repo` / `update_branch`. Handled by uninstall.
- `net::get`: a file over HTTPS, for a worker thread.
- `Ui::drag`, `Ui::pointer_at`, `Ui::track` (an area that repaints under the moving pointer), `Ui::show_focus`, `focus`, `hover`, `active`, `at`, and `Ui::ring` is public.
- `App::input` sees keys, typing, wheel and right click before the controls; `App::query` for your own test numbers; `Event::Activated`.
- `Host::focus`, `full_screen`, `repaint_part`, `menu_at`, `is_active`; `Options::largest`.
- `Picture` with `Gdi::picture`: a bitmap drawn fast, pixel for pixel. `Gdi::flush` and `Gdi::raw` for your own GDI or GDI+ calls.
- `sys::pick_files`.
- `data_files`: `folder\*.*` for all files, folders two deep, and a `+` in front ("+Apps\*.txt", "+games.txt") for files that go along with the settings copy: `Home::extra_changed` after writing one, `Home::delete_extra` to remove one.
- `shipped` entries with an empty text: programs next to the exe (DLLs, helper exes) with a name of your own. Updates swap them even while a game uses one; uninstall deletes them, later if in use.
- `build/resources.rs`: `add_admin_resources` for an app that must run as administrator.

## 0.1.0

First version.
