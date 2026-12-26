# Flatline: what the Windows app does

A checklist for the Rust rebuild, taken from the C++ code of the **Stable** edition. Each row is one behavior.

- `Status`: `done`, with what is different on purpose, or `left out` (on purpose). Read against the Rust code on 2026-12-26, version 2.06 included; the tests cover part of it. What real NVIDIA, AMD and Intel cards, games and HDR displays do with it is not tested yet.
- `main.cpp` is `src/app/main.cpp`. Other files are in `src/app` unless a folder is given (`core/` is `src/core`).
- Line numbers are from the code this list was made from; the function name is the better anchor once lines move.
- "DIP" is a pixel at 100% scaling. "Admin" is Windows administrator rights.
- `docs/golden-paths.md` lists what the tests must prove; this file lists every behavior.

## 1. Start and exit

### Command line

A switch counts wherever it stands in the command line. Test switches are in section 11.

| Id | What it does | Where in the old code | Status |
| --- | --- | --- | --- |
| RUN-01 | `--startup`: starts with the window hidden (tray icon only) and without the "Move to Program Files" offer. The Start with Windows task uses it. | wWinMain main.cpp:17640 | done |
| RUN-02 | `--restart` (after restoring settings and after the move to Program Files) and `--after-driver-restart`: wait up to 10 s for the earlier Flatline to close, then start as usual. | main.cpp:17549 | done: with the shared base, `/restart` |
| RUN-03 | `/updated` (after an update): the same wait, then the `Updated to Flatline <version>` notice when an update really was installed. | main.cpp:17550, main.cpp:17572, main.cpp:17646 | done |
| RUN-04 | `--start-with-windows` (after the move to Program Files): turns Start with Windows on. | main.cpp:17637 | left out: no move to Program Files |
| RUN-05 | `--uninstall`, with `--from-setup`, `--silent` or `--relaunch`: runs the uninstall and nothing else (section 10). | main.cpp:17536 | done: `--uninstall`, asks in a window |

### Start

| Id | What it does | Where in the old code | Status |
| --- | --- | --- | --- |
| RUN-06 | Needs admin rights: the manifest asks for them at each start (frame timing traces and driver settings). | spikebuster.manifest | done |
| RUN-07 | Manifest: per-monitor DPI v2 (also set in code), long paths, Windows 10 and 11. | spikebuster.manifest, main.cpp:17531 | done |
| RUN-08 | Flatline.exe and both FlatlinePacer DLLs name their maker and version in the file details, and hold no build paths. | spikebuster.rc, pacer.rc | done |
| RUN-09 | Loads system DLLs from System32 only; that is the first thing it does. Needs no Visual C++ runtime. | main.cpp:17528, CMakeLists.txt | done |
| RUN-10 | Mutex `FlatlineAppMutex` marks a running Flatline, for setup, uninstall and restarts. A second copy still starts; it never touches the values shared by the whole AMD card. | main.cpp:17559, g_firstCopy | done: a second start shows the open window instead |
| RUN-11 | Order: end a leftover game start watch, dark mode, portable storage question, SpikeBuster data, settings, theme, kept driver backup, update clean-up, game rules, G-SYNC values, the live limiter question, windows, shortcuts, foreground hook, startup task, show the window. | main.cpp:17560 to main.cpp:17641 | done: without the steps for old versions |
| RUN-12 | The first-start questions (section 6) come before the window: where to keep settings (portable copy), and the single-player note when the live limiter is the default method. | ChoosePortableStorage main.cpp:17564, ConfirmLiveLimiter main.cpp:17578 | done |
| RUN-13 | Creating the window starts the driver worker, tray icon, sensors and monitoring. The driver backup path is set before the pages are built. | SettingsProc WM_CREATE main.cpp:17185 | done |
| RUN-14 | The overlay window exists before the main window: 1 x 1, layered, click-through, topmost, never active, not in the task switcher. | main.cpp:17604 | done |
| RUN-15 | Ends with exit code 1 when a window can't be made. | main.cpp:17624 | done |
| RUN-16 | Start with Windows: the state is the scheduled task itself; its path is refreshed at every start. | main.cpp:17636 | done |
| RUN-17 | Started by hand: the startup place offer follows once the window shows. | kStartupPlaceMessage main.cpp:17647 | left out: no move to Program Files |
| RUN-18 | The once-a-day update check is planned last. | ScheduleAutoUpdateCheck main.cpp:17649 | done |
| RUN-19 | Stable build with leftovers of the Experimental build (blocked overlay files, stopped background apps, AMD values): undoes them at start and says so once (`Experimental features were turned off`). | StartExperimentalFeatures main.cpp:9811, RevertExperimentalFeatures main.cpp:9583 | left out: no Experimental edition |

### Closing

| Id | What it does | Where in the old code | Status |
| --- | --- | --- | --- |
| RUN-20 | Close button: saves the lists and settings, then hides to the tray (default) or exits, by `Keep running in the tray when closed`. | WM_CLOSE main.cpp:17425 | done |
| RUN-21 | First time it hides: `Flatline is still running` says where the icon is, how to exit and where to change this; once only. | main.cpp:17431 | done: a Windows notification instead of a box |
| RUN-22 | `Exit Flatline` in the tray menu always exits. | main.cpp:17047 | done |
| RUN-23 | Exit order: save place, lists and settings; stop a running check; add the last frames and end the session; stop the traces; stop the driver worker; let the game run free; stop the sensors; remove the tray icon and the shortcuts. | WM_DESTROY main.cpp:17478 | done |
| RUN-24 | Driver caps and other driver values stay after exit; Flatline's own cap in a running game ends. | main.cpp:17494, pc::Detach main.cpp:17498 | done |
| RUN-25 | No crash handler. After a crash, a cap held inside a game stays until the game closes or Flatline runs again; the next start ends a leftover trace session. | core/pacer_protocol.h, main.cpp:17560 | done: the game runs free again on its own |

### While running

| Id | What it does | Where in the old code | Status |
| --- | --- | --- | --- |
| RUN-26 | Pause: ends the session and a running check, stops the traces, clears the readings and hides the overlay; Resume starts them again. | StopMonitoring main.cpp:14284, StartMonitoring main.cpp:14266 | done |
| RUN-27 | A change of the window in front is noticed at once, not only by the timer. | SetWinEventHook main.cpp:17633, kForegroundChangedMessage main.cpp:17367 | done |
| RUN-28 | Screen settings changed: samples again; the HDR tab reads the display again when shown. | WM_DISPLAYCHANGE main.cpp:17381 | done |
| RUN-29 | Theme Match Windows follows a change in Windows at once. | WM_SETTINGCHANGE main.cpp:17385 | done |
| RUN-30 | Window moved to a screen with another scaling: same zoom, resized with Windows' suggested size. | WM_DPICHANGED main.cpp:17396 | done |

## 2. Settings files

### Flatline.ini: how it is read and written

One `key=value` per line, no section headers. Keys are read without case, spaces around key and value are trimmed. A line without `=` or with a value that doesn't parse is skipped and the default stays.

| Id | What it does | Where in the old code | Status |
| --- | --- | --- | --- |
| SET-01 | Settings file is `Profiles\Flatline.ini` in the profiles folder (see FIL-01 on). | SettingsPath main.cpp:832 | done: `Data\Flatline.ini`, with the per-game choices in the same file |
| SET-02 | If it doesn't exist: read `settings.ini` in the data folder (1.8 and older), else `%LOCALAPPDATA%\ResID\settings.ini`. | LoadSettings main.cpp:852 | left out: moving up from 1.8 |
| SET-03 | Saved in full each time: written to `Flatline.ini.tmp`, then moved over the old file (replace, write through). Returns failure without touching the old file when the temp file can't be opened. | SaveSettings main.cpp:1013 | done |
| SET-04 | After a successful save the settings copy is refreshed (section 3). | SaveSettings main.cpp:1120, MirrorSettings | done |
| SET-05 | Slider changes save once, 500 ms after the last step (timer 5). | ScheduleSave main.cpp:1125 | done |
| SET-06 | Saving stops ("frozen", returns success) once the files on disk belong to the next Flatline: after Restore from a folder and after the move to Program Files. | g_settingsFrozen main.cpp:1011 | done: import changes the settings while Flatline runs, no restart |
| SET-07 | Before saving, text size, background and layout are copied into the style slot of the current item set. | main.cpp:1016 | done |
| SET-08 | Unknown keys are dropped on save, except keys starting `exp.` (kept as text, lower case) and the 6 moved keys (`driverpacing.on` and the five `ingamekeys.` keys below). | main.cpp:976, core/moved_settings.cpp | done: unknown keys are kept |

### Flatline.ini: overlay keys

| Id | What it does | Where in the old code | Status |
| --- | --- | --- | --- |
| SET-09 | `corner` int 0-3 (0 top left, 1 top right, 2 bottom left, 3 bottom right), default 3. | main.cpp:873, main.cpp:266 | done |
| SET-10 | `overlayMargin` int 0-64 DIP, default 24. | main.cpp:874 | done |
| SET-11 | `overlayPt` int 8-24 pt, default 14. | main.cpp:875 | done |
| SET-12 | `overlayOpacityPct` int 0-100, default 70 (background only). | main.cpp:876 | done |
| SET-13 | `overlayItems` 64-bit mask of the overlay items (bit = `core::OsdItem` number), unknown bits cleared, default Standard (FPS, 1% low, frame time, graph, warnings, report notice, motion bit). | main.cpp:878, core/osd.h | done |
| SET-14 | `overlayItemsVersion` written as 4; a file without it counts as version 1 (OSD migration rows below). | main.cpp:879, core/osd.cpp MigrateOsdMask | done |
| SET-15 | `overlayLayout` 0 one column, 1 two columns; default 0. | main.cpp:880 | done |
| SET-16 | `overlayStyle0` to `overlayStyle3` = `pt,opacity,layout` for FPS only, Standard, Detailed, Custom; pt 8-24, opacity 0-100 rounded down to steps of 5, layout 0-1. Defaults `14,0,0`, `14,0,0`, `14,70,0`, `14,70,0`. | main.cpp:881, main.cpp:275 | done |
| SET-17 | On load, the slot of the current item set replaces `overlayPt`, `overlayOpacityPct`, `overlayLayout`. | main.cpp:996 | done |
| SET-18 | `compactOne` bool default 0; `compactTwo` bool default 1 (compact rows per layout). | main.cpp:886 | done |
| SET-19 | `fpsLarge` bool default 1; `fpsOnlyLarge` bool default 0 (used only by the FPS only set). | main.cpp:888, FpsLargeSetting main.cpp:538 | done |
| SET-20 | `overlayOrder` five group numbers with commas, each once, else the default `4,3,1,2,0` (status, game, GPU, CPU, frames). | main.cpp:890, core/osd.cpp ParseOsdGroupOrder | done |
| SET-21 | `graphSpan` 5, 10 or 20 seconds (5 or less gives 5, 20 or more gives 20, else 10), default 10. | main.cpp:891 | done |
| SET-22 | `overlayShown` bool default 1. | main.cpp:892 | done |
| SET-23 | `overlayDesign` 0 Classic, 1 Tiles; default 0. | main.cpp:893 | done |
| SET-24 | `overlayTheme` 0-5 (Flatline, Green, Red, Ice, Mono, OLED black) for Tiles, default 0. | main.cpp:894 | done |
| SET-25 | `classicTheme` 0 Original, 1-6 = theme + 1; default 0. | main.cpp:895 | done |
| SET-26 | `cardsOnly` bool default 0. | main.cpp:896 | done |
| SET-27 | `hwTitle` 0-3 (Automatic, GPU / CPU, GPU / CPU and model, Model only), default 0. | main.cpp:897 | done |
| SET-28 | `brandColors` bool default 0. | main.cpp:898 | done |
| SET-29 | `latencyShow` one bit per reading (PC, Input, Click, Render, Present), 0 = automatic, default 0. | main.cpp:899 | done |
| SET-30 | `groupScale0` to `groupScale4` percent, steps of 10, 60-200, default 100 (order: frames, GPU, CPU, game, status). | main.cpp:904 | done |
| SET-31 | `overlayRate` 0-3 (10, 5, 2, 1 redraws a second), default 0. | main.cpp:906 | done |
| SET-32 | `oledShift` bool default 1. | main.cpp:907 | done |
| SET-33 | `latencyInput` bool default 0 (measure input lag). | main.cpp:908 | done |

### Flatline.ini: app, window and shortcuts

| Id | What it does | Where in the old code | Status |
| --- | --- | --- | --- |
| SET-34 | `theme` 0 Dark (default), 1 Light, 2 Match Windows. `darkMode` bool is also written; it decides the theme only when `theme` is missing. | main.cpp:909 | done |
| SET-35 | `textSize` 70, 85, 100, 125 or 150; 175 and 200 load as 150, anything else as 100. Default 100. | main.cpp:911, core/text_size.h | done |
| SET-36 | `closeToTray` bool default 1. | main.cpp:912 | done |
| SET-37 | `trayReminderShown` bool default 0. | main.cpp:926 | done |
| SET-38 | `startupMoveAsked` written only when 1. | main.cpp:925, main.cpp:1114 | left out: no move to Program Files |
| SET-39 | `appX`, `appY` window place in physical pixels; `appW`, `appH` size in DIP, 0-10000. Written only once a place was saved and both sizes are above 0. `appX` present means "place saved". | main.cpp:929, main.cpp:1086 | left out: the window opens at its default size, in the middle of the screen the pointer is on |
| SET-40 | `hotkey` text, default `Alt+F`. | main.cpp:960 | done |
| SET-41 | `reportHotkey` text, default `Ctrl+Alt+D`. | main.cpp:962 | done |
| SET-42 | `notGameHotkey` text, default `Ctrl+Alt+N`. | main.cpp:945 | done |
| SET-43 | `motionHotkey` text, default `Alt+M`: kept and saved as is in Stable, never registered. | main.cpp:946 | left out: no Motion tab |
| SET-44 | `shortcutDefaults` written as 2. | main.cpp:1090 | done |
| SET-45 | `ingamekeys.on` default off; `ingamekeys.capup` `Alt+Plus`, `ingamekeys.capdown` `Alt+Minus`, `ingamekeys.captoggle` `Alt+0`, `ingamekeys.pacing` `Alt+P`. Saved only when set. Older files have them with `exp.` in front: read once, saved without it. | core/moved_settings.h, core/ingame_keys.h | done |
| SET-46 | `driverpacing.on` (NVIDIA driver low latency), default off, same place. | core/moved_settings.h | done |
| SET-47 | `hintedGames` list of exe names that got the "New game" hint. | main.cpp:955 | done |
| SET-48 | `reportFolder` path, empty = default place. | main.cpp:963 | done |
| SET-49 | `reportGameAction` 0-2 (copy, save, both), default 0. | main.cpp:964 | done |
| SET-50 | `reportLastChoice` 0-2, default 0 (default button of the export dialog). | main.cpp:965 | done |
| SET-51 | `updateChannel` -1 to 1, written only when 0 or more; not set means the channel of this build. | main.cpp:973, main.cpp:1113 | left out: one channel |
| SET-52 | `autoUpdateCheck` default 1; written only when off (`autoUpdateCheck=0`). | main.cpp:974, main.cpp:1115 | done |
| SET-53 | `lastUpdateCheck` Unix seconds, 0 or more; written only when above 0. | main.cpp:975, main.cpp:1116 | done |

### Flatline.ini: limiter, detection, display, GPU power

| Id | What it does | Where in the old code | Status |
| --- | --- | --- | --- |
| SET-54 | `knownRenderScalePercent` 0-100, default 0 (not set). | main.cpp:927 | done |
| SET-55 | `vrrMinHz` 30-90, default 48. | main.cpp:933 | done |
| SET-56 | `gsync0` to `gsync4` choice per driver value, -1 (set by another tool) to last choice; written only once known. With them: `gsyncList=2`, `gsyncPending` bool, `gsyncChangedAt` (FILETIME, UTC). | main.cpp:934, main.cpp:1069 | done |
| SET-57 | `liveConsent` bool default 0 (the limiter notice was shown). | main.cpp:942 | done |
| SET-58 | `defaultEngine` 1 driver or 2 Flatline, default 2. | main.cpp:943 | done |
| SET-59 | `antiCheatEngine` 1 driver (default) or 3 the game's own limiter; other values give 1. | main.cpp:944 | done |
| SET-60 | `capNewGames` bool default 1. | main.cpp:956 | done |
| SET-61 | `gpuCut` bool default 1. | main.cpp:957 | done |
| SET-62 | `limiterDefaults` written as 2. | main.cpp:1080 | done |
| SET-63 | `pacingPoint` 0 Smooth (default), 1 Low latency. | main.cpp:959 | done |
| SET-64 | `exclusions` the user's "never games" list; entries that are in the built-in list are removed on load. | main.cpp:966 | done: built-in names stay in the list |
| SET-65 | `alwaysGames` list, default empty. | main.cpp:967 | done |
| SET-66 | `flickerApps`, `flickerHidden` lists of exe names. | main.cpp:968 | done |
| SET-67 | `powerYellowW` 0-1000, default 400; `powerRedW` 0-1000, default 450; `powerAlertW` 0-1000, default 500 (0 = off). | main.cpp:913 | done |
| SET-68 | `powerSound` default 1; `powerOverlayAlert` default 1; `powerCapGuard` default 0; `powerCloseGuard` default 0. | main.cpp:916 | done |
| SET-69 | `powerCapFps` 20-240, default 60. | main.cpp:918 | done |
| SET-70 | `powerAlertDelay` 1-600 s default 5; `powerCapDelay` 1-600 default 10; `powerCloseDelay` 1-600 default 30; `powerCountdown` 0-600 default 10. | main.cpp:920 | done |
| SET-71 | Motion keys (`motionGainBfi`, `motionGainCrt`, `motionGamma`, `motionCompare`, `motionStrobeWarned`, `motionLastMode`, `motionPanel`, `motionCrtScan`, `motionFixedApps`, `motionFixedOff`, `displayStrobes`): Stable reads and writes them back unchanged, so a move between editions loses nothing. | main.cpp:947, main.cpp:1094 | left out: no Motion tab |

### Flatline.ini: moving old files up

| Id | What it does | Where in the old code | Status |
| --- | --- | --- | --- |
| SET-72 | `opacity` 40-255 (1.2 and older, whole-window alpha): becomes `overlayOpacityPct` rounded to 5% when that key is missing. | main.cpp:877, main.cpp:1006 | left out: settings from before 2.0 |
| SET-73 | `latencySource` (1.22 to 1.27) 0 or metric + 1: becomes one bit in `latencyShow` when that is still 0. | main.cpp:900 | left out: settings from before 2.0 |
| SET-74 | `overlayItemsVersion` below 2: old Standard or Detailed with the cap go to today's preset; CPU usage also turns on Max core. | core/osd.cpp MigrateOsdMask | left out: settings from before 2.0 |
| SET-75 | Version below 3: the old Detailed set (no latency) becomes today's Detailed. | core/osd.cpp MigrateOsdMask | left out: settings from before 2.0 |
| SET-76 | Version below 4: the motion bit is set on every set but FPS only and an empty one. | core/osd.cpp OsdTieMotion | left out: settings from before 2.0 |
| SET-77 | No `overlayStyleN` line (before 1.11): all four slots get the saved text size; FPS only and Standard get background 0 and one column. | main.cpp:991 | left out: settings from before 2.0 |
| SET-78 | `shortcutDefaults` below 2: `Ctrl+Alt+R` becomes `Alt+F` and `Ctrl+Alt+M` becomes `Alt+M`, unless another shortcut of the user already uses the new keys. | main.cpp:982, core/shortcut_defaults.h | left out: settings from before 2.0 |
| SET-79 | `limiterDefaults` below 2: `defaultEngine=2`, `capNewGames=1`, `liveConsent=1` if a settings file existed (0 for a new user, so the notice shows). | main.cpp:1000 | left out: settings from before 2.0 |
| SET-80 | `gsyncList` below 2: a saved Cursor refresh rate choice of 1 or more moves up by one. | main.cpp:986, core/gsync.cpp GsyncUpgradeSavedChoice | left out: settings from before 2.0 |
| SET-81 | Old `exp.` names of the 6 moved keys become the plain names; when a Stable build runs on the Stable channel (went back from Experimental), the two on/off switches are dropped instead, so they are off. `exp.presentmethod.on` is removed. | main.cpp:979, core/moved_settings.cpp | left out: settings from before 2.0 |

### Per-game files: `Apps\<exe>.ini`

Comment line first, then `key=value`. The file name is the exe name in lower case with `<>:"/\|?*` and control characters replaced by `_`, plus `.ini`. Values out of range are clamped; text that is not a whole number gives the default.

| Id | What it does | Where in the old code | Status |
| --- | --- | --- | --- |
| SET-82 | First line: `# Flatline profile for <exe>. Edited by Flatline; changes here apply on its next start.` | core/limiter_store.cpp WriteAppProfile | done: a `[game.exe]` part of Flatline.ini; the comment line is gone |
| SET-83 | `exe=` name; a file without it is ignored. | core/limiter_store.cpp ReadAppProfile | done |
| SET-84 | `mode=` `off`, `manual` or `nvidia` (recommended); default off. | core/limiter_store.cpp | done |
| SET-85 | `fps=` 0-1000, default 0. | core/limiter_store.cpp | done |
| SET-86 | `method=` `default`, `driver`, `in-game` (also read: `flatline`) or `game`. | core/limiter_store.cpp | done |
| SET-87 | `pacing=` `default`, `smooth` or `low-latency`. | core/limiter_store.cpp | done |
| SET-88 | `anticheat-override=` 0 or 1. | core/limiter_store.cpp | done |
| SET-89 | `motion=`, `motion-fps=` (0-1000), `motion-hz=` (0 or 120), `load-cap=`, `load-cap-low=` (default 90): Experimental features; Stable must keep the values as they are. | core/limiter_store.cpp, core/load_cap.h | done: import leaves them out |
| SET-90 | `hdr-fix=` 0/1 default 0; `hdr-black-floor=` 0/1 default 1; `hdr-tonemap=` 0/1 default 1. | core/limiter_store.cpp | done |
| SET-91 | `hdr-peak=` 0-10000 nits, 0 = the display's peak; `hdr-brightness=` 50-200 %, default 100. | core/limiter_store.cpp | done |
| SET-92 | `hdr-game-peak=` -1 (the display's own peak), 0 (none), up to 10000. | core/limiter_store.cpp | done |
| SET-93 | `sdr-hdr=` 0/1 default 0; `sdr-hdr-peak=` 0-10000, 0 = 500; `sdr-hdr-limit=` 0/1 default 1; `sdr-hdr-srgb=` 0/1 default 0. | core/limiter_store.cpp | done |
| SET-94 | `sdr-hdr-highlights=` `off`, `normal` or `bright-colors`; missing with `sdr-hdr=1` (before 1.51) gives `normal`. | core/limiter_store.cpp | done |
| SET-95 | `join-at-start=` 0/1, set by Flatline when another tool wraps the game's swap chains. | core/limiter_store.cpp, core/game_join.h | done |
| SET-96 | `load-told=` 0/1. Missing (before 2.01): with the anti-cheat override, motion clarity and both HDR features go off; else it is 1 when one of them is on. | core/limiter_store.cpp FromBefore201 | done |
| SET-97 | Older single file `limiter.ini` in the data folder: one line per game, fields split by a vertical bar, `#` lines skipped, at least 3 fields. Read when moving to per-game files. | core/limiter_store.cpp GameRules::Read | left out: settings from before 1.9 |

## 3. Files, registry, scheduled task

### Start with Windows

| Id | What it does | Where in the old code | Status |
| --- | --- | --- | --- |
| FIL-01 | A Task Scheduler task named `Flatline` in the root folder: at sign-in of this user, 5 s delay, highest rights, interactive, no time limit, runs on battery, priority 5, one instance, `Flatline.exe --startup`. | RegisterStartupTask main.cpp:14154 | done: the task is named `Flatline-Rust` |
| FIL-02 | Turning it off deletes the task; a missing task counts as done. | SetStartWithWindows main.cpp:14183 | done |
| FIL-03 | Refused: `Windows didn't accept the startup task.` | StartupTaskRefused main.cpp:14196 | done |
| FIL-04 | A copy in Program Files keeps its task when another copy starts or is uninstalled. | StartupTaskIsOurs main.cpp:14135, core/safe_paths.h TaskFollowsThisCopy | done |
| FIL-05 | "In Program Files" is checked on the real path (links resolved). | InProgramFiles main.cpp:14125 | done |
| FIL-06 | Turning it on from a portable folder outside Program Files offers to move Flatline there first. | StartupFolderOpenToAll main.cpp:15124 | done: says so and asks, without moving anything |
| FIL-07 | The same offer once at start when it was already on; not during a game (`startup_move_asked`). | OfferStartupMove main.cpp:15236 | left out |
| FIL-08 | Move: copies the program files, `Profiles`, `Data` and `Reports` (never links) to `C:\Program Files\Flatline Portable`, starts that copy with `--restart --start-with-windows`, then removes this folder's files 10 s later. | MoveToProgramFiles main.cpp:15152 | left out |
| FIL-09 | Refused while a game runs, an update runs, or the target folder is not empty. Any failure removes the new folder and changes nothing. | main.cpp:15156, main.cpp:15190 | left out |
| FIL-10 | A reports folder inside the old folder moves along. | main.cpp:15163 | left out |

### Where things are kept

| Id | What it does | Where in the old code | Status |
| --- | --- | --- | --- |
| FIL-11 | Installed copy: `unins000.exe` is next to the exe. Portable: not installed and the folder can be written to. | main.cpp:745, main.cpp:781 | left out: portable only |
| FIL-12 | Portable: `Profiles`, `Data`, `Reports` in the folder. Installed, or a folder that can't be written: `%APPDATA%\Flatline\Profiles`, `%LOCALAPPDATA%\Flatline`, `Documents\Flatline`. | main.cpp:776 to main.cpp:817 | done: portable only, everything in `Data`; reports in `Reports` |
| FIL-13 | `Flatline-portable.ini`: `profiles=folder`, `copy=none`, `roaming` or a folder path; two comment lines on top. | WritePortableConfig main.cpp:14849 | done: a note in `Data` |
| FIL-14 | Old `profiles=user` (1.16): the profiles move into the folder and a copy is kept in AppData. | ChoosePortableStorage main.cpp:14944 | left out: settings from 1.16 |
| FIL-15 | Settings text (General) for installed and portable copies, with the settings copy's place and a hint to use Uninstall. | StorageText main.cpp:14904 | done: portable only |
| FIL-16 | Old name: `%LOCALAPPDATA%\SpikeBuster` is copied to `Flatline` once (not portable). | MigrateSpikeBusterData main.cpp:838 | left out: the old name |

### Settings copy and restore

| Id | What it does | Where in the old code | Status |
| --- | --- | --- | --- |
| FIL-17 | Copy of `Flatline.ini` and the per-game files after each save, to `%APPDATA%\Flatline Settings` or a chosen folder; no logs. Portable only. | MirrorSettings main.cpp:14876, SettingsCopyFolder main.cpp:14863 | done: `%APPDATA%\Flatline-Rust Settings` |
| FIL-18 | First start of a portable copy: offers to restore settings found in `%APPDATA%\Flatline Settings`, else `%APPDATA%\Flatline\Profiles`, then asks about a copy. Closing that dialog means no copy. | main.cpp:14966 | done |
| FIL-19 | Changing the list saves everything, then copies; a canceled folder picker puts the list back. | ChangeSettingsCopy main.cpp:14994 | done |
| FIL-20 | Restore from a folder: needs `Flatline.ini` or a filled `Apps` folder, asks, copies, updates the settings copy, restarts with `--restart`. | RestoreSettingsFromFolder main.cpp:15031, HasProfiles main.cpp:14809 | done: Import settings, without a restart; the folder is only read |
| FIL-21 | Restored settings drop folders on another computer, except the reports folder in use; read-only files are made writable. | CleanRestoredSettings main.cpp:15011, core RestoredSettings | done |

### Files

| Id | What it does | Where in the old code | Status |
| --- | --- | --- | --- |
| FIL-22 | `Data\sessions.csv`, `Data\Verify\`, `Data\update\`, `Data\settings.pre-update`. | docs/FILES.md, main.cpp:5451, updater.cpp | done |
| FIL-23 | `Data\driver-backup.ini`: driver caps before Flatline (`exe\|profile\|created\|hadValue\|value\|predefined`). | DriverBackupPath, nvidia_drs.cpp | done |
| FIL-24 | `Data\fixed-refresh-backup.ini`, `Data\present-method-backup.ini`, `Data\gsync-backup.ini`: the same idea for the other driver values. | nvidia_drs.cpp, GsyncBackupPath main.cpp:8845 | done |
| FIL-25 | A driver backup kept with the profiles at uninstall comes back to the data folder at the next start. | AdoptKeptDriverBackup main.cpp:15058 | done: undo notes are put back at uninstall, so none are kept |
| FIL-26 | `Data\amd-backup.ini`: Experimental edition. | AmdBackupPath main.cpp:8856 | left out |
| FIL-27 | `adapter-telemetry.ini`: reading the old graphics adapter record. | integrations.cpp:31, core/adapter_telemetry.h | left out |

### Registry

| Id | What it does | Where in the old code | Status |
| --- | --- | --- | --- |
| FIL-28 | G-SYNC values, written: `vrrFrameSplitBehavior`, `enableVrrFrameSmoothing`, `vrrDeflickerMaxUs`, `vrrMonAdj`, `minVrrCursorFPS` in the NVIDIA adapter's key under `HKLM\SYSTEM\CurrentControlSet\Control\Class\{4d36e968-e325-11ce-bfc1-08002be10318}`. | nvidia_vrr.cpp | done |
| FIL-29 | Read only: Fault Tolerant Heap, Game Mode, CPU name, app theme, MPO settings, Auto HDR, Windows build number, setup entry of an installed Flatline. | main.cpp:1524, main.cpp:4543, main.cpp:14322, InstalledFlatlineExists main.cpp:14894, integrations.cpp, hdr_display.cpp | done |

## 4. Window

### Size, text and look

| Id | What it does | Where in the old code | Status |
| --- | --- | --- | --- |
| WIN-01 | Normal client size at 100%: 434 × 500 DIP, wider when the tab row, the Limiter rows, the bottom button row or the G-SYNC lists need it, taller when the whole Overview needs it (with room for the driver pacing row). | BaseClientWidth main.cpp:4657, FullClientHeight main.cpp:4665 | done: 500 x 600 |
| WIN-02 | Always opens at the text size setting, not at a dragged size; at the saved place, or the bottom right of the work area the first time. Always kept inside the work area. | ApplyDefaultWindowSize main.cpp:4695 | done: default size, in the middle of the screen the pointer is on |
| WIN-03 | Dragging the width scales everything, 80% to 300% (down to the text size when that is lower), never wider than the screen. Taller only shows more. A dragged size lasts until Flatline closes. | ZoomForClientWidth main.cpp:4680, main.cpp:4606 | done |
| WIN-04 | Shortest window: the tabs and a few rows of the page. | SmallestClientHeight main.cpp:4668 | done |
| WIN-05 | Text size: 70, 85, 100, 125, 150%; everything is drawn at window scaling x text size (at least 24 dpi). | ApplyUiZoom main.cpp:4685 | done |
| WIN-06 | Fonts: Segoe UI Variable Text if installed, else Segoe UI. Body 10.5 pt (14 px), captions 9 pt (12 px), tile numbers 13.5 pt semibold, links underlined. | RecreateUiFont main.cpp:4569, ui_face.h | done: 14, 12 and 18 px |
| WIN-07 | Rows are at least 28 DIP high; padding 12; gaps 4, 8 and 16. Buttons are at least 72 DIP wide, text width + 24. | main.cpp:4476 | done |
| WIN-08 | Resize grip of dots in the bottom right corner, brighter under the mouse. | PaintSizeGrip main.cpp:4721 | left out: Windows' own window edge |
| WIN-09 | Seven tabs in this order: Overview, Overlay, Analyzer, G-SYNC, Motion, HDR, Settings (Stable: see the tab rows below for Motion). | main.cpp:119, kTabLabels main.cpp:4485 | done: six tabs, without Motion |
| WIN-10 | The G-SYNC tab is named FreeSync with an AMD card and VRR with an Intel one. | TabLabel main.cpp:4487, core/other_gpu.cpp VrrTabLabel | done |
| WIN-11 | Active tab: bold, surface color, 2 DIP accent bar at the bottom. | PaintTab main.cpp:4737 | done |

### Theme

| Id | What it does | Where in the old code | Status |
| --- | --- | --- | --- |
| WIN-12 | Dark (default), Light, or Windows' app mode (`AppsUseLightTheme`; unknown counts as dark). | ThemeIsDark main.cpp:4567 | done |
| WIN-13 | Dark colors: page 1E2127, surface 282C34, hover 323741, text EEF1F5, muted A6AEBB, disabled 6E7580, border 767F8D, accent 4AA6FF, fill 2979D6. | main.cpp:4284 | done: the shared colors of EeK's apps |
| WIN-14 | Light colors: page FFFFFF, surface ECEFF3, hover E5E9EE, text 1C1F24, muted 585E68, disabled 969BA3, border 808690, accent and fill 005FB8. | main.cpp:4284 | done: the shared colors of EeK's apps |
| WIN-15 | Menus and controls follow the dark mode through uxtheme ordinals 133, 135 and 136. | InitializeDarkModeSupport main.cpp:4550 | done |

### Tooltips

| Id | What it does | Where in the old code | Status |
| --- | --- | --- | --- |
| WIN-16 | Tooltips wrap at 292 DIP with even lines; every sentence ends with a period. | ShownTipText main.cpp:4323, kTooltipWidth main.cpp:715 | done |
| WIN-17 | Dark tooltips in the dark theme with the theme's border and small rounded corners; Windows' own look in Light and with high contrast. | ApplyTooltipTheme main.cpp:4393 | done |

### Keyboard, mouse and focus

| Id | What it does | Where in the old code | Status |
| --- | --- | --- | --- |
| WIN-18 | Focus ring (2 DIP, accent) only when Windows shows focus. | FocusVisible main.cpp:4426, FocusRing main.cpp:4430 | done |
| WIN-19 | Hovered buttons, tabs and segments get the hover color. | g_hoverButton main.cpp:576 | done |

### Timers

| Id | What it does | Where in the old code | Status |
| --- | --- | --- | --- |
| WIN-20 | Timer 1, sampling the window in front: every 500 ms with a game, 2000 ms without. A new window needs 2 samples before it is measured. | kSampleTimer main.cpp:102, SampleForeground main.cpp:4181 | done |
| WIN-21 | A game that is gone is dropped after 2 samples without a game in front and its process closed. | main.cpp:4192 | done |

### Global shortcuts

| Id | What it does | Where in the old code | Status |
| --- | --- | --- | --- |
| WIN-22 | Shortcut text: Ctrl, Alt, Shift, Win joined by `+` with one of A-Z, 0-9, F1-F24, Plus, Minus. No repeat. | ParseHotkey main.cpp:4225 | done |
| WIN-23 | Overlay shortcut (id 0x5249, `Alt+F`): held only while a game is in front; blank turns it off. When picked without a game it is tried and let go, so a taken shortcut is refused. | RegisterConfiguredHotkey main.cpp:4250 | done |
| WIN-24 | A held shortcut that couldn't be taken is tried again once a second while a game is in front. | SyncGameHotkeys main.cpp:3628 | done |
| WIN-25 | Report shortcut (0x5250, `Ctrl+Alt+D`) and Not a game shortcut (0x5251, `Ctrl+Alt+N`) are held everywhere. | main.cpp:121, main.cpp:3615 | done |
| WIN-26 | In-game shortcuts (0x5253 to 0x5256: cap up, cap down, cap on and off, pacing): held only while a game is in front and the setting is on. | main.cpp:123 | done |
| WIN-27 | Shortcut fields: press the keys (no typing). Backspace or Delete alone clears; Esc puts the saved one back; Tab moves on; Alt+F4 still closes. | HotkeySubclassProc main.cpp:5200 | done |
| WIN-28 | Refused with a beep: a key without Ctrl or Alt (F13 to F24 are allowed alone), anything with Win, and F12. | main.cpp:5230 | done |
| WIN-29 | The same keys on two Flatline shortcuts are refused: "That's the overlay shortcut. Pick another." (report, Not a game, motion clarity, "one of the in-game shortcuts"). | ShortcutTakenBy main.cpp:4892 | done |
| WIN-30 | In-game key settings: missing = the default keys, `none` = cleared. Cap up and down repeat while held; the toggles don't. | main.cpp:4839, RegisterInGameKey main.cpp:4864 | done |

### Drawn controls and scrolling

| Id | What it does | Where in the old code | Status |
| --- | --- | --- | --- |
| WIN-31 | Check boxes are drawn by the app: ticked, dash (some of a group on), empty, disabled. They report their state to screen readers. | PaintCheck main.cpp:4948, ButtonSubclassProc main.cpp:5096 | done |
| WIN-32 | A "soft disabled" box looks gray but keeps its tooltip, which says why. | IsSoftDisabled main.cpp:1668 | done |
| WIN-33 | Sliders: thin track filled to a round 20 DIP handle; the wheel over a slider or closed list scrolls the page. | CustomDrawSlider main.cpp:5064, WheelToPageSubclassProc main.cpp:5261 | done |
| WIN-34 | Lists: closed field as tall as a button, rows at least 28 DIP; an open list is never changed by a refresh. | main.cpp:5024, SetComboSelIfChanged main.cpp:5849 | done |
| WIN-35 | Text fields: text centered in height, hint text in the muted color. | CenteredEditSubclassProc main.cpp:5122 | done |
| WIN-36 | Pages scroll by wheel (84 DIP a notch), scroll bar, page and line keys. | PageSubclassProc main.cpp:5302 | done |
| WIN-37 | Disabled labels are only dimmed, never disabled (Windows would draw them doubled). | EnableControl main.cpp:5876 | done |
| WIN-38 | Pages behind a full-screen game are not redrawn. | AppShowing main.cpp:5910 | done |

### Analyzer timer

| Id | What it does | Where in the old code | Status |
| --- | --- | --- | --- |
| WIN-39 | Timer 2: every 100 ms while the overlay shows, a check runs, or the Overview or Analyzer is on screen; every 1000 ms otherwise. | UpdateAnalyzerRate main.cpp:5929 | done |

### Page layout

| Id | What it does | Where in the old code | Status |
| --- | --- | --- | --- |
| WIN-40 | Tabs: each as wide as its bold label plus an equal share of the rest; pages start 12 DIP below, 16 DIP stay free at the bottom. | LayoutSettingsControls main.cpp:12480 | done |
| WIN-41 | Scrolling pages keep the scroll bar's width free, so nothing moves when a section opens; text stops 16 DIP before it. | LayoutScrollPage main.cpp:12431 | done |
| WIN-42 | Scrolling moves what is drawn and paints only the new strip. | ScrollPage main.cpp:12461 | done: everything is drawn at once |
| WIN-43 | Tab moves the focus and scrolls the focused control into view with 8 DIP to spare. | ScrollFocusIntoView main.cpp:12509 | done |
| WIN-44 | A list drops down as wide as its longest entry and shows up to 12 rows without a scroll bar. | PlaceCombo main.cpp:8432 | done |
| WIN-45 | Rows of buttons wrap when the page is narrow. | FlowButtons main.cpp:8759 | done |
| WIN-46 | Changing the theme restyles title bar, menus, fields, scroll bars and tooltips at once. | ApplyDarkMode main.cpp:12526 | done |

### Tray icon

| Id | What it does | Where in the old code | Status |
| --- | --- | --- | --- |
| WIN-47 | Tray icon with tooltip `Flatline — monitoring`, plus `. Update <version> available (Settings > About)`. | AddTrayIcon main.cpp:14216, TrayTipText main.cpp:14201 | done |
| WIN-48 | Menu: `Open Flatline`, `Show overlay` (checked while on), `Pause monitoring` or `Resume monitoring`, `Export report`, `Not a game: <exe>` (gray without a game), `Check for updates` (gray while busy), `Exit Flatline`. | ShowTrayMenu main.cpp:14245 | done |
| WIN-49 | Opening the window restores it and brings it to the front. | ShowSettings main.cpp:14235 | done |

### Shortcut fields

| Id | What it does | Where in the old code | Status |
| --- | --- | --- | --- |
| WIN-50 | A new shortcut is tried at once; when another app has it, the old one comes back with a message. | CommitHotkey main.cpp:14058 | done |
| WIN-51 | Empty fields show `Press keys`. | AddHotkeyField main.cpp:12923 | done |

## 5. Tabs

### Overview tab

| Id | What it does | Where in the old code | Status |
| --- | --- | --- | --- |
| OVR-01 | Game name (button, `<name>  ▾`): the game's window title, else its exe; `<exe> · picked`; `<exe> · closed`; `No game yet`. Long names are shortened, never the ▾. | UpdateHeader main.cpp:8175 | done |
| OVR-02 | Clicking it opens the app picker menu: gray `Apply the limiter to:`, `Automatic (the game you're playing)`, then up to 40 running apps as `<exe>  <title>` (title cut at 40 characters), the current one checked. | ShowAppPicker main.cpp:7272 | done |
| OVR-03 | The picker lists apps with a visible, titled, uncloaked main window, sorted by exe; not Flatline and not apps on the skip lists. | RunningApps main.cpp:7248 | done |
| OVR-04 | Picking `Automatic` lets go of the picked app at once. | main.cpp:7289 | done |
| OVR-05 | `Not a game` (link): on when a game is known and none is picked; puts it on "Never treat as games". | main.cpp:8193, NotAGameFromApp main.cpp:7439 | done |
| OVR-06 | Badge: `Live` (green dot), `Idle` (gray), `Paused` (orange). | PaintLiveBadge main.cpp:8140 | done |
| OVR-07 | `Pause` / `Resume` button: stops and starts all measuring. | main.cpp:8197 | done |
| OVR-08 | Three tiles: `FPS` (last 0.5 s, no decimals), `1% LOW` (last 10 s), `FRAME TIME` (last 0.5 s, one decimal, ` ms`); `—` without frames. | PaintTiles main.cpp:8088 | done |
| OVR-09 | Frame-time graph of the last 10 s: caption `Frame time`, on the right a dashed sample and `Target <n> ms`. Takes the spare height, 68 DIP at least. | PaintSparkline main.cpp:8113, main.cpp:8502 | done |
| OVR-10 | `Limiter` row: `Off`, `Recommended`, `Manual`, disabled without a game. | UpdateLimiterUi main.cpp:8238 | done |
| OVR-11 | Tooltip on Off: `No cap.`, plus `Applies on the next game start.` with the driver method. | OffTooltip main.cpp:8205 | done |
| OVR-12 | Picking Manual without an earlier value starts at the recommended cap, else 120. | SetLimiterMode main.cpp:7202 | done |
| OVR-13 | `Cap` slider: 30 to the display's highest refresh rate, 240 at least; on whenever there is a game. Moving it switches to Manual. | main.cpp:8299 to main.cpp:8310 | done |
| OVR-14 | The label reads `Target` when the game's own limiter is the method. | main.cpp:8264 | done |
| OVR-15 | Off: the slider rests on the last manual cap (else the recommended one), the value reads `Off`. Without a game `—`; else `<n> fps`. | main.cpp:8307 | done |
| OVR-16 | Clicking the value turns it into a number field (3 digits); this switches to Manual. Enter or clicking elsewhere saves, Esc cancels. | BeginCapEdit main.cpp:12954, CapEditSubclassProc main.cpp:12987 | done |
| OVR-17 | A typed cap is kept within 20 to 500; one above the slider's end widens the slider. | CommitManualCap main.cpp:7503 | done |
| OVR-18 | `Method` row: `Flatline`, `Driver`, `Game`; enabled with a game and a mode other than Off. | main.cpp:8265 | done |
| OVR-19 | Picking Flatline's limiter for the first time asks first (see Dialogs); refusing keeps the old method. | SetLimiterEngine main.cpp:7462 | done |
| OVR-20 | The method picked last becomes the default for new games, except the game's own limiter. | main.cpp:7470 | done |
| OVR-21 | `Pacing` row: `Smooth`, `Low latency`; enabled only while Flatline's own limiter really runs the cap. The last pick is the default for new games. | main.cpp:8273, SetPacingPoint main.cpp:7488 | done |
| OVR-22 | `Let the NVIDIA driver pace Low latency` check box: a row of its own that shows only when it applies; on NVIDIA PCs the graph leaves room so no row above it moves. | main.cpp:8281, main.cpp:8453 | done |
| OVR-23 | Status line under the limiter, with a tooltip; ends in ` · frame doubling` when the cap sits where the NVIDIA driver doubles frames. Text: see section 8. | main.cpp:8313 | done |
| OVR-24 | Bottom row: `Show overlay (<shortcut>)` or `Show overlay`, `Check other apps`, `Export report`. | LayoutOverviewRows main.cpp:8489 | done |
| OVR-25 | The tab fills the window; it scrolls only when the window is shorter than its content. | LayoutOverview main.cpp:8463 | done |
| OVR-26 | In Manual the value is in the accent color with a dotted underline and a text cursor. | CapReadoutSubclassProc main.cpp:13295 | done |
| OVR-27 | Clickable labels (game name, `Not a game`) show a hand cursor. | HandCursorSubclassProc main.cpp:13288 | done |
| OVR-28 | Cap slider keys: arrows 1 fps, Page Up and Down 10. | main.cpp:13470 | done |

### Overlay tab

| Id | What it does | Where in the old code | Status |
| --- | --- | --- | --- |
| OV-01 | Order on the page: Corner, Margin, Graph span, Updates + hint, OLED shift, Style, Colors, cards only, Titles, brand colors, `Appearance: <preset>` (Layout, Text size, Background, FPS number, compact rows, too-tall note), items header, presets, groups, `Reset to defaults`. | LayoutOverlayPage main.cpp:8577 | done |
| OV-02 | Corner: a 2 x 2 grid of 28 x 20 DIP buttons. | main.cpp:8592 | done |
| OV-03 | Graph span: 3 segments; Updates: 4 segments with a hint below; Style: 2; Layout: 2; FPS number: 2. | main.cpp:8598 to main.cpp:8650 | done |
| OV-04 | Colors and Titles are lists of the same width. | main.cpp:8624 | done |
| OV-05 | A note under Appearance shows when the overlay is taller than the screen. | g_overlayTooTall main.cpp:8653 | done |
| OV-06 | Items: per group a check box for the whole group (on, off or a dash), a drag handle, a `Size` slider, then the items in 1 or 2 columns depending on width. | main.cpp:8676 | done |
| OV-07 | The Frames group also has the latency choices (Automatic, then one box per reading) and the input tracking box. | main.cpp:8717 | done |
| OV-08 | Dragging a handle reorders the groups: the group follows the pointer as a floating copy, the others slide in 140 ms (at once when Windows animations are off). | GroupDrag main.cpp:8545, AnimationsOn main.cpp:8563 | done |
| OV-09 | Slider values have room for `192 px`. | SliderReadoutWidth main.cpp:8543 | done |
| OV-10 | `Margin`: slider 0 to 64, arrow step 2; the value shows real pixels on the game's display (`<n> px`). | main.cpp:13493, SetSliderReadouts main.cpp:13328 | done |
| OV-11 | `Graph span`: `5 s`, `10 s`, `20 s`. `Updates`: names from core, hint `Each update adds a little GPU work to the game. Fewer updates keep frame times flatter.` | main.cpp:13495, main.cpp:13511, core OsdRateName | done |
| OV-12 | `OLED care: shift 1 px every 3 min` check box. | main.cpp:13514 | done |
| OV-13 | `Style`: `Classic`, `Tiles`. `Colors`: the themes; Classic has `Original` first. | main.cpp:13500, FillColorList main.cpp:13351 | done |
| OV-14 | `Cards only, no panel (Classic only)`: off with Tiles. | main.cpp:13505, main.cpp:13385 | done |
| OV-15 | `Titles` list (names from core) and `Vendor colors in GPU and CPU titles`. | main.cpp:13506, core OsdHwTitleName | done |
| OV-16 | Heading `Appearance: FPS only`, `Standard`, `Detailed` or `Custom`: text size, background and layout are kept per preset. | SyncOverlayStyleControls main.cpp:13368, SwitchOverlayStyle main.cpp:13394 | done |
| OV-17 | Moving to Custom starts from the look in use; FPS only and Standard are always one column. | main.cpp:13399 | done |
| OV-18 | `Layout`: `One column`, `Two columns`; only for Detailed and Custom in Classic. | main.cpp:13516, main.cpp:13380 | done |
| OV-19 | `Text size` 8 to 24 pt, step 1; `Background` 0 to 100%, step 5. | main.cpp:13519 | done |
| OV-20 | `FPS number`: `Regular`, `Large`; only in Classic with one column (two columns always show it large). | main.cpp:13525, main.cpp:13382 | done |
| OV-21 | `Compact rows`: not for FPS only, not for Tiles. | main.cpp:13386 | done |
| OV-22 | Note: `The overlay is taller than the screen. Turn on Compact rows or hide items.` | main.cpp:13529 | done |
| OV-23 | `Show in overlay` with three presets; the one that matches the items exactly shows as selected. | main.cpp:13530, main.cpp:8664 | done |
| OV-24 | Group `Size` slider: range and step from core (`kOsdGroupScaleMin`, `Max`, `Step`). | main.cpp:13544, core/osd.h | done |
| OV-25 | `Latency shows`: `Automatic`, then one box per reading; `Measure input (for PC latency, input and click lag)`. | main.cpp:13549 | done |
| OV-26 | Drag handle: six dots; Alt+Up and Alt+Down move the group; right click or menu key opens `Move up`, `Move down`; Esc or right click cancels a drag. | GroupGripSubclassProc main.cpp:13188, ShowGroupMenu main.cpp:13175 | done: Alt+Up and Alt+Down; no menu |
| OV-27 | A dashed accent outline marks where the group will land; the overlay follows on drop. | PaintGroupDragGap main.cpp:13051, EndGroupDrag main.cpp:13147 | done |

### Analyzer tab

| Id | What it does | Where in the old code | Status |
| --- | --- | --- | --- |
| ANA-01 | Status line: `Monitoring is paused. Press Resume on the Overview tab.`, `Waiting for a game. Bring the game to the front.`, or `Measuring <exe> with PresentMon 2.6.1 timing.` | UpdateAnalyzerPage main.cpp:5888 | done |
| ANA-02 | Adds ` Oldest frames dropped to save memory.` when the session was cut, and a line when Windows dropped frame events. | main.cpp:5895, core/trace_loss.cpp TraceLossWarning | done |
| ANA-03 | A one-off message (check, export) replaces the status line. | g_analyzerMessage main.cpp:5898 | done |

| Id | What it does | Where in the old code | Status |
| --- | --- | --- | --- |
| ANA-04 | Live graph (120 DIP), last 10 s, redrawn with the tab: display times green, present times gray, spikes and LFC entries as red squares; legend `Display`, `Present`, `Spike`; `Waiting for frames` when empty. | PaintFrameGraph main.cpp:7624 | done |
| ANA-05 | Graph scale: 0 to twice the median (10 ms at least), up to 5 x the median for spikes, rounded up to 5 ms; grid every 5, 10 or 20 ms with `<n> ms` labels. | main.cpp:7676 | done |
| ANA-06 | Dashed lines: red `LFC below <n> FPS` where the driver starts doubling (else `LFC below <VRR minimum> Hz`), orange `80 Hz`. | main.cpp:7704 | done |
| ANA-07 | Numbers table: columns `Metric`, `Last 10 s`, `Whole session`; the last row (flicker risk) in its color. Rows from core. | PaintStatsTable main.cpp:7762, core FrameStatsRows | done |
| ANA-08 | Buttons `Verify`, `Export CSV`, `Session log`, `New session`; they wrap when the page is narrow. | main.cpp:8783 | done |
| ANA-09 | `Latency` heading opens and closes its part (open at start). | g_latencyOpen main.cpp:8785 | done |
| ANA-10 | Latency part, opened: `Measure input lag (uses a little CPU)` box, table, hint line, `Record before`, `Record after`, `Clear results`. | main.cpp:8791 | done |
| ANA-11 | Latency table: first column `Comparison, ms` or `Phosphor filter, ms`; then `Now`, `Before`/`Off`, `After`/`On`, `Change`. A dot and the accent color mark the side being filled. | PaintLatencyTable main.cpp:7873 | done |
| ANA-12 | Values have one decimal, no unit, `—` when missing. A change that matters is colored: more delay orange, less green. | LatencyCell main.cpp:7865, core LatencyChangeMatters | done |
| ANA-13 | Rows that need input tracking show `Off` across the row while it is off. | main.cpp:7959 | done |
| ANA-14 | PC latency row without values: `No game running`, `Not in this game`, `Checking…` or `Waiting for data`. | main.cpp:7952, main.cpp:7965 | done |
| ANA-15 | With Phosphor a last row `Filter GPU cost` (Now and On, two decimals). | main.cpp:7938 | done |
| ANA-16 | Each table row has its own tooltip; the Change column has one too. | UpdateLatencyTips main.cpp:7838, core LatencyMetricTip | done |
| ANA-17 | Hint line: what to do next: paused, waiting for a game, Phosphor found (switch its filter with Ctrl+F10), recording with seconds left, the 3 steps, which side is missing, both recorded; plus a fairness note. | LatencyHintText main.cpp:8001, core LatencyFairnessNote | done |
| ANA-18 | Record buttons while busy: `Waiting for game…` or `Recording… <n> s`, both disabled; `Clear results` becomes `Cancel`. | UpdateLatencyPage main.cpp:8034 | done |
| ANA-19 | With Phosphor in the game the two Record buttons are hidden. | main.cpp:8790 | done |
| ANA-20 | Presentation part (opens and closes by its heading): heading, summary and five values: model, runtime, MPO (`Active`, `Inactive`, `Unavailable`), MPO setting, collector. | UpdatePresentationPage main.cpp:8333 | done |
| ANA-21 | Collector texts: `ETW running`, `Access denied: run as administrator`, `ETW error <n>`, `Stopped`. | main.cpp:8342 | done |
| ANA-22 | Presentation labels: `Model`, `Runtime`, `MPO`, `MPO policy`, `Collector`. | main.cpp:8817 | done |

### G-SYNC tab (FreeSync or VRR with another card)

| Id | What it does | Where in the old code | Status |
| --- | --- | --- | --- |
| GSY-01 | The driver values are read once at start, when the tab opens and after each change, never on a timer. | ReadGsync main.cpp:8858 | done |
| GSY-02 | First run: Flatline takes over what the driver already has as the chosen values (`gsync_known`). | main.cpp:8878 | done |
| GSY-03 | Intro text (NVIDIA): reduces G-SYNC flicker, mostly on OLED; applies to every game; Restore NVIDIA defaults undoes it. AMD and Intel get their own text. | GsyncHintText main.cpp:8930, core/other_gpu.cpp OtherGpuHint | done |
| GSY-04 | Five lists, label left and list right: Frame doubling, Frame smoothing, Smoothing limit, Smoothing strength, Cursor refresh rate. | core/gsync.cpp GsyncTweaks | done |
| GSY-05 | Frame doubling: `NVIDIA default`, `Only when needed (less flicker)` (0x80010055). Value `vrrFrameSplitBehavior`. | core/gsync.cpp | done |
| GSY-06 | Frame smoothing: `On (NVIDIA default)`, `Off` (0). Value `enableVrrFrameSmoothing`. | core/gsync.cpp | done |
| GSY-07 | Smoothing limit: 3 ms (default), 1, 2, 5, 8 ms. Value `vrrDeflickerMaxUs`. | core/gsync.cpp | done |
| GSY-08 | Smoothing strength: 50% (default), 25, 75, 100%. Value `vrrMonAdj`. | core/gsync.cpp | done |
| GSY-09 | Cursor refresh rate: 30 per second (default), 10, 15, 20, 60. Value `minVrrCursorFPS`. | core/gsync.cpp | done |
| GSY-10 | Smoothing limit and strength are indented and off while smoothing is off; all lists are off without an NVIDIA card. | SyncGsyncControls main.cpp:9013 | done |
| GSY-11 | A value set by hand that is not in the list shows as an empty choice. | core GsyncChoiceFor | done |
| GSY-12 | Choosing writes the value at once (the default removes it), notes the choice and time, marks "pending". | ApplyGsyncChoice main.cpp:9050 | done |
| GSY-13 | Status: `Your display: <n> Hz, G-SYNC from <min> Hz (Settings > Display).` and the FPS where frame doubling starts by default, with "Only when needed", and with an own value. | GsyncStatusText main.cpp:8935 | done |
| GSY-14 | Status: choices missing from the driver: `Apply again puts them back.` | GsyncMissing main.cpp:8893 | done |
| GSY-15 | Status: `Saved. To use it now, click Restart graphics driver below, or restart Windows.` Cleared by a Windows restart 1 minute or more after the change. | main.cpp:8885, main.cpp:8956 | done |
| GSY-16 | Status: `Also changed outside Flatline: <name> = <value> (<meaning>).` for the nine watched values. | GsyncWatchedValues main.cpp:8872 | done |
| GSY-17 | Status without a card: `No NVIDIA graphics card found. These settings need one.`; before reading: `Reading the driver settings…`. | main.cpp:8936 | done |
| GSY-18 | `Apply again`: writes every chosen value the driver lost. | ApplyGsyncAgain main.cpp:9067 | done |
| GSY-19 | `Restore NVIDIA defaults`: removes the five values; enabled when something is set or a backup exists. | RestoreGsyncDefaults main.cpp:9081, main.cpp:9030 | done |
| GSY-20 | `Restart graphics driver`: asks first, disables and enables the NVIDIA adapter, then starts a fresh Flatline with `--after-driver-restart`. | RestartGraphicsDriver main.cpp:9097, nvidia_vrr.cpp RestartAdapters | done |
| GSY-21 | Restart failed: the error plus `Restart Windows instead to apply the settings.`; or Windows needs a restart to finish. | main.cpp:9118 | done |
| GSY-22 | Vulkan/OpenGL present method: status line; the check box shows while the value isn't "Prefer layered on DXGI swapchain" or while Flatline's change is in place. | SyncPresentControls main.cpp:8973, PresentToggleShown main.cpp:8989 | done |
| GSY-23 | Checking sets it in the base NVIDIA profile after noting the old value; unchecking puts it back. Disabled while busy. | TogglePresentMethod main.cpp:8995 | done |
| GSY-24 | Frame doubling advice for a cap uses the game's display rate, else the main display's. | GsyncDisplayHz main.cpp:8914, GsyncCapAdvice main.cpp:8923 | done |
| GSY-25 | Layout: hint, five label and list rows (under each other on a tiny window), status, `Apply again` only when choices are missing, `Restart graphics driver`, then apart `Restore NVIDIA defaults`. | LayoutGsyncPage main.cpp:10138 | done |
| GSY-26 | Groups below, each under a line: the Vulkan/OpenGL present method, then Apps that flicker. | main.cpp:10193, main.cpp:10209 | done |
| GSY-27 | Apps that flicker: hint, one check box per app, `Add` and `Remove` buttons (Remove only when an added app can go), status line. Stable: NVIDIA only. | main.cpp:10216 | done |
| GSY-28 | With an AMD or Intel card the tab shows only its two texts: what this is and what the driver says. | main.cpp:10148 | done |
| GSY-29 | Built-in list of apps that flicker: Xbox app, Microsoft Edge, Google Chrome, Discord. Added apps and apps already fixed in the driver follow; 24 at most. | kCommonFlickerApps main.cpp:12595, MakeFlickerList main.cpp:12615 | done |
| GSY-30 | A check means "Monitor Technology: Fixed Refresh" is set in that app's NVIDIA profile; the driver backup file is the list of what is set. | ReadFlickerApps main.cpp:12700 | done |
| GSY-31 | Names: the known name, else the exe name without `.exe` and with a capital. | FlickerAppName main.cpp:12607 | done |
| GSY-32 | Status: `No apps are set to fixed refresh.` or `Fixed refresh is on for: <names>.`; under it `Saving to the NVIDIA driver…` or the last result. | FlickerStatusText main.cpp:12635 | done |
| GSY-33 | Results: `Done. Restart <app> to apply it.`, `G-SYNC is back on. Restart <app> to apply it.`, or the driver's error. | HandleFlickerResult main.cpp:12776 | done |
| GSY-34 | Without NVIDIA: `Needs an NVIDIA graphics card and driver.`; boxes and buttons are off. | main.cpp:12636, main.cpp:12660 | done |
| GSY-35 | A click on the button that closes its own menu doesn't open it again. | NoteFlickerMenuClosed main.cpp:12801 | done |
| GSY-36 | Add menu: `Open apps:` (windowed apps not on the list yet, up to 40, without Explorer and app frames) or `No other apps are open`, and `Browse for a program…`. | AddFlickerApp main.cpp:12807 | done |
| GSY-37 | An added app is fixed at once, unless it has a game rule: then it is added unchecked with a note that G-SYNC off can cause tearing. | main.cpp:12869 | done |
| GSY-38 | Remove menu: `Remove from the list:` with every app, and `Restore built-in apps` when some are hidden. | PickFlickerAppToRemove main.cpp:12902 | done |
| GSY-39 | Removing gives the app G-SYNC back first; a built-in one is only hidden. Status `<app> was removed from the list.` or `The built-in apps are back on the list.` | RemoveFlickerApp main.cpp:12877, RestoreFlickerBuiltIns main.cpp:12894 | done |

### Motion tab

| Id | What it does | Where in the old code | Status |
| --- | --- | --- | --- |
| MOT-01 | In the Stable edition the tab shows one text only: motion clarity is being tried out in the Experimental build, choices per game are kept, and how to try it (`Settings > About > Update channel > Experimental`). | MotionHintText main.cpp:10918, LayoutMotionPage main.cpp:11598 | left out |
| MOT-02 | Everything else on the tab is in section 12. | main.cpp:11607 | left out |

### HDR tab

| Id | What it does | Where in the old code | Status |
| --- | --- | --- | --- |
| HDR-01 | Game facts: name, its HDR signal (and whether that is a guess), who made it HDR, HDR mods and ReShade found, RTX HDR, Windows Auto HDR (global and per game). | HdrGameNow main.cpp:11761 | done |
| HDR-02 | Auto HDR is read once per game and when the tab opens. | main.cpp:11778, hdr_display.cpp | done |
| HDR-03 | The display is the one the game is on, else Flatline's own. | ReadHdrDisplay main.cpp:11789 | done |

**Fixes for HDR games**

| Id | What it does | Where in the old code | Status |
| --- | --- | --- | --- |
| HDR-04 | Main box is on with a game known; its other controls only while the box is checked. Saved per game. | SyncHdrFixControls main.cpp:11913, SaveHdrFixRule main.cpp:11881 | done |
| HDR-05 | Heading `Fixes for HDR games` with a hint; main box `Fix this game's HDR`. | main.cpp:13837 | done |
| HDR-06 | Boxes `Deeper blacks (gamma 2.2)`, `Fit highlights to the display`, `Split screen: left half without the fixes`. | main.cpp:13840, main.cpp:13851 | done |
| HDR-07 | `Overall brightness` slider 50 to 200%, step 5. | main.cpp:13849 | done |
| HDR-08 | `Game's peak brightness` list: `No setting in the game (10,000 nits)`, `Same as this display (<n> nits)`, 400, 500, 600, 700, 800, 1,000, 1,200, 1,500, 2,000, 4,000 nits. Only with tone mapping. | FillHdrGamePeaks main.cpp:11837 | done |
| HDR-09 | `Brightest highlights` slider, step 50: 200 nits to the display's peak (800 when unknown); a value above the display's peak is shown at its peak. | main.cpp:11929 | done |
| HDR-10 | Info line: highlights already fit; are fitted under the display's peak; or under the lower value, plus a tip about the game's own setting. | main.cpp:11938 | done |
| HDR-11 | White reference 203 nits. The peak "as the display reports it" is sent as -1. | HdrFixRequestNow main.cpp:11856 | done |
| HDR-12 | Split screen isn't saved. | g_hdrFixCompare main.cpp:11875 | done |
| HDR-13 | Status: no game; off; on and waiting for the game; anti-cheat; couldn't load; `Starting…`; restart the game (older DLL, or a Vulkan game started first); running; not an HDR game (why); not available; couldn't draw. | HdrFixStatusText main.cpp:11893 | done |
| HDR-14 | With RenoDX or Luma in the game the status adds that the fixes may be too much. | main.cpp:11954 | done |

**Make this game HDR**

| Id | What it does | Where in the old code | Status |
| --- | --- | --- | --- |
| HDR-15 | SDR white comes from Windows' SDR content brightness (200 nits when unknown). | SdrWhiteNits main.cpp:11965 | done |
| HDR-16 | Highlights Off: the SDR picture at paper white with gamma 2.2, no stretch and no bright-scene limit. | main.cpp:11974 | done |
| HDR-17 | Peak: the chosen one or the display's; bright scenes are held within the display's full-screen brightness when the limit is on. | main.cpp:11982, core SdrHdrBudgetNits | done |
| HDR-18 | Heading `SDR games in HDR` with a hint; main box `Make this game HDR`. | main.cpp:13854 | done |
| HDR-19 | Main box: `ConfirmLoad` asks before it is turned on; loads Flatline's part into the game, also at game start from then on. | ToggleHdrRule main.cpp:12010, SaveSdrHdrRule main.cpp:11996 | done |
| HDR-20 | Controls: `Highlights` list (`Off (SDR brightness)`, `Brighter highlights`, `Brighter highlights and colors`), `Brightest highlights` slider, `Limit bright scenes`, `Lighter shadows (sRGB curve)`. With Highlights Off the peak and the limit are off. | SyncSdrHdrControls main.cpp:12062 | done |
| HDR-21 | Peak slider: 200 nits to the display's peak, step 50, default 500. | main.cpp:12076 | done |
| HDR-22 | Info: white stays at Windows' SDR brightness (<n> nits), only the brightest parts go up; or highlights are off. | main.cpp:12085 | done |
| HDR-23 | Status: no game; off; waiting for the game; anti-cheat; couldn't load; `Starting…`; restart (older DLL); on; waiting for the picture; the game has its own HDR; not available (API, format, vkd3d, DXVK); off because of Frame Generation, Special K, an HDR mod, Phosphor, ReShade or another wrapper; turn on Windows HDR; HDR came on late; failed. | SdrHdrStatusText main.cpp:12017 | done |
| HDR-24 | RTX HDR or Windows Auto HDR on as well: the status says to turn one off. | main.cpp:12057 | done |

**Display, game and mods**

| Id | What it does | Where in the old code | Status |
| --- | --- | --- | --- |
| HDR-25 | Page order: intro, warnings, display (summary, notes, calibration and Windows settings buttons), this game (summary, notes), fixes, make HDR, ReShade preset, HDR mods. Empty texts take no room. | LayoutHdrPage main.cpp:12282 | done |
| HDR-26 | `Get Windows HDR Calibration…` or `Calibrate again…`: only while the display's HDR is on. | main.cpp:12110 | done |
| HDR-27 | `Windows HDR settings…` opens Windows' settings. | c.hdrWindowsSettings main.cpp:12304 | done |
| HDR-28 | Summaries, warnings and notes about display and game. | core/hdr.cpp HdrDisplaySummary, HdrGameSummary, HdrNotes | done |
| HDR-29 | `Find HDR mods` (`Looking…` while busy): reads the RenoDX and Luma lists from GitHub on click, once per run of Flatline; needs a game. | FindHdrMods main.cpp:12211, URLs main.cpp:11713 | done |
| HDR-30 | Games are matched by window title, file name and install folder. | HdrGameNames main.cpp:11738, core MatchHdrMods | done |
| HDR-31 | Up to 3 result buttons open the mod's page: `RenoDX: <name>`, `Luma: <name>`, with group and `, in progress`; 90 characters at most. | HdrModLabel main.cpp:11799, main.cpp:12153 | done: up to 6 buttons |
| HDR-32 | Nothing found: buttons to open both lists; for Unity and Unreal games also RenoDX's engine mod. | main.cpp:12135, HdrGameEngine main.cpp:11748 | done |
| HDR-33 | Warnings from the lists (online bans, anti-cheat) are shown as text. | main.cpp:12122 | done |
| HDR-34 | Results and messages are cleared when another game takes over. | main.cpp:12113 | done |
| HDR-35 | Lists unreadable: `The mod lists couldn't be read.` with the reason and `Try again later.` | OnHdrModsRead main.cpp:12237 | done |
| HDR-36 | `Import a ReShade preset…` (needs a game): opens an .ini file, first in the game's folder, reads 1 MB at most, never writes it. | ImportReShadePresetFile main.cpp:12158 | done: the picker opens where Windows was last |
| HDR-37 | Import message: what was imported for which game, one line per setting, what has no match, or why nothing was imported. | main.cpp:12185, core/reshade_preset.cpp | done |
| HDR-38 | An import that would turn a loading feature on asks first. | main.cpp:12189 | done |
| HDR-39 | Once a second while the tab shows, texts follow the game; the display is read again when the game starts or closes. | HdrTick main.cpp:12254 | done |

### Settings tab

| Id | What it does | Where in the old code | Status |
| --- | --- | --- | --- |
| OPT-01 | Sections in order: General, Shortcuts, Display, Detection, Reports, Limiter, GPU power, About. Each heading opens and closes its section (open state is saved). The Experimental section is not in the Stable edition. | LayoutSettingsPage main.cpp:9857, titles main.cpp:240 | done: sections start closed |

**General**

| Id | What it does | Where in the old code | Status |
| --- | --- | --- | --- |
| OPT-02 | `Theme`: `Dark`, `Light`, `Match Windows` (wraps under the label when narrow). | main.cpp:9884 | done |
| OPT-03 | `Text size`: slider with 5 stops (70, 85, 100, 125, 150%) and its value. | main.cpp:9895 | done |
| OPT-04 | `Reset window size`: back to the size for the text size. | main.cpp:9904 | left out: the window opens at its default size every time |
| OPT-05 | `Keep running in the tray when closed`. | c.closeToTray main.cpp:9906 | done |
| OPT-06 | `Start with Windows`. | c.startWithWindows main.cpp:9908 | done |
| OPT-07 | A text says where settings, data and profiles are kept. | c.storageInfo main.cpp:9911 | done |
| OPT-08 | `Settings copy` list: `None`, `AppData (recommended)`, `A folder I choose…`; portable copies only. | main.cpp:9914 | done: a button that asks |
| OPT-09 | Buttons `Open profiles folder` and `Restore from a folder…`; `Uninstall Flatline` on a row of its own. | main.cpp:9927 | done: Import settings instead of Restore |

**Shortcuts**

| Id | What it does | Where in the old code | Status |
| --- | --- | --- | --- |
| OPT-10 | `Overlay`, `Not a game`, `Report`: shortcut fields; then `Report action`. | main.cpp:9936 | done |
| OPT-11 | `Report action`: `Copy`, `Save to folder`, `Copy and save`. | main.cpp:9939 | done |
| OPT-12 | `In-game shortcuts for the cap and pacing`: check box; when on, 4 fields: Cap up, Cap down, Cap on and off, Pacing. | main.cpp:9942 | done |

**Display**

| Id | What it does | Where in the old code | Status |
| --- | --- | --- | --- |
| OPT-13 | `VRR minimum`: slider 30 to 90 Hz with its value; hint `Bottom of your screen's VRR range (48 Hz is typical for HDMI TVs).`, what happens below it, and which tab deals with it. | main.cpp:9950 | done |

**Detection**

| Id | What it does | Where in the old code | Status |
| --- | --- | --- | --- |
| OPT-14 | `Render scale` list: `Off`, 33, 50, 58, 67, 77, 100%; another saved value gets its own entry. | main.cpp:9965 | done |
| OPT-15 | `Never treat as games`: text field of 3 lines with a hint, `See built-in list…`, `Add app…`. | main.cpp:9987 | done |
| OPT-16 | `Always treat as games`: text field of 2 lines with a hint, `Add app…`. | main.cpp:9988 | done |

**Reports**

| Id | What it does | Where in the old code | Status |
| --- | --- | --- | --- |
| OPT-17 | `Folder` with the path, `Change`, `Open folder`, `Delete all reports`. | main.cpp:9991 | done |

**Limiter**

| Id | What it does | Where in the old code | Status |
| --- | --- | --- | --- |
| OPT-18 | `Cap new games at the recommended rate` check box. | main.cpp:13667 | done |
| OPT-19 | `Cut extra lag when the GPU is maxed out` check box (Low latency pacing only). | main.cpp:13668 | done |
| OPT-20 | `Anti-cheat` list: `Driver cap`, `Game's own limiter`. | main.cpp:13671 | done |
| OPT-21 | Hint: driver caps stay in each game's NVIDIA profile after Flatline closes, until Off is picked or they are removed here; then `Remove all Flatline caps`. | main.cpp:13673 | done |

**GPU power**

| Id | What it does | Where in the old code | Status |
| --- | --- | --- | --- |
| OPT-22 | `Yellow from`, `Red from` (colors on the overlay) and `Alert at` <W> `after` <s>; `Off` or watts from kPowerAlertValues. | main.cpp:13676, main.cpp:10043 | done |
| OPT-23 | `Alert in the overlay`, `Alert sound` check boxes. | main.cpp:13699 | done |
| OPT-24 | `Lower FPS cap to` <fps> after <delay>; `Close the game` after <delay>, `Close countdown` `Off` or seconds. | main.cpp:13701 to main.cpp:13714 | done |
| OPT-25 | All of it is off (gray) while the alert level is off; each safeguard's own lists only work while its box is checked. | main.cpp:10017 | done |
| OPT-26 | "after <delay>" moves to a line of its own when the row is too narrow. | main.cpp:10035 | done |
| OPT-27 | A hint line below says what the PC reports. | PowerHintText main.cpp:10016 | done |

**About**

| Id | What it does | Where in the old code | Status |
| --- | --- | --- | --- |
| ABT-01 | Order: version and license text, support link, `Send feedback` link, `Update channel` list, startup check box, `Check for updates`, license and admin buttons, status line, credits. | main.cpp:10093 | done |
| ABT-02 | Credits text: third-party code and ideas with their licenses, trademark note, where the license files are. | AboutCredits main.cpp:9157 | done |
| ABT-03 | Admin rights box: `Why Flatline asks for administrator rights`: event trace, limiter in the game, NVIDIA settings, the startup task; what Flatline does not do; `What works without them`: nothing. | ShowAdminReasons main.cpp:9842, kAdminReasons main.cpp:9827 | done |
| ABT-04 | Text: title with version, `Developed by EeK9X`, `License: GPL-3.0 · © 2026 EeK9X`. | main.cpp:13728 | done |
| ABT-05 | Links: `Support me on Ko-fi: ko-fi.com/eek9x` and `Send feedback` (opens a new GitHub issue with Flatline and Windows versions filled in). | main.cpp:4449, main.cpp:13729 | done |
| ABT-06 | Boxes and buttons: `Update channel` (`Stable`, `Experimental`), `Check at startup`, `Check for updates`, `View license`, `Why administrator rights?`. | main.cpp:13733 | done: one channel |

### Tooltips

Exact texts; ` / ` marks a new line. Control: text.

| Id | What it does | Where in the old code | Status |
| --- | --- | --- | --- |
| TIP-01 | Pause: Pause measuring and the overlay. Caps stay on. | main.cpp:13887 | done |
| TIP-02 | Limiter Recommended: Just under your top refresh rate (138 fps at 144 Hz). / NVIDIA's formula, the same one Reflex uses. | main.cpp:13889 | done |
| TIP-03 | Limiter Manual: Your own cap. | main.cpp:13890 | done |
| TIP-04 | Pacing Smooth: Most even motion: / • Frame times stay flat and steady. / • Adds a little input lag. / • Best for slower or story games. | main.cpp:13891 | done |
| TIP-05 | Pacing Low latency: Fastest response to your input: / • Works much like NVIDIA Reflex, on any GPU. / • Cuts lag most when the GPU is maxed out. / • Costs a few % fps when it does. | main.cpp:13892 | done |
| TIP-06 | Method Flatline: Flatline's own limiter, loaded into the game. Changes apply at once. / Not for anti-cheat games: Settings > Limiter decides what they use. | main.cpp:13897 | done |
| TIP-07 | Method Game: Flatline sets no cap: set the target in the game's own settings. / Flatline checks that the game holds it. / Switching back restores Flatline's cap. | main.cpp:13901 | done |
| TIP-08 | Support link: Opens ko-fi.com/eek9x in your browser. | main.cpp:13902 | done |
| TIP-09 | Send feedback: Opens a new GitHub issue in your browser, with your Flatline and Windows versions filled in. / Nothing is sent until you submit it there. | main.cpp:13903 | done |
| TIP-10 | Not a game: Stop treating this app as a game: no overlay, no measuring, no cap. / Also with your Not a game shortcut. / Undo in Settings > Detection. | main.cpp:13904 | done |
| TIP-11 | Cap slider: Drag to set your own cap. Switches Limiter to Manual. | main.cpp:13905 | done |
| TIP-12 | Cap value: In Manual, click to type a cap. | main.cpp:13906 | done |
| TIP-13 | Export report: Copy or save a text report. | main.cpp:13907 | done |
| TIP-14 | Deeper blacks (gamma 2.2): Many HDR games show dark scenes gray on OLED TVs. / This gives shadows the depth they have in SDR. / Uses the HDR standard white (203 nits). | main.cpp:13912 | done |
| TIP-15 | Fit highlights to the display: For games that send brighter highlights than your display shows. / Keeps detail in the sky, lights and the sun instead of a flat white. | main.cpp:13913 | done |
| TIP-16 | Overall brightness: The whole picture brighter or darker. / Use the game's own HDR brightness first when it has one. | main.cpp:13914 | done |
| TIP-17 | Game's peak brightness: The peak brightness set in the game's own HDR menu. / When it already fits your display, Flatline leaves the highlights as they are. | main.cpp:13915 | done |
| TIP-18 | Limit bright scenes: Keeps mostly bright screens, such as snow or menus, from getting too bright as a whole. / Easier on an OLED, which would dim them anyway. | main.cpp:13916 | done |
| TIP-19 | Import a ReShade preset…: Reads a ReShade preset (.ini), for example ReShadePreset.ini in the game's folder. / Only AdvancedAutoHDR and RenoFX HDR Toolkit settings are used. | main.cpp:13917 | done |
| TIP-20 | Lighter shadows (sRGB curve): For games made for the sRGB curve: dark areas a little lighter. / Off: gamma 2.2, which most games are made for. | main.cpp:13918 | done |
| TIP-21 | Highlights: Off (SDR brightness): fixes the washed-out look Windows gives SDR games in HDR, with no extra brightness. / Brighter highlights: the brightest parts go up to Brightest highlights. / Brighter highlights and colors: bright reds and blues glow too. | main.cpp:13919 | done |
| TIP-22 | Check other apps: Look for other frame limiters and overlays around the game, and how to fix any that get in the way. | main.cpp:13926 | done |
| TIP-23 | Reset to defaults: Restore the default items and appearance. / The corner stays. | main.cpp:13927 | done |
| TIP-24 | Group box GPU: All except power and voltage. | main.cpp:13932 | done |
| TIP-25 | Item GpuPower: Can cause stutter on some drivers. | main.cpp:13933 | done |
| TIP-26 | Item GpuVoltage: Can cause stutter on some drivers. | main.cpp:13934 | done |
| TIP-27 | Item CpuTemp: Motherboard sensor. Often not the CPU core temperature. | main.cpp:13935 | done |
| TIP-28 | Item Latency: Latency rows: Automatic, or the readings you tick under Latency shows. | main.cpp:13941 | done |
| TIP-29 | Measure input (for PC latency, input and click lag): Needed only for PC latency, input lag and click lag. / Render lag and display wait (and Automatic's render lag) work without it. | main.cpp:13942 | done |
| TIP-30 | Colors: Original: Flatline's first look, slate gray with a blue graph (Classic only). / Mono: grays only, no color except amber and red warnings. | main.cpp:13943 | done |
| TIP-31 | Titles: Automatic shows: / • GPU and CPU in one column. / • The model name in two columns. / • Both in Tiles. | main.cpp:13944 | done |
| TIP-32 | Latency shows, Automatic: One row with the best reading available: / • PC latency in Reflex games. / • Else input lag, while you move the mouse. / • Else render lag (always available). | main.cpp:13945 | done |
| TIP-33 | Measure input lag (uses a little CPU): Measures input lag, click lag and NVIDIA's PC latency. / Off by default: Windows' mouse events cost a little CPU while the mouse moves. | main.cpp:13955 | done |
| TIP-34 | Record before: Records 10 s of play without the overlay or filter, starting when the game is in front. | main.cpp:13956 | done |
| TIP-35 | Record after: Records 10 s of play with the overlay or filter, starting when the game is in front. | main.cpp:13957 | done |
| TIP-36 | Clear results: Empties both sides of the comparison. | main.cpp:13958 | done |
| TIP-37 | Item CpuUsage: Whole CPU. | main.cpp:13959 | done |
| TIP-38 | Group box CPU: All CPU items. | main.cpp:13960 | done |
| TIP-39 | Item Warnings: Lower display mode, window size mismatch, anti-cheat, RTSS and similar tools. | main.cpp:13961 | done |
| TIP-40 | Item Notices: Shows briefly after a report is saved. | main.cpp:13962 | done |
| TIP-41 | Margin: Distance from the screen edge. | main.cpp:13964 | done |
| TIP-42 | Game name: Choose the app the limiter controls. | main.cpp:13965 | done |
| TIP-43 | Cap new games at the recommended rate: Games without their own setting start at NVIDIA recommended. | main.cpp:13966 | done |
| TIP-44 | Let the NVIDIA driver pace Low latency: The NVIDIA driver caps the frame rate and starts each frame just in time, as RTSS's NVIDIA Reflex mode does. / • One setting for all your games with Low latency pacing. / • For 64-bit DirectX 11 and 12 games. One with NVIDIA Reflex of its own is left alone: turn it on in the game instead. / • Nothing is saved in the driver: unchecking it or closing the game ends it. | main.cpp:13975 | done |
| TIP-45 | Cut extra lag when the GPU is maxed out: Low latency pacing only. / Frames no longer wait in line for the GPU, so your input shows up sooner. / • Costs a few % fps. / • Can rarely cause small stutters. | main.cpp:13979 | done |
| TIP-46 | Yellow from: Overlay POWER value turns yellow at or above this. Color only, no alert. | main.cpp:13980 | done |
| TIP-47 | Red from: Overlay POWER value turns red at or above this. Color only, no alert. | main.cpp:13981 | done |
| TIP-48 | Alert delay: How long power must stay at or above the alert first. | main.cpp:13982 | done |
| TIP-49 | Cap delay: How long power must stay at or above the alert first. | main.cpp:13983 | done |
| TIP-50 | Close delay: How long power must stay at or above the alert before the countdown starts. | main.cpp:13984 | done |
| TIP-51 | Close countdown: Warning in the overlay after the delay, before the game is asked to close. / The overlay shortcut cancels it. | main.cpp:13985 | done |
| TIP-52 | Alert in the overlay: Red line in the overlay while power is over the alert. | main.cpp:13986 | done |
| TIP-53 | Alert at: Starts the alert and the safeguards below. / Reads power even if POWER is hidden, which can cause stutter on some drivers. | main.cpp:13987 | done |
| TIP-54 | Alert sound: Plays the Windows warning sound once when the alert starts. | main.cpp:13988 | done |
| TIP-55 | Lower FPS cap to: Caps the game until it exits. / Needs the frame limiter on for this game. | main.cpp:13989 | done |
| TIP-56 | Close the game: Asks the game to close. Unsaved progress may be lost. | main.cpp:13990 | done |
| TIP-57 | Start with Windows: Opens Flatline in the tray when you sign in to Windows. | main.cpp:13991 | done |
| TIP-58 | Check at startup: On (the default): about 10 seconds after Flatline starts, it looks once for a newer version, at most once a day. It only tells you here and on the tray icon; nothing is downloaded or installed until you click Check for updates. / It contacts GitHub (one small file), so GitHub sees your IP address. Nothing else is sent, and nothing runs between starts. / Off: Flatline never looks by itself. | main.cpp:13992 | done |
| TIP-59 | Text size: Size of Flatline's text and window, from 70% to 150% (100% is the default). / Flatline always opens at this size. / Dragging the window's width or corner also resizes everything, until you close Flatline. | main.cpp:13993 | done |
| TIP-60 | Reset window size: Puts the window back to its default size for your text size, after you dragged its edges or corner. | main.cpp:13994 | left out: no such button |
| TIP-61 | Open profiles folder: App settings and one file per game. | main.cpp:13995 | done |
| TIP-62 | Settings copy: A copy of your settings and per-game caps outside this folder, updated on every change. / It survives deleting the folder, and the next Flatline offers to restore it. | main.cpp:13996 | done |
| TIP-63 | Restore from a folder…: Load settings and per-game caps from a kept copy (a folder with Flatline.ini). | main.cpp:13997 | done |
| TIP-64 | Uninstall Flatline: Removes Flatline and everything it wrote. / Asks first about your settings, reports and driver caps. | main.cpp:13998 | done |
| TIP-65 | Layout One column: One list. | main.cpp:13999 | done |
| TIP-66 | Layout Two columns: GPU and CPU side by side. | main.cpp:14000 | done |
| TIP-67 | Background: Background opacity. | main.cpp:14001 | done |
| TIP-68 | Verify: Compare with PresentMon for 60 s. | main.cpp:14003 | done |
| TIP-69 | Export CSV: Save every frame to a CSV file. | main.cpp:14004 | done |
| TIP-70 | Session log: Open the session log folder. | main.cpp:14005 | done |
| TIP-71 | New session: Log this session and start a new one. | main.cpp:14006 | done |
| TIP-72 | Overlay shortcut: Works while a game is in front; in other apps the keys stay theirs. / Click, then press keys. Backspace clears. | main.cpp:14007 | done |
| TIP-73 | Report shortcut: Click, then press keys. Backspace clears. | main.cpp:14008 | done |
| TIP-74 | In-game shortcuts for the cap and pacing: Change this game's cap and pacing without leaving the game; the overlay says what changed. / Works while a game is in front; in other apps the keys stay theirs. / Unchecking it frees the keys. | main.cpp:14009 | done |
| TIP-75 | Report action: What the report shortcut does. | main.cpp:14016 | done |
| TIP-76 | Not a game shortcut: Stops treating the app in front as a game, or undoes it. / Click, then press keys. Backspace clears. | main.cpp:14017 | done |
| TIP-77 | Render scale: Used for the render size when the game doesn't report it. | main.cpp:14019 | done |
| TIP-78 | Report folder: Where reports are saved. | main.cpp:14020 | done |
| TIP-79 | FPS number: Large: Larger FPS number in one column. | main.cpp:14021 | done |
| TIP-80 | Compact rows: Pairs share a line when they fit. | main.cpp:14022 | done |
| TIP-81 | Remove all Flatline caps: Restore every NVIDIA profile Flatline changed. | main.cpp:14024 | done |
| TIP-82 | Restart graphics driver…: The driver reads these settings when it starts. / Restarting it applies them without restarting Windows. | main.cpp:14029 | done |
| TIP-83 | Prefer layered on DXGI swapchain: Sets the NVIDIA global Vulkan/OpenGL present method for all games. / Unchecking it or uninstalling Flatline puts back what was there before. / Applies the next time each game starts. | main.cpp:14032 | done |
| TIP-84 | Apply again: Write your G-SYNC choices to the driver again. | main.cpp:14033 | done |
| TIP-85 | Restore NVIDIA defaults: Remove Flatline's G-SYNC changes so the driver uses NVIDIA's own values. / Doesn't change Apps that flicker: uncheck an app there. | main.cpp:14034 | done |
| TIP-86 | Add an app…: Pick an open app or a program on disk to add to the list and fix. | main.cpp:14035 | done |
| TIP-87 | Remove an app…: Take an app off the list. If it was checked, it gets G-SYNC back. / The built-in apps can come back with Restore built-in apps in this menu. | main.cpp:14037 | done |
| TIP-88 | Method Driver: `NVIDIA driver cap. Safe with anti-cheat. / Applies on the next game start.`, or `Needs an NVIDIA graphics card. Flatline's own limiter works on any card.` | main.cpp:13898 | done |
| TIP-89 | Limiter status line: its tooltip changes with the status. | main.cpp:13886, UpdateLimiterUi main.cpp:8321 | done |
| TIP-90 | Presets: `FPS only.`, `FPS, 1% low, frame time and graph.`, `Standard plus GPU, CPU and time.` | main.cpp:13929 | done |
| TIP-91 | Item Real FPS: depends on what can make generated frames here. | FrameGenTip main.cpp:13938 | done |
| TIP-92 | PC latency box: depends on Reflex in the game. Other latency boxes and table rows: core texts. | PcLatencyTip main.cpp:13949, core LatencyMetricTip | done |
| TIP-93 | Graph span: `Graph history.` Drag handles: `Drag to move, or Alt+Up and Alt+Down.` | main.cpp:14002, main.cpp:14023 | done |
| TIP-94 | In-game shortcut fields: `Raises this game's cap by 1 fps. Hold to keep going.`, `Lowers …`, `Turns this game's cap off, and back on at the same number.`, `Switches this game between Smooth and Low latency pacing.`, each with `Click, then press keys. Backspace clears.` | main.cpp:14011 | done |
| TIP-95 | Anti-cheat list: `What games with anti-cheat use (Flatline's own limiter can't load into them):` and one line per choice. | main.cpp:14018 | done |
| TIP-96 | G-SYNC lists and labels: a tip per value from core. Present method header and status: the core tip. | main.cpp:14025, main.cpp:14030, core/gsync.cpp | done |
| TIP-97 | Boxes under Apps that flicker: G-SYNC goes off for apps like the Xbox app and Chromium apps; applies the next time the app starts. | kFlickerTip main.cpp:12599 | done |

## 6. Dialogs

All dialogs are drawn by the app (`themed_dialog.cpp`) in its theme, with a heading, short text, bullet lines and an optional "details" link.

| Id | What it does | Where in the old code | Status |
| --- | --- | --- | --- |
| DLG-01 | `Flatline — Shortcut unavailable`: "That overlay shortcut is already used by another application. Pick another one." OK. | RegisterConfiguredHotkey main.cpp:4256 | done |
| DLG-02 | `Flatline — Shortcut unavailable` for an in-game shortcut: names the shortcut and keys, "is invalid or already used by another application", examples; at most one per registration round. | RegisterInGameKey main.cpp:4864 | done |
| DLG-03 | `Flatline` / "Apps Flatline always skips": the built-in list plus how to measure one anyway. Close. | ShowBuiltInList main.cpp:5390 | done |
| DLG-04 | File pickers `Never treat this app as a game` and `Always treat this app as a game` (.exe). | BrowseListedProcess main.cpp:5349 | done |
| DLG-05 | Result box (shared): heading, short text, file paths under "See details" / "Hide details", optional action button, Close. | ShowResultDialog main.cpp:5669 | done |
| DLG-06 | `Flatline vs PresentMon`: the comparison result, button `Open folder`; warning icon when different. | ShowPendingVerificationReport main.cpp:5694 | done |
| DLG-07 | Verify messages: already in progress; play a few seconds first; PresentMon.exe not found next to Flatline.exe (unzip the whole download); could not be started (error number). | StartVerification main.cpp:5767 | done |
| DLG-08 | Export messages: no frames to export yet; the file could not be created. | ExportFramesCsv main.cpp:5810 | done |
| DLG-09 | `Start a game first`: Check other apps without a game. OK. | ShowOverlayCheck main.cpp:6324 | done |
| DLG-10 | Check other apps: heading by result (one app limits too, several do, an overlay may add delay, nothing else limits), lists `Needs fixing:`, `Might add delay:`, `Fine to keep:`, and a line when anti-cheat blocks looking inside the game. | ShowOverlayCheck main.cpp:6338 | done |
| DLG-11 | Its buttons: `Quit <tools> for me` (only tools Flatline may close; ends their processes) and `Done`. Steps under `Show me how to fix it myself` / `Hide steps`, open by themselves when there is no Quit button. | main.cpp:6374, CloseConflictingTools main.cpp:6304 | done |
| DLG-12 | "Couldn't close <tool>. Close it from its tray icon." | main.cpp:6312 | done |
| DLG-13 | `Use Flatline's limiter for single-player games only`: shown once (first start, or first pick of the method). `Use Flatline's limiter`, or `Use the driver cap` (`Don't use it` without NVIDIA). | ConfirmLiveLimiter main.cpp:7225 | done |
| DLG-14 | `<anti-cheat> found in <exe>` (warning icon): `Driver cap`, `Game's limiter`, `Flatline anyway` (`Keep Flatline's` when already chosen); one line on each. Saved per game. | ShowAntiCheatChoice main.cpp:7308 | done |
| DLG-15 | `Remove all Flatline caps?`: profiles go back, the limiter turns Off for every game with a rule, a running game keeps its driver cap until restarted. `Remove caps`, Cancel (default). | RestoreDriverSettings main.cpp:7518 | done |
| DLG-16 | `Restart the graphics driver now?` (warning icon): screens go black, games can crash, Flatline reopens; names a running game to close first. `Restart the driver`, Cancel (default). | RestartGraphicsDriver main.cpp:9097 | done |
| DLG-17 | `Switch to Experimental builds?` (warning icon): `Use Experimental`, `Stay on Stable` (default). | ChangeUpdateChannel main.cpp:9374 | left out: one channel |
| DLG-18 | `Flatline updates` dialogs: newer, switch, go back, up to date, error, not installed, updated. See section 9. | main.cpp:9283 to main.cpp:9444 | done |
| DLG-19 | `<feature> can't be used in this game` (OK), `<feature> isn't safe with anti-cheat`, `<feature> loads into the game`: `Turn it on`, `Leave it off` (default); warning icon. | ConfirmLoad main.cpp:10616, LoadAskTexts main.cpp:10598 | done |
| DLG-20 | `Delete <n> reports (<size>)?`: `This can't be undone.` `Delete`, Cancel (default). | DeleteAllReports main.cpp:14689 | done |
| DLG-21 | `Move Flatline to Program Files?` (Start with Windows from an open folder): `Move Flatline and turn it on (recommended)`, `Turn it on without moving`, Cancel; already on: `Move Flatline (recommended)`, `Leave it here`. | AskStartupPlace main.cpp:15204 | left out: says so and asks instead |
| DLG-22 | `Restore your earlier settings?`: `Restore my settings` (default), `Start fresh`. | OfferRestore main.cpp:14920 | done |
| DLG-23 | `Keep a copy of your settings outside this folder?`: three choices, `Continue`. | ChoosePortableStorage main.cpp:14966 | done |
| DLG-24 | Restore from a folder: no settings there; replace the current settings (OK, Cancel); couldn't be copied; a folder on another computer was left out. | RestoreSettingsFromFolder main.cpp:15031 | done: Import settings |
| DLG-25 | Report and Not a game shortcut refused: invalid or used by another app (with examples), or used by another Flatline shortcut. | main.cpp:14722, main.cpp:14741 | done |
| DLG-26 | A link that can't be opened: the address to open by hand. | OpenLink main.cpp:14334 | done |

## 7. The overlay (OSD) window

### What it shows

Items are 35 readings, each on or off, in five groups. A group with no rows is left out.

| Id | What it does | Where in the old code | Status |
| --- | --- | --- | --- |
| OSD-01 | GAME block: PROCESS (exe name), MODE (Windowed, Borderless, Likely exclusive, Unknown), DISPLAY size, REFRESH (`144 Hz`), WINDOW, PRESENT, RENDER, OUTPUT, UPSCALER, QUALITY, PRESET. A missing value shows `—`. | BuildOsdBlocks main.cpp:2404 | done |
| OSD-02 | RENDER adds ` (derived)` when worked out from the known render scale and ` native` when Flatline's DLL sees no upscaler pass. | main.cpp:2418 | done |
| OSD-03 | UPSCALER is name, version, ` (driver)` when the driver supplies DLSS, then ` · RR + FG`. QUALITY and PRESET rows show only when known. | main.cpp:2424 | done |
| OSD-04 | GPU block: USAGE %, TEMP °C, CLOCK MHz, FAN (RPM, else %), VRAM GB with 1 decimal, MEM CLOCK MHz, POWER W, VOLTAGE mV. | AddHardwareBlocks main.cpp:2211 | done |
| OSD-05 | No GPU readings: one USAGE row with the reason (`unavailable` when none is given). | main.cpp:2225 | done |
| OSD-06 | CPU block: USAGE %, MAX CORE %, CLOCK GHz with 2 decimals, RAM GB, GAME RAM GB, SYS TEMP °C. | main.cpp:2241 | done |
| OSD-07 | FRAMES block, in this order: FPS (last 0.5 s, whole number), REAL FPS and GENERATED, 1% LOW (last 10 s), FRAME TIME (1 decimal, ms), latency rows, API, PATH, CAP, FLAT %, FLICKER, graph. | main.cpp:2438 | done |
| OSD-08 | REAL FPS and GENERATED are left out when nothing in the game can generate frames; gray while no frames are generated; `—` when the game gives no way to tell. | main.cpp:2442 | done |
| OSD-09 | Latency, picked readings: one row each in the fixed order PC, input, click, render, present; the PC row is left out in a game without Reflex. | main.cpp:2453 | done |
| OSD-10 | Latency, automatic: PC latency, else input lag, else render lag; within a session the choice only moves up that list. | main.cpp:2464, core/latency.cpp OsdLatencyChoice | done |
| OSD-11 | API row from Flatline's DLL in the game when it runs, else from the game's loaded DLLs plus PresentMon's runtime (`DX12`, `Vulkan`, `DX11 (DXVK)`). | GameApiLabel main.cpp:2319, core/gpu_apis.cpp | done |
| OSD-12 | PATH shows the presentation grade in sentence case, in the grade's color. | main.cpp:2474 | done |
| OSD-13 | CAP shows the cap line, or `Off` in gray; color from the limiter state. | main.cpp:2479, LimiterCapLine | done |
| OSD-14 | FLICKER shows the risk name in the risk color. | main.cpp:2491 | done |
| OSD-15 | TIME: the clock in the user's Windows format, no seconds. | main.cpp:2396 | done |
| OSD-16 | Status block, top to bottom: short message (up to 16 lines, blue), report notice (`Report ...`, blue), the GPU power lines, then warnings. | main.cpp:2369 | done |
| OSD-17 | GPU power lines show whatever items are on: `⚠ GPU power <W> W, closing game in <n> s` (red), `⚠ GPU power high: <W> W` (red), `⚠ FPS capped to <fps> (GPU power)` (amber). | main.cpp:2377 | done |
| OSD-18 | Warnings (item on): `⚠ Lower display mode`, `⚠ Window size mismatch`, the anti-cheat notice, `⚠ <tool> running` for 15 s. | main.cpp:2388 | done |
| OSD-19 | POWER value turns amber or red from the two power levels. | main.cpp:2234, g_power | done |
| OSD-20 | GPU and CPU titles: type, type and model, model, or automatic (model in two columns; type in one column; both in Tiles). Short names (`RTX 4090`, `R7 9800X3D`). Vendor colors when on: NVIDIA 76B900, AMD F0464B, Intel 3D9BFF. | HwTitle main.cpp:2207, core/osd.cpp | done |
| OSD-21 | Blocks follow the user's group order; notices and time count as one group. | main.cpp:2496 | done |
| OSD-22 | Only one titled group left: its title is dropped. | main.cpp:2504 | done |
| OSD-23 | Motion clarity row: never in Stable (no box for it, no mode picked). The mask bit is still kept so the presets match. | main.cpp:2345, core/osd.cpp OsdTieMotion | done |

### Layout and drawing

| Id | What it does | Where in the old code | Status |
| --- | --- | --- | --- |
| OSD-24 | Classic, one column: notices and time on one card, then a card per group, labels left, values right. | LayoutOsd main.cpp:3098 | done |
| OSD-25 | Classic, two columns: needs both a GPU and a CPU block, else one column. GPU and CPU side by side (first in the group order goes left), FRAMES with a big FPS over two rows, 1% low and frame time beside it, the rest in a 2-wide grid, graph last. | main.cpp:3156 | done |
| OSD-26 | Compact rows merge pairs on one line: PROCESS (name · mode), DISPLAY (size @ Hz), WINDOW · PRESENT, RENDER (render → output), QUALITY · PRESET, USAGE · TEMP, VRAM · MEM CLOCK, POWER · VOLTAGE, USAGE · MAX CORE. | CompactOsdRows main.cpp:2275 | done |
| OSD-27 | A merged pair that doesn't fit is drawn as two rows. Presets of several DLSS parts keep their own row. A `—` second value is dropped. | LayoutOsdRow main.cpp:2986, main.cpp:2296 | done |
| OSD-28 | Classic, FPS at 1.6x when Large is on. FPS only set: the number alone, no label, at least `000` wide. | main.cpp:3037 | done |
| OSD-29 | Tiles: each reading on its own tile, two to a row, an odd last tile spans the row; FPS is a hero tile at 2.8x with 1% low and frame time beside it; the game's rows share one tile without empty readings; GPU and CPU have a title tile. No compact rows. | LayoutOsdTiles main.cpp:3274 | done |
| OSD-30 | Tiles graph legend: `TARGET 7.0 ms` (dashed gray) and `STUTTER 10.4 ms` (amber); drops `ms`, then the numbers, when narrow. | main.cpp:3475 | done |
| OSD-31 | Tiles, FPS only: one snug tile, number at 1.6x. | main.cpp:3434 | done |
| OSD-32 | Long values wrap: first at ` · `, then at a space, then anywhere; more than the allowed lines ends in `…` (2 lines; notices 16). | WrapOsdText main.cpp:2763 | done |
| OSD-33 | Units (ms, MHz, GHz, °C, W, mV, GB, Hz, RPM, %) and separators are drawn smaller and gray. | SplitOsdUnit main.cpp:2856, OsdValueRuns main.cpp:2870 | done |
| OSD-34 | Font Segoe UI, semibold values, smooth gray edges (never ClearType). Sizes from the text size: labels 0.8x, small 0.7x, titles 0.75x bold, tile labels 0.62x. Follows the game monitor's scaling. | MakeOsdFonts main.cpp:2583 | done |
| OSD-35 | Each group has its own text size (60 to 200%); panel and card spacing follow the main text size. | main.cpp:2822, main.cpp:3097 | done |
| OSD-36 | Font sets are cached (12 at most, then all dropped). | OverlayFonts main.cpp:2630 | done |
| OSD-37 | Graph: longest frame time per pixel column over 5, 10 or 20 s, newest right; range 0 (0.75x target on the overlay) to 2x the target; dashed line at the target; frames over 1.5x amber, above the top a red tick. | DrawFrameTimeGraph main.cpp:2687, GraphStyle main.cpp:2658 | done |
| OSD-38 | Graph target: the cap in the driver for this game, else the median frame time (1/60 s without data). `Waiting for frames` when there are none and a label font is given. | GraphCapFps main.cpp:2652, GraphTargetMs main.cpp:2669 | done: also with Flatline's own limiter |
| OSD-39 | Mono colors: everything gray at its own brightness except amber and red. | MonoColor main.cpp:2940 | done |
| OSD-40 | Colors: text F5F7FA, labels C8CED7, panel 0C0E12, card 1E222A, notice 6EB4FF, title A7B0BE, warning F5C242, danger EF6363. | main.cpp:2140 | done |
| OSD-41 | Cards and tiles have smooth rounded corners. | RoundRectCoverage main.cpp:3521 | done |
| OSD-42 | No background (0%): no panel or card padding, labels and titles a step brighter, and a soft dark shadow under text and graph. | main.cpp:4047, main.cpp:4069 | done |
| OSD-43 | Cards are a third more opaque than the panel; one group alone gets the panel at card strength; Tiles and Cards only have no panel. | main.cpp:3907 | done |
| OSD-44 | Themes tint cards 8%, hero tile 20%, labels 45% and titles 55% with the accent; Mono 0% and neutral grays; OLED black pure black. | RenderOverlayNow main.cpp:3794 | done |

### When it shows and where

| Id | What it does | Where in the old code | Status |
| --- | --- | --- | --- |
| OSD-45 | Shows while: monitoring is on, a game is in front, `overlayShown` is 1 and the game was measured. | RenderOverlayNow main.cpp:3735 | done |
| OSD-46 | Preview: also shows while the Overlay tab is open and Flatline's own window is in front. | OverlayPreviewWanted main.cpp:2755 | done |
| OSD-47 | A short message shows alone for its time when the overlay is off or no game is in front, on the monitor of the app it is about, up to about 28 em wide. | main.cpp:3740, OsdNoticeOnly main.cpp:3721 | done |
| OSD-48 | Place: the chosen corner of the game's monitor, `overlayMargin` DIP from both edges; bottom corners grow upward. | main.cpp:4001 | done |
| OSD-49 | OLED pixel shift: one pixel every 180 s on a 7 × 7 snake path, always away from the edge. | main.cpp:4008, core/osd.cpp PixelOrbitOffset | done |
| OSD-50 | Width is kept for 5 s when values get shorter; it shrinks at once when any layout choice changes. | main.cpp:3836 | done |
| OSD-51 | Taller than the screen with its margins: the Overlay tab says so. | main.cpp:3864, g_overlayTooTall | done |
| OSD-52 | Layered window with per-pixel alpha: only changed parts are redrawn and handed to Windows. | main.cpp:3957, main.cpp:4128 | done |
| OSD-53 | Hidden while the game has its own display plane (independent flip): the window is emptied, not removed, so the game doesn't stutter. | main.cpp:3752, GameOnOwnPlane main.cpp:3659 | done |
| OSD-54 | Raised to the top only when moved, just shown, or another window covers it (then at most once a second). | main.cpp:4152, core/osd.h OsdNeedsRaise | done |
| OSD-55 | Redraw time and count are kept for the report. | RenderOverlay main.cpp:3642 | done |

## 8. What happens around a game

### Which app counts as a game

| Id | What it does | Where in the old code | Status |
| --- | --- | --- | --- |
| DET-01 | Checked window: the one in front. Must be visible, not minimized, a root window, not a tool window, not cloaked by Windows, not Flatline's own, and at least 320 × 200 inside. | IsEligibleWindow main.cpp:1229 | done |
| DET-02 | The user's `alwaysGames` list wins, then the user's `exclusions`, then the built-in list, then anything in the Windows folder. | AppVerdictFor main.cpp:1161, core/game_filter.cpp ClassifyApp | done |
| DET-03 | A listed (blocked) app is skipped and remembered as the last skipped app with the reason, for the report. | main.cpp:1244 | done |
| DET-04 | Not on a list: a game when its window covers its whole monitor, it is the picked app, or it has a saved profile. | LooksLikeGame main.cpp:1206 | done |
| DET-05 | A smaller window counts only with a 3D runtime loaded plus signs of a game (store folder, game library, emulator, or two weak signs). | core/game_filter.cpp LooksLikeWindowedGame | done |
| DET-06 | A window that isn't a game yet has its DLL list read again every 10 s, up to 7 reads, then never. | main.cpp:1218 | done |
| DET-07 | The game's DLL list is read once from outside, then again only when a watched DLL loads (1.5 s after the event). | GameModules main.cpp:1201, UpdateOverlayWatch main.cpp:1848 | done |
| DET-08 | No DLL events at all: the list is read again 30 s and 2 min after the game was seen, then never. | main.cpp:1855 | done |

### What is measured about the game

| Id | What it does | Where in the old code | Status |
| --- | --- | --- | --- |
| DET-09 | Window mode: fills its monitor within 2 px = Borderless; same but the display runs a smaller mode than saved = Likely exclusive; else Windowed. | Measure main.cpp:1951 | done |
| DET-10 | Monitor: the one the window's inside overlaps most. | MonitorByLargestIntersection main.cpp:1253 | done |
| DET-11 | Highest refresh rate at the current resolution, cached per display and resolution. | MaxRefreshHz main.cpp:1278 | done |
| DET-12 | Present size, API and presentation model come from the event trace, else from the old adapter record (left out, FIL-27). | main.cpp:1962 | done |
| DET-13 | Upscaler name and version from the game's DLLs; with the driver's DLSS override on, the version of the newest driver file in `%ProgramData%\NVIDIA\NGX\models\<dlss or dlssd>\versions`. | GameUpscaler main.cpp:1342, NewestDriverDlss main.cpp:1308 | done |
| DET-14 | Render size, quality and preset from Flatline's DLL in the game when it saw a pass in the last 2 s (DLL 1.12 and later); idle DLSS or XeSS means render = present size and quality `Off`. | main.cpp:1988 | done |
| DET-15 | DLSS presets per part (`SR K · RR E · FG B`): what the driver applied, else what the profile forces, else the game's own. | main.cpp:2018, core/upscaler.cpp DlssPresetSummary | done |
| DET-16 | The driver is asked for its DLSS state when the game's DLLs change, then every 5 s, 6 times at most, until each loaded part exists. | AskNgxState main.cpp:1901 | done |
| DET-17 | Known render scale: when nothing else gives a render size, present size x that percent. | main.cpp:2052 | done |
| DET-18 | MPO setting read from the registry with each measurement. | main.cpp:2043, integrations.cpp ReadMpoPolicy | done |
| DET-19 | Real and generated frames: possible when the game's DLLs, Lossless Scaling running, or an AMD card can generate them. | FrameGenTools main.cpp:1708 | done |

### Other apps beside the game (Check other apps)

| Id | What it does | Where in the old code | Status |
| --- | --- | --- | --- |
| DET-20 | When a game is first seen: one process list, the game's DLLs, RTSS's limit, the Fault Tolerant Heap list and Game Mode's list are read. After that only events (process start and stop, DLL loads). | UpdateOverlayWatch main.cpp:1813 | done |
| DET-21 | Without the event trace the process list is read again every 30 s. | main.cpp:1862 | done |
| DET-22 | RTSS limit read from `Profiles\<game>.exe.cfg`, else `Profiles\Global`, next to RTSS.exe (`Framerate` `Limit` and `LimitDenominator`). Never written. | ReadRtssLimit main.cpp:1444 | done |
| DET-23 | Overlay windows above the game are looked for only when the presentation turns to a composed one. | main.cpp:1877, OverlayWindowsOverGame main.cpp:1741 | done |
| DET-24 | Fault Tolerant Heap: the game's path in `HKLM\SOFTWARE\Microsoft\FTH\State`. | ReadFthList main.cpp:1524 | done |
| DET-25 | Game Mode: whether Windows lists the game (`HKCU\System\GameConfigStore\Children\*\MatchedExeFullPath`); unknown when Game Mode is off. | ReadGameModeListed main.cpp:1541 | done |
| DET-26 | Steam's shader recorder: the game's environment is read once (64-bit games) to see its every-frame mode. | ReadProcessEnvironment main.cpp:1494, main.cpp:1589 | done |
| DET-27 | Proxy DLLs next to the game are named by their product or description text. | FileProduct main.cpp:1469 | done |
| DET-28 | Phosphor in the game: filter on or off and its GPU time per frame. | main.cpp:1772, phosphor_status.cpp | done |
| DET-29 | Conflicts (tools that pace frames too) are named together; one name, `A + B`, or `<n> frame tools` for the short form. They show on the overlay for 15 s when the game starts with them or they start. | RecomputeOverlays main.cpp:1760 | done |
| DET-30 | Which findings exist, their kind and texts. | core/overlays.cpp AssessOverlays | done |

### NVIDIA Reflex in the game

| Id | What it does | Where in the old code | Status |
| --- | --- | --- | --- |
| DET-31 | Found from the game's DLLs at once, from its own files on a low-priority thread once per game start, and from Reflex markers in the trace. | WatchReflex main.cpp:1614, reflex_scan.cpp, NoteReflexMarkers main.cpp:1651 | done |
| DET-32 | A game whose path can't be read stays "checking", never "not found". | main.cpp:1634 | done |
| DET-33 | Without Reflex: `PC latency (no Reflex here)` on the Overlay tab, grayed, with a tooltip that says so; the overlay row is left out. | ReflexChanged main.cpp:1682, IsSoftDisabled main.cpp:1668 | done |

### Not a game

| Id | What it does | Where in the old code | Status |
| --- | --- | --- | --- |
| DET-34 | The shortcut works on the app in front, game or not; from the app it takes the shown game or the last one. | ToggleNotAGameInFront main.cpp:7419, NotAGameTarget main.cpp:7431 | done |
| DET-35 | It is a toggle: adds the exe to "Never treat as games" (and takes it off "Always"), or removes it again. | ToggleNotAGame main.cpp:7391 | done |
| DET-36 | Overlay messages: `<exe>: not a game · <keys> undoes`, `<exe>: a game again · <keys> undoes`, `<exe> is never treated as a game` (built-in list or Windows folder). | main.cpp:7395 | done |
| DET-37 | Flatline lets go at once: measuring stops, the session ends, the limiter detaches, a driver cap Flatline wrote is put back. | ForgetApp main.cpp:7368 | done |
| DET-38 | Overlay messages stay 5 s, or 60 ms per character when longer (timer 6), also without a game, on that app's display. | ShowToast main.cpp:7357 | done |
| DET-39 | `New game: <exe> · <keys> if it isn't one`: once per exe, only for an unlisted app with weak signs of a game and no rule yet, and only with a shortcut set. | MaybeHintNewGame main.cpp:7448 | done |

### Measuring, session log, export

| Id | What it does | Where in the old code | Status |
| --- | --- | --- | --- |
| MES-01 | A session starts with the first frame of a game and ends when the game changes or closes. | BeginSession main.cpp:5632, EndSession main.cpp:5617 | done |
| MES-02 | Sessions of 5 s or longer add one row to `sessions.csv` in the data folder; a file with an older header gets the new header below its rows. | AppendSessionLog main.cpp:5451, core/frame_analysis.cpp SessionLogHeader | done |
| MES-03 | Numbers: last 10 s for lows, flatness and flicker; last 0.5 s for FPS and frame time; the whole session. | main.cpp:631, kLiveWindowSeconds main.cpp:117 | done |
| MES-04 | Export CSV: Save dialog `Export frame times`, default name `Flatline-<exe>-<yyyymmdd-hhmmss>.csv`, asks before overwriting; then `Exported <n> frames to <path>`. | ExportFramesCsv main.cpp:5810, core WriteFramesCsv | done |
| MES-05 | Check against PresentMon (Verify): runs `PresentMon.exe` next to Flatline (else any `presentmon*.exe` there) on the game for 60 s, session name `FlatlineVerify`, no window. | StartVerification main.cpp:5767 | done |
| MES-06 | Results go to `Verify\presentmon-<exe>-<time>.csv` and a `.txt` with the comparison, in the data folder. | FinishVerification main.cpp:5715 | done |
| MES-07 | Verify status texts: `switch back to the game and keep playing for 60 seconds`, `keep playing, <n> s left`, `comparing results…`, stopped (game changed or closed; not finished within 2 minutes), finished (match or not). | CheckVerification main.cpp:5748 | done |
| MES-08 | The result dialog waits until no game is in front. | main.cpp:5745 | done |
| MES-09 | Game RAM: the game's working set, once a second, only while the item shows. | ReadGameRam main.cpp:5939 | done |

### Latency comparison

| Id | What it does | Where in the old code | Status |
| --- | --- | --- | --- |
| MES-10 | Live values over the last 2 s; before and after each keep running averages. | LatencyState main.cpp:5475, core/latency.cpp | done |
| MES-11 | With Phosphor in the game: frames sort themselves into Filter off and Filter on by its status block; frames of the switch tick and the next are skipped. Looked for once a second, 60 tries. | LatencyTick main.cpp:5523 | done |
| MES-12 | Without it: Record before / Record after each take 10 s of frames once the game is in front; the overlay says `Latency: recording before for 10 s` and `Latency: before recorded`. | StartLatencyRecording main.cpp:5576, main.cpp:5549 | done |
| MES-13 | Turning input tracking on or off restarts the trace and clears the comparison. | SetLatencyInputTracking main.cpp:5583 | done |

### Pause and resume

| Id | What it does | Where in the old code | Status |
| --- | --- | --- | --- |
| MES-14 | Pause: stops the event trace, the game start watch and the timers, ends the session, stops a running Verify (`Verification stopped: monitoring was paused.`), drops the game, hides live data. Caps stay. | StopMonitoring main.cpp:14283 | done |
| MES-15 | Resume: starts trace and timers again. | StartMonitoring main.cpp:14267 | done |

### Frame limiter: rules and caps

| Id | What it does | Where in the old code | Status |
| --- | --- | --- | --- |
| LIM-01 | One game at a time: the app picked on the Overview, else the game being measured, else a running game with a saved cap that has its graphics loaded (looked for every 5 s, only while no game is limited). | LimiterStep main.cpp:6957, RunningCappedGame main.cpp:6883 | done |
| LIM-02 | Checked once a second while monitoring. | LimiterTick main.cpp:7119, main.cpp:6019 | done |
| LIM-03 | A game without a saved rule starts at Recommended, or Off when `capNewGames` is 0. | RuleFor main.cpp:6153 | done |
| LIM-04 | Recommended cap = refresh - refresh² / 3600, rounded down (138 at 144 Hz), from the display's highest refresh rate. | core/limiter_store.cpp RecommendedCapFps | done |
| LIM-05 | Manual cap 20 to 500 fps; no number yet means Recommended. | DesiredCapFps main.cpp:6181 | done |
| LIM-06 | Method: the game's own choice, else the app default (Flatline). | ChosenEngine main.cpp:6711 | done |
| LIM-07 | Pacing: the game's own choice, else the app-wide one. | EffectivePacing main.cpp:6142 | done |
| LIM-08 | The last game stays selected after it closes, so its cap can still be changed. | main.cpp:659, main.cpp:6982 | done |
| LIM-09 | Alt-tab to another game: the first one keeps its running cap while it is open. | main.cpp:6973 | done |
| LIM-10 | A new game's rule files are written only when their text changed. | SaveGameRules main.cpp:6123 | done: one file, written when something changed |
| LIM-11 | First start after 1.8: `limiter.ini` is moved to `Apps\*.ini` and renamed `limiter.ini.migrated` once all files exist. | LoadGameRules main.cpp:6096 | left out: settings from 1.8 |

### Frame limiter: Flatline's own (DLL in the game)

| Id | What it does | Where in the old code | Status |
| --- | --- | --- | --- |
| LIM-12 | `FlatlinePacer.dll` is loaded into the game when the method is Flatline and the mode isn't Off, or an HDR feature is on for it; checks run on a worker thread. | main.cpp:7009, pacer_host.cpp Attach | done |
| LIM-13 | Anti-cheat found: nothing is loaded (reason kept) unless the game has the override. The override covers the limiter only. | pacer_host.cpp, core/anticheat.cpp, core/limiter_store.h AllowLimiterDespiteAntiCheat | done |
| LIM-14 | Anti-cheat notice on the overlay once per game per run, 10 s: `using driver cap`, `set the cap in the game`, `Flatline limiter on (override)` or `no cap on this card`. | main.cpp:7021 | done |
| LIM-15 | A new cap applies on the game's next frame; dragging the slider shows in the game at once. | LiveCapFps main.cpp:6772, ApplyLiveCap main.cpp:6874 | done |
| LIM-16 | Falls back to the driver cap, with the reason, when: the DLL file is missing, anti-cheat, load failed, the game must restart (swap chains wrapped by ReShade or Luma), or no frames reach it for 4 s (API not supported). | LiveFallbackReason main.cpp:6730, main.cpp:7030 | done |
| LIM-17 | A game whose swap chains are wrapped gets `join-at-start=1` and is joined as it starts from then on. | main.cpp:7035 | done |
| LIM-18 | Program starts are watched (one event session) only while monitoring and some game has an HDR feature on or joins at start; a refused session is tried again after a minute. | SyncGameStartWatch main.cpp:6922, OnGameStart main.cpp:6935 | done |
| LIM-19 | A starting game is left alone while the limiter is in another running game. | main.cpp:6944 | done |
| LIM-20 | With Flatline's limiter on, Flatline's own driver cap for that game is removed so they don't stack. | main.cpp:7083 | done |
| LIM-21 | Low latency's GPU lag cut: on when `gpuCut` is 1 and the game has no NVIDIA Reflex of its own. | GpuCutWanted main.cpp:6781 | done |
| LIM-22 | NVIDIA driver pacing: on only with the setting, Low latency, a cap and no Reflex in the game. | DriverPacingWanted main.cpp:6799, core/driver_pacing.cpp | done |

### Frame limiter: NVIDIA driver cap

| Id | What it does | Where in the old code | Status |
| --- | --- | --- | --- |
| LIM-23 | Writes Max Frame Rate into the game's NVIDIA profile, only after the profile was read, and only when the value differs. | main.cpp:7096, nvidia_drs.cpp | done |
| LIM-24 | The cap stays in the profile until Off is picked or caps are removed. | main.cpp:654 | done |
| LIM-25 | A cap applies at the game's next start: when frames stay above cap x 1.03 + 1 for 5 s (3 s after the change), the status says to restart. | main.cpp:7100 | done |
| LIM-26 | A write error stops further writes until the mode is picked again. | main.cpp:7096, HandleDrsResults main.cpp:7127 | done |
| LIM-27 | AMD and Intel cards: no driver cap (Stable). | OtherCardCapText main.cpp:6666 | done |

### Frame limiter: the game's own

| Id | What it does | Where in the old code | Status |
| --- | --- | --- | --- |
| LIM-28 | Flatline sets no cap and removes its driver cap; it says what to set and watches whether the game holds it: within 3% (at least 2 fps) for 3 s. | main.cpp:7069, core/limiter_store.cpp TargetWatch | done |
| LIM-29 | Used when picked, or for anti-cheat games when `antiCheatEngine` is 3. | UsingGameLimiter main.cpp:6746 | done |

### Status line on the Overview (one line, longer tooltip)

| Id | What it does | Where in the old code | Status |
| --- | --- | --- | --- |
| LIM-30 | A report message, while it lasts, replaces everything. | LimiterStatusText main.cpp:6533 | done |
| LIM-31 | No game: `Start a game to set its frame cap`. | main.cpp:6535 | done |
| LIM-32 | Off: `Off · drag Cap to set your own`; with the driver method `Off · NVIDIA profile restored` (`Off` without an NVIDIA card). | main.cpp:6541 | done |
| LIM-33 | `⚠ Conflict: <tools> · click to fix`. | main.cpp:6547 | done |
| LIM-34 | `Flatline · <fps> fps when the game runs`; `Starting Flatline's limiter…`; `Waiting for the display's refresh rate`. | main.cpp:6553 | done |
| LIM-35 | Running: `Flatline · <fps> fps`, then any of ` · AC override`, ` · NVIDIA driver paces`, ` · GPU maxed out, lag cut`, ` · game below cap`. | main.cpp:6572 | done |
| LIM-36 | Running tooltip: hook, pacing, late frames, GPU ms per frame, and why the lag cut is off (Reflex in the game, setting off, no DirectX 11 or 12). | main.cpp:6574 | done |
| LIM-37 | Fallback: `Driver cap · <short reason>`; anti-cheat: `Driver cap · <name> found` (`No cap · ...` on AMD and Intel) with `Click for options`. | main.cpp:6605 | done |
| LIM-38 | Driver: `No NVIDIA driver found`, `Couldn't write the NVIDIA profile`, `Saving <fps> fps to the NVIDIA profile…`, `Saved · <fps> fps from the next game start`, `Saved · restart the game to apply`, `Active · <fps> fps` (+ ` · game below cap`). | DriverStatusText main.cpp:6684 | done |
| LIM-39 | AMD or Intel: `No driver cap on this card`. | OtherCardCapText main.cpp:6666 | done |
| LIM-40 | Game's own: `Set <fps> fps in game` + ` · when the game runs`, ` · holding`, ` · at <n>, above`, ` · below target`. | GameLimiterStatusText main.cpp:6508 | done |
| LIM-41 | Status color: gray, green, amber or red. | CurrentLimiterTone main.cpp:6246 | done |
| LIM-42 | Overlay CAP values: `138 NVIDIA`, `120 manual`, `starting`, `waiting for display`, `<n> in game` (+ ` · above`), `no driver cap`, `no NVIDIA driver`, `driver write failed`, `saving <n>`, ` · restart game`. | LimiterCapLine main.cpp:6274 | done |

### GPU power safety

| Id | What it does | Where in the old code | Status |
| --- | --- | --- | --- |
| LIM-43 | Read once a second while a game runs and the alert isn't Off. Readings older than 2.5 s are ignored. | PowerGuardTick main.cpp:6445, PowerWatchWanted main.cpp:6423 | done |
| LIM-44 | Color: 3 readings to go up, 5 readings 20 W under the level to come down. | main.cpp:6460 | done |
| LIM-45 | Alert after its delay at or over the level; the overlay line stays 10 s after it clears. | main.cpp:6473 | done |
| LIM-46 | Sound once per alert, at most once a minute, armed again after 30 readings 20 W below. | main.cpp:6475 | done |
| LIM-47 | Lower the cap (off by default): after its delay the game's cap becomes the lower one until the game closes. | main.cpp:6486 | done: says so when this game's cap can't be lowered while it runs |
| LIM-48 | Close the game (off by default): after its delay a countdown, a second sound, then the game's windows are asked to close, once per run. | main.cpp:6490, CloseGameWindows main.cpp:6428 | done: the countdown stops when power is well below the alert for 5 readings |
| LIM-49 | The overlay shortcut first cancels a pending close, then a lowered cap. | CancelPowerSafeguard main.cpp:6438 | done |

### Changing the limiter by hand

| Id | What it does | Where in the old code | Status |
| --- | --- | --- | --- |
| LIM-50 | Off with a driver cap: the game's NVIDIA profile goes back to its earlier value. | SetLimiterMode main.cpp:7216 | done |
| LIM-51 | Switching to the driver method lifts Flatline's own cap; switching to the game's limiter unloads from the game. | main.cpp:7482 | done |
| LIM-52 | Choosing in the anti-cheat dialog clears the running state and applies the new method at once. | main.cpp:7342 | done |

### In-game shortcuts (cap and pacing)

| Id | What it does | Where in the old code | Status |
| --- | --- | --- | --- |
| LIM-53 | Work only when their box is on and a game is known; else the overlay says `Flatline: start a game first`. | InGameKeyPressed main.cpp:10781 | done |
| LIM-54 | Cap up and down: one step of `kCapStepFps`, switches to Manual, follows at once in Flatline's limiter, saved and sent to the driver 400 ms after the last press (timer 4). | main.cpp:10806, core/ingame_keys.cpp StepCap | done |
| LIM-55 | Cap on and off: turns the cap off and back to the last one. | core/ingame_keys.cpp ToggleCap, main.cpp:10792 | done |
| LIM-56 | Pacing: switches between the two pacing choices. | main.cpp:10785 | done |
| LIM-57 | With the game's own limiter: `This game uses its own limiter: set the cap in the game`. | main.cpp:10790 | done |
| LIM-58 | Each press shows the new state on the overlay; with the driver method it says the cap applies on the next start. | core/ingame_keys.cpp CapShortcutText, PacingShortcutText | done |
| LIM-59 | Turning the box on names the first key that is taken, by Flatline or another app. | ToggleInGameKeys main.cpp:10817 | done |

### Asking before something loads into a game

| Id | What it does | Where in the old code | Status |
| --- | --- | --- | --- |
| LIM-60 | Before an HDR feature that loads into a game is turned on: refused with anti-cheat; `isn't safe with anti-cheat` when only the limiter was allowed; else asked once per game (`load_told`). | ConfirmLoad main.cpp:10616, core LoadAskFor | done |
| LIM-61 | Anti-cheat is looked for in a running game; a closed game is known by its name only. | AntiCheatHere main.cpp:10586 | done |
| LIM-62 | The answer counts only for the game that was asked about. | main.cpp:10634 | done |

### Report

| Id | What it does | Where in the old code | Status |
| --- | --- | --- | --- |
| REP-01 | Limiter part of the report: NVIDIA driver version, game and mode, highest refresh, recommended cap, wanted cap, last request, cap in the driver profile, FPS of the last 2 s, method. | LimiterReport main.cpp:7548 | done |
| REP-02 | Then the in-game limiter's state (`not loaded`, `checking the game`, `running`, `blocked`, `failed`), hooks, presents, paced and late frames, interval, waits, pacing. | main.cpp:7564 | done |
| REP-03 | With low latency pacing: lead, GPU lag cut state, game Reflex, GPU per frame, frames waiting, extra wait; NVIDIA driver pacing state. | main.cpp:7578 | done |
| REP-04 | Then status line, in-game shortcuts, frame doubling advice, last driver message, changed driver profiles, and one line per game rule. | main.cpp:7601 | done |
| REP-05 | Report header: created, version and commit, Windows version, admin or not, GPU, each display (size, Hz, scaling, primary), window size, monitoring, counts of the game lists and the last skipped app, game signs, Reflex, overlay look. | DiagnosticsReport main.cpp:14390 | done |
| REP-06 | Sections in order: `Game`, `Presentation`, `Frame analysis`, `Latency`, `GPU and CPU`, `Flatline CPU use`, `Limiter`, `Other overlays and frame tools`, `Last verification against PresentMon`, `Settings` (the whole Flatline.ini). | main.cpp:14421 to main.cpp:14499 | done |
| REP-07 | `Export report` opens a menu: `Copy`, `Save`, `Copy and save`; the last choice is the default (`report_last_choice`). | PromptExportReport main.cpp:14620 | done |
| REP-08 | Save from the menu asks for a file name; the shortcut saves straight to the reports folder with the chosen report action. | ExportReport main.cpp:14593 | done |
| REP-09 | Name `Flatline-report-<time>.txt`, UTF-8 with BOM. | ReportFileName main.cpp:14569, WriteReportFile main.cpp:14560 | done: `Flatline-Rust-report-<time>.txt` |
| REP-10 | Reports folder: the chosen one, else `Reports` in the portable folder, else `Documents\Flatline`, else the data folder. | ReportFolder main.cpp:14521 | done: the chosen one, else `Reports` in the folder |
| REP-11 | Messages for 8 s in the status line: `Report copied`, `Report saved`, `Report copied and saved`, `Couldn't save report`, `Reports deleted`. | main.cpp:14603, SetReportMessage main.cpp:14553 | done |
| REP-12 | With the shortcut: a Windows sound and, in a game, the overlay line `REPORT   Copied`, `Saved`, `Copied and saved` or `Not saved` for 3 s. | main.cpp:14608 | done |
| REP-13 | `Change` opens a folder picker `Reports folder`; `Open folder` creates it when missing. | BrowseReportFolder main.cpp:14647, OpenReportFolder main.cpp:14675 | done |
| REP-14 | `Delete all reports`: only `flatline-report-*.txt`, `spikebuster-report-*.txt` and old `spikebuster-diagnostics-*`; the button is off when there are none. | ReportFiles main.cpp:14533, UpdateReportControls main.cpp:14548 | done: only `Flatline-Rust-report-*.txt` |

## 9. Updates

| Id | What it does | Where in the old code | Status |
| --- | --- | --- | --- |
| UPD-01 | `Check for updates` (About) runs on a worker thread; the button is off and says `Checking…` meanwhile; status `Checking GitHub for a newer Flatline…`. | CheckForUpdates main.cpp:9233 | done: the shared update row |
| UPD-02 | Check at start: on by default, once per 24 h at most, 10 s after the window exists; tries again after 60 s while a game is in front or an update runs. | ScheduleAutoUpdateCheck main.cpp:9193, RunAutoUpdateCheck main.cpp:9199 | done |
| UPD-03 | It runs with low CPU, disk and memory priority and short timeouts (5 s and 8 s); errors are silent and don't count as the day's check. | main.cpp:9209, OnAutoUpdateChecked main.cpp:9246 | done |
| UPD-04 | It never downloads or shows a dialog: a newer build becomes a line in About, a dot on the About heading and a note in the tray tooltip. | main.cpp:9255 | done |
| UPD-05 | Line: `Flatline <version> is available. Click Check for updates to see what's new and install it.` | main.cpp:9256 | done |
| UPD-06 | Turning the switch off keeps the date of the last check. | ToggleAutoUpdateCheck main.cpp:9261 | done |
| UPD-07 | Channel: `Stable` or `Experimental`; until chosen, the channel of the running build. | ChosenChannel main.cpp:9147 | left out: one channel |
| UPD-08 | Choosing Experimental asks first; choosing never downloads anything. Status says what to click next. | ChangeUpdateChannel main.cpp:9371 | left out: one channel |
| UPD-09 | Newer version: dialog with the notes (`What's new:`), `Install update` and `Not now`. | OnUpdateChecked main.cpp:9283 | done: in the update row |
| UPD-10 | Up to date: `Flatline is up to date` / `You have version <v>, the newest.` | main.cpp:9300 | done: in the update row |
| UPD-11 | Error: `Couldn't check for updates` with the reason. | main.cpp:9291 | done: in the update row |
| UPD-12 | Experimental channel without experimental features: gives Stable and says so. | core NoExperimentalText, main.cpp:9313 | left out: one channel |
| UPD-13 | Going back to Stable is offered even when its version is the same or lower; experimental changes are undone first, else nothing is installed. | main.cpp:9315, main.cpp:9345 | left out: one channel |
| UPD-14 | Settings are saved before the update starts. | InstallUpdate main.cpp:9268 | done |
| UPD-15 | After installing: starts the new exe with `/updated` and closes. If it won't start, the old version is put back. | OnUpdateInstalled main.cpp:9400 | done |
| UPD-16 | Failure: `The update was not installed`, the reason, and that this version is unchanged. | main.cpp:9419 | done: in the update row |
| UPD-17 | After a successful update: `Updated to Flatline <version>`; settings kept, backup in `Data\settings.pre-update`. | ShowUpdatedNotice main.cpp:9434 | done |

### Reading, checking and installing a build

| Id | What it does | Where in the old code | Status |
| --- | --- | --- | --- |
| UPD-18 | Reads `latest.json` or `latest-experimental.json` (version, notes, zip, sha256) from the `builds` branch of the public repo, HTTPS only, without a token. | GetBuildsFile updater.cpp, core/update.h | done: `rust-builds`, one file |
| UPD-19 | GitHub's API first; when it is limiting requests (403, 429), the same file from `raw.githubusercontent.com` for the rest of that check. | core/update.h GetFromBuilds | done |
| UPD-20 | The Experimental channel reads both files. When they don't match yet: "GitHub is still updating its files. Check for updates again in 5 minutes." | Check updater.cpp | left out: one channel |
| UPD-21 | Reasons shown: no connection, GitHub limiting requests, nothing found (404), GitHub's error number, unreadable information, wrong kind of build. | Problem, Check updater.cpp | done |
| UPD-22 | Zip name: starts `Flatline-`, ends `.zip`, 100 characters at most, only letters, digits, `.`, `-`, `_`. An Experimental one ends `-experimental-portable.zip`; the wrong kind is never offered. | core/update.cpp SafeZipName, IsExperimentalZip | done: `Flatline-Rust-` |
| UPD-23 | Downloads to `Data\update`, at most 200 MB. Without a published SHA-256, or with another one, nothing is installed. | Install updater.cpp | done |
| UPD-24 | Unpacks with Windows' `tar.exe` (60 s at most); the result must hold `Flatline.exe`. | Install updater.cpp | done |
| UPD-25 | Copies the profiles to `Data\settings.pre-update` first; if that fails, no update. | Install updater.cpp | done |
| UPD-26 | Files in use are renamed to `<name>.old` (`.old1` to `.old9` when taken), the new ones moved in, each noted in `Data\update\swapped.txt`. 5 tries per file, 300 ms apart. | Install, MoveAside, FreeOldName updater.cpp | done |
| UPD-27 | A file that can't be replaced: names the programs holding it, and all files go back. | WhoHolds, RollBack updater.cpp | done |
| UPD-28 | The next start deletes the `.old` files and, once all are gone, `Data\update`. | CleanUpAfterUpdate updater.cpp | done |
| UPD-29 | Deletes `Data\update.ini` from old versions. | ForgetOldToken updater.cpp | left out: old versions |

## 10. Uninstall

| Id | What it does | Where in the old code | Status |
| --- | --- | --- | --- |
| UNI-01 | The button starts `Flatline.exe --uninstall --relaunch` (portable) or `unins000.exe` (installed) and closes Flatline. Setup's uninstaller runs `--uninstall --from-setup [--silent]`. | StartUninstall main.cpp:15449 | done: portable only |
| UNI-02 | Waits up to 10 s for the running Flatline to close and ends a leftover game start watch. | RunUninstall main.cpp:15247 | done |
| UNI-03 | Dialog `Uninstall Flatline?`: lists what is removed or put back on this PC; Cancel is the default. | main.cpp:15278 | done |
| UNI-04 | `Uninstall and keep my settings`: says where they stay; `Uninstall and delete everything`: settings, caps, settings copy, number of saved reports. | main.cpp:15284 | done: a question of its own asks about saved reports |
| UNI-05 | Portable: check box `Keep my settings in another folder`, then a folder picker; they go to `Flatline Settings` in it. | main.cpp:15299, main.cpp:15308 | done |
| UNI-06 | Kept settings go to the settings copy, else `%APPDATA%\Flatline Settings`; an installed copy's settings stay in place. | main.cpp:15276 | done: `%APPDATA%\Flatline-Rust Settings` |
| UNI-07 | With driver caps set: `Remove the frame-rate caps Flatline set?` names up to 8 games; `Remove the caps` (default), `Keep the caps`. | main.cpp:15313 | done: caps always go |
| UNI-08 | Kept caps: their backup file goes with the kept settings. | main.cpp:15379 | done: caps always go |
| UNI-09 | Cancel: exit code 1; the portable copy starts again. | main.cpp:15301 | done |
| UNI-10 | Silent: keeps settings and caps, shows nothing. | main.cpp:15271 | left out: no setup program |
| UNI-11 | Always undone: startup task (when it is this copy's), G-SYNC values, fixed refresh for apps, present method, Experimental changes. | main.cpp:15338 to main.cpp:15372 | done |
| UNI-12 | Delete everything: user profiles, the settings copy (only Flatline's own files), its reports; folders only when empty. | main.cpp:15386 | done: reports only after that question |
| UNI-13 | Installed: removes `%LOCALAPPDATA%\Flatline` and `%LOCALAPPDATA%\SpikeBuster`. | main.cpp:15403 | left out: portable only |
| UNI-14 | Portable: a hidden command removes Flatline's own files, their `.old` leftovers and `Data` a few seconds after closing; the folder itself only when empty. | ScheduleFolderRemoval main.cpp:15097, kPortableFiles main.cpp:15090 | done |
| UNI-15 | Copying the settings failed: they stay where they are and the summary says so. | main.cpp:15380 | done |
| UNI-16 | Summary `Flatline is uninstalled` or `Flatline is uninstalled, with problems`: one line per thing, then `Not finished:`. Installed: only with problems. | main.cpp:15408 | done: asks when something can't be put back |

### New in 2.06

| ID | Behavior | Where | Status |
|---|---|---|---|
| NEW-01 | A second start with the same settings shows the open window and ends; with Start with Windows it shows nothing. | ClaimSettings main.cpp | done: one Flatline (Rust preview) at a time, whatever its folder |
| NEW-02 | When Windows shuts down, the last change and the running session's log entry are saved. A canceled shutdown does nothing. | WM_ENDSESSION main.cpp | done |
| NEW-03 | Uninstall keeps the notes of driver values it couldn't put back and says where they are. | RunUninstall main.cpp, core/own_files.h | done: says so before it goes on |
| NEW-04 | The icon next to the clock comes back when Explorer restarts. | PutTrayIconBack main.cpp | done |
| NEW-05 | Stable takes Alt+M as a shortcut. | ShortcutTakenBy main.cpp | done |
| NEW-06 | Only whole names of function keys count as shortcuts. | core/ingame_keys.h FunctionKeyNumber | done |
| NEW-07 | The update button says `Checking…` or `Downloading…`. | core/update.h UpdateButtonText | done |
| NEW-08 | The GENERATED row reads `+78 (2x)`; the Analyzer keeps `78 · 2x`. | core/frame_gen.cpp | done |
| NEW-09 | Rows that come after 2.06, such as TOTAL FPS on the overlay. | | left out: newer than this preview |

## 11. Test switches

### Environment variables

Unset, Flatline behaves exactly as without them. The folder and the file must be inside Flatline's own folder, else they are ignored.

| Id | What it does | Where in the old code | Status |
| --- | --- | --- | --- |
| TST-01 | `FLATLINE_TEST_OPEN=<tab>[/<section>]` opens a tab (overview, overlay, analyzer, gsync, motion, hdr, settings) and a Settings section (general, shortcuts, display, detection, reports, limiter, gpu-power, about, experimental) as clicks would. | OpenForTest main.cpp:17519, core/test_switches.h | done |
| TST-02 | `FLATLINE_TEST_NOW=<unix seconds>`: the clock of the once-a-day update check. | core/test_switches.h | done |
| TST-03 | `FLATLINE_TEST_BUILDS=<folder>`: the update check reads `latest*.json` there, never GitHub; a file named `limited` plays GitHub's request limit. | GetBuildsFile updater.cpp | left out: the shared updater has its own tests |
| TST-04 | `FLATLINE_TEST_LINKS=<file>`: web links are added to this file instead of opening the browser. | OpenLink main.cpp:14334 | done |
| TST-05 | `FLATLINE_TEST_NO_AUTO_CHECK=1`: no update check at start. | main.cpp:9190 | done |

### Command-line checks

| Id | What it does | Where in the old code | Status |
| --- | --- | --- | --- |
| TST-06 | `--osd-preview <folder>`: saves pictures of the overlay, tabs, lists and dialogs (dark and light, 100% and 300%), then exits. Starts no driver, tray, sensors or monitoring and asks nothing. | RunOsdPreview main.cpp:15815 | done: pictures come from the tests and the `demo` build |
| TST-07 | It also writes checks: `notice-check.txt`, `resize-check.txt`, `textsize-check.txt` (zoom follows the width) and `dialog-check.txt` (no dialog text cut off, 100% to 525%). | main.cpp:15520, main.cpp:15550, main.cpp:16383, main.cpp:16504 | done: the shared base checks its dialogs |
| TST-08 | `--latency-selftest <folder> [apis]`: low latency pacing in a test window with Direct3D 11 and 12; writes `results.txt`. | motion_test.cpp RunLatencySelfTest | left out: the DLL is the same as in the current version, which tests it |
| TST-09 | `--probe-selftest <folder>`: the in-game limiter keeps out of a swap chain another tool wraps, and paces the next one; exit code 0 when it passes. | motion_test.cpp RunProbeSelfTest | left out: the DLL is the same as in the current version, which tests it |
| TST-10 | `--screenshot-demo <tab>`: only in the screenshot build; opens a tab with made-up data for the README pictures. Must not exist in a release. | ScreenshotDemoTab main.cpp:15770 | done: the `demo` feature |
| TST-11 | `--motion-selftest <folder> [apis]` and the heavy-scenes part of `--latency-selftest`. | motion_test.cpp RunSelfTest, RunLoadCapSelfTestChild | left out |

## 12. Left out

### Experimental edition only

| Id | What it does | Where in the old code | Status |
| --- | --- | --- | --- |
| EXP-01 | Motion tab with its own on/off box and mode per game: Off, Steady motion, Black frames, CRT beam. | main.cpp:10256 to main.cpp:11703 | left out |
| EXP-02 | Motion clarity check first: 2 minutes without a missed refresh before anything flashes; three misses end it until the game restarts. | MotionStageText, MotionNoticeTick main.cpp:10876 | left out |
| EXP-03 | Motion settings: frame rate, scan, brightness, display gamma, display type, split screen. | SyncMotionControls main.cpp:11360 | left out |
| EXP-04 | 60 fps at 120 Hz: the display switches to 120 Hz while the game runs. | SyncMotionDisplay main.cpp:10520, display_mode.cpp | left out |
| EXP-05 | Fixed refresh set and taken back by itself for games with motion clarity. | SyncMotionFixedRefresh main.cpp:10672 | left out |
| EXP-06 | Display strobing setup (ULMB, Pulsar, TV black frames) with a test picture. | SetUpDisplayStrobe main.cpp:11532 | left out |
| EXP-07 | Motion shortcut `Alt+M` (hot key 0x5252), motion row on the overlay, motion lines in the report. | ToggleMotionInGame main.cpp:10742, MotionOverlayRow main.cpp:11208, MotionReportLines main.cpp:11133 | left out |
| EXP-08 | Test windows `--motion-test`, `--strobe-test`. | OpenMotionTest main.cpp:11463, motion_test.cpp | left out |
| EXP-09 | `Lower the cap in heavy scenes` with a lowest cap (Overview row). | main.cpp:6822, SyncLoadCapLow main.cpp:8211 | left out |
| EXP-10 | Settings > Experimental: `Keep overlays out of games` (blocks overlay files). | ChooseOverlays main.cpp:9622, overlay_block.cpp | left out |
| EXP-11 | Settings > Experimental: `Stop RGB and sensor apps`. | ChooseBackgroundApps main.cpp:9689, background_apps.cpp | left out |
| EXP-12 | Settings > Experimental: `Before and after…` from the session log. | ShowBeforeAfter main.cpp:9782 | left out |
| EXP-13 | AMD: FreeSync off for apps that flicker, and the driver cap through Radeon Chill. | SyncFreeSync main.cpp:12718, other_gpu.cpp | left out |

### Linux version

| Id | What it does | Where in the old code | Status |
| --- | --- | --- | --- |
| EXP-14 | Everything in the Linux preview: Vulkan layer, `flatline` command, its window, Steam launch line, per-game caps. | src/linux, docs/LINUX.md | left out |

## Porting map

`src/app/main.cpp`, 17,664 lines, by subject. Everything outside the Experimental column is in Stable.

| Lines | Subject | About | Experimental only | Owns |
| --- | --- | --- | --- | --- |
| 1-262 | Includes, constants, control and message ids | 260 | no |  |
| 264-508 | Data types | 240 | no | `Settings`, `Snapshot`, `Controls` |
| 510-727 | Global state | 220 | no | `g_settings`, `g_snapshot`, `g_controls`, `g_power`, limiter globals |
| 728-850 | Folders, portable detection | 120 | no |  |
| 852-1125 | Settings load and save | 270 | no | `g_settingsFrozen` |
| 1127-1251 | Process names, loaded modules, game detection | 120 | no | `g_modules` |
| 1253-1380 | Display and upscaler information | 130 | no |  |
| 1382-1595 | Watch on other apps (overlays, limiters) | 210 | no | `g_overlays` |
| 1597-1738 | Reflex and frame generation | 140 | no | `g_reflex` |
| 1740-1913 | Conflicts, DLSS override status | 170 | no | `g_ngx` |
| 1915-2133 | Measuring a game, presentation | 220 | no |  |
| 2135-2523 | Overlay rows and blocks | 390 | no |  |
| 2525-2753 | Adapter record (JSON), overlay fonts, frame graph | 230 | no | `g_osdFontCache` |
| 2755-3518 | Overlay text, Classic and Tiles drawing | 760 | no |  |
| 3520-4161 | Overlay canvas and RenderOverlay | 640 | 3744-3751, 4123-4126 | `g_osdCanvas` |
| 4163-4269 | Foreground sampling, shortcuts | 110 | no |  |
| 4271-4735 | Tooltips, colors, ids, theme, fonts, zoom, window size | 460 | no | `g_uiZoom`, fonts, brushes |
| 4737-5346 | Painting of controls, subclass procedures, ShowActiveTab | 610 | small helpers in 4807-4945 |  |
| 5348-5394 | Detection dialogs | 50 | no |  |
| 5396-6039 | Session log, latency, verify, CSV, analyzer | 640 | no | `g_latency`, `g_analyzer` |
| 6061-6298 | Game rules files, limiter state | 240 | no | `g_gameRules` |
| 6300-6409 | Check other apps | 110 | no |  |
| 6411-6502 | GPU power safeguard | 90 | no |  |
| 6504-6709 | Limiter status texts | 210 | 6621-6682 |  |
| 6711-7198 | Methods, live cap, game start watch, LimiterStep, driver results | 490 | 6822-6864 |  |
| 7202-7622 | Limiter mode, consent, app picker, anti-cheat, toast, caps, limiter report | 420 | no | `g_toast` |
| 7624-8068 | Analyzer graph, statistics and latency tables | 440 | no | `g_latencyTipRows` |
| 8070-8350 | Overview tiles, header, limiter UI sync | 280 | 8210-8236 |  |
| 8352-8826 | Layout of Overview, Overlay, Analyzer | 480 | no | `g_groupDrag` |
| 8828-9132 | G-SYNC state, present method, driver restart | 300 | no | `g_gsync` |
| 9134-9444 | Update UI | 310 | no | `g_updateBusy`, `g_updateOffer`, `g_updateNoticeVersion` |
| 9446-9825 | Experimental features | 380 | yes; the undo (9529-9604, 9811-9825) also runs in Stable |  |
| 9827-10254 | Admin reasons, layout of Settings and G-SYNC | 430 | no |  |
| 10256-11703 | Motion tab | 1450 | yes; not 10586-10636 (load question), 10778-10833 (in-game shortcuts), 10918 (Stable's note) | `g_motionSwitch`, `g_motionRates` |
| 11705-12415 | HDR tab | 710 | no | `g_hdrDisplay`, `g_hdrModList`, `g_hdrFound`, `g_presetMessage` |
| 12417-12583 | Page layout, scrolling, theme change, control factories | 170 | no | `g_scroll` |
| 12585-12920 | Apps that flicker | 340 | 12705-12741 | `g_flickerList`, `g_flickerFixed`, `g_flickerPending` |
| 12923-13416 | Shortcut fields, lists, cap field, group drag, readouts | 490 | no |  |
| 13418-14053 | CreateSettingsControls: every control and tooltip | 640 | a few controls |  |
| 14055-14315 | Shortcut save, startup task, tray, start and stop of monitoring | 260 | no | `g_trayAdded` |
| 14317-14795 | Report, links, global shortcuts, window place | 480 | 14766-14785 |  |
| 14797-15241 | Portable storage, settings copy, restore, move to Program Files | 440 | no |  |
| 15243-15456 | Uninstall | 210 | no |  |
| 15458-16524 | Pictures and self checks | 1070 | test only |  |
| 16525-17181 | HandleCommand, HandleSlider, ColorStatic | 660 | motion cases |  |
| 17183-17664 | SettingsProc, wWinMain | 480 | a few cases |  |

### Window classes and custom controls

| Name | Used for |
| --- | --- |
| `Flatline.Settings` | Main window (SettingsProc) |
| `Flatline.Page` | One per tab, scrolls (PageSubclassProc); also the picture that follows a dragged overlay group |
| `Flatline.Overlay` | The layered overlay window (OverlayProc) |
| ButtonSubclassProc | All drawn buttons: tabs, segments, check boxes, sections, corners |
| WheelToPageSubclassProc | Sliders and lists: the wheel scrolls the page |
| HotkeySubclassProc, CenteredEditSubclassProc, CapEditSubclassProc | Text fields |
| CapReadoutSubclassProc, HandCursorSubclassProc | Clickable texts and links |
| CustomPaintSubclassProc | Overview tiles, frame time line, badge |
| FrameGraphSubclassProc, StatsTableSubclassProc, LatencyTableSubclassProc | Analyzer graph and tables |
| GroupGripSubclassProc | Handles that reorder the overlay groups |
| TooltipSubclassProc | Tooltips in the app's theme |
| `themed_dialog.cpp` | Its own window for every dialog |

### Threads

| Thread | Where | Lives |
| --- | --- | --- |
| UI, message loop and all drawing | wWinMain | always |
| NVIDIA driver settings | nvidia_drs.cpp:743 | always |
| Sensors | sensors.cpp:319 | always |
| Frame timing trace | presentation_etw.cpp:272 | while monitoring |
| Game start watch, a trace of its own | game_start_watch.cpp:114 | while needed |
| Loading into a game | pacer_host.cpp:356 | one per try |
| Reflex search in a game's files | reflex_scan.cpp:106 | one per game |
| Update check at start, check by hand, install | main.cpp:9209, 9240, 9276 | one per check |
| HDR mod list | main.cpp:12219 | one per search |
| Overlay folder watch | overlay_block.cpp:220 | Experimental only |

Results reach the UI thread by window messages: +1 tray, +2 window in front changed, +4 driver results, +7 update checked, +8 update installed, +9 game started, +10 Reflex found, +11 HDR mods read, +13 check at start done (`WM_APP` + number).

Timers of the main window: 1 sampling, 2 analyzer, 3 report message (8 s), 4 cap commit (400 ms), 5 save (500 ms), 6 toast, 8 check at start; 7 and 9 are Experimental.
