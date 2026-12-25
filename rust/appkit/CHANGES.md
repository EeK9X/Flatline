# Changes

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
