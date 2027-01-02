# Experimental features

Features that exist only in the Experimental build (`-DFLATLINE_EXPERIMENTAL=ON`,
`Flatline-<version>-experimental-portable.zip`, `latest-experimental.json` on the `builds`
branch). Each has its own setting, off by default and labeled "(experimental)". Their undo
code is in both builds: turning a feature off, going back to Stable, starting the Stable
build, and uninstalling all put back what it changed. At most 3 features at a time; after
14 days EeK chooses: move to Stable, keep testing, or remove (after 45 days: Stable or
remove). A feature moves to Stable only with EeK's go.

| Feature | Added | Why Experimental (app rules criteria) |
| --- | --- | --- |
| **1. Game-time cleanup** (one feature, EeK 2026-12-10). Keep overlays out of games: deny "execute" to INTERACTIVE on the chosen overlays' DLLs, re-blocked when the overlay app updates. Stop RGB and sensor apps: services to Manual and stopped, startup entries off, Restore puts back the noted state. Before and after: compares each game's sessions in `Data\sessions.csv` before and after the last experimental change (3+ sessions of 60 s or more each side, medians) | 2026-12-06 (1.48) | (1) changes file permissions, services and startup entries outside the app folder; (4) CI can't test it against real overlays, apps and games; (10) new design |
| **2. Motion clarity, rebuilt**: "Motion clarity (experimental)" on the Motion tab. Black frames and CRT beam shown by Flatline's own presenter thread and window inside the game, one picture per refresh, paced by the display (docs/MOTION_CLARITY.md, section 0). Direct3D 11 and 12, borderless or windowed. Off in every build since 1.56 after flicker, half-lit screens and frame drops. Black frames and CRT beam only measured from 1.64 to 1.97. Since 1.98 (EeK, 2026-12-23) they strobe here, after their flicker warning and only while the display passes the check. **Steady motion** (1.97) shows a new picture on every refresh, moved on from the game's newest frame, and darkens nothing, so it runs in this build. **With the display's strobing** (1.99) works with a display that flashes by itself: offered only after the display's test picture (Set up display strobing), a picture of its own for every flash, or a watch on the frame rate with G-SYNC Pulsar | 2026-12-11 (1.60) | flicker; per-frame work in the game; a window, device and thread of Flatline's own inside the game; CI can't test it on a real graphics card and display; EeK won't validate it by eye |
| **3. Lower the cap in heavy scenes**: "Lower the cap in heavy scenes (experimental)" on the Overview, saved per game. Your cap stays the highest value; when the game can't hold it, Flatline's limiter steps down (at most 4 steps, to the lowest cap picked beside the box) and goes back up after 15 seconds with room. DirectX 9 to 12, Vulkan and OpenGL (1.95; 1.90 had DirectX 11 and 12 only), Flatline's limiter only (`src/core/load_cap.h`) | 2026-12-23 (1.90) | per-frame work in the game (a GPU fence or marker, and one frame in 8 timed); CI can't test real games; new behavior of the frame rate |
| **4. AMD switches** (a 4th feature by EeK's choice, 2026-12-23). On the FreeSync tab (the G-SYNC tab on an AMD card): **Apps that flicker** turns FreeSync off on the app's screen while a checked app is in front. **Cap with Radeon Chill** holds the cap where NVIDIA cards use the driver cap (games with anti-cheat, or Method: Driver): Radeon Chill with both limits at the cap, for the whole card, while the game runs | 2026-12-23 (1.93) | changes driver settings; the screen can go black for a moment; only tested against a stand-in driver, no AMD card yet |
| **5. CPU temperature** (a 5th feature, approved by EeK 2027-01-02). The overlay's CPU temperature (Overlay > Items > CPU) is read from a monitoring tool when one runs, else from Windows' ACPI sensor; "Windows only" asks no tool. Stable keeps System temp (ACPI) (`src/core/cpu_temp.h`). Off until checked; where System temp was checked before, Automatic applies at once (the plan EeK approved 2027-01-02) | 2027-01-02 (2.24) | reads other tools' data, and CI can't run those tools |
| **6. Hide tearing** (a 6th feature, asked for by EeK, 2027-01-02). "Hide tearing (experimental)" on the Overview, saved per game; its way, whole frames or the tear line, under Settings > Limiter. Flatline's limiter follows the display's refreshes instead of a timer (`src/core/tear_hide.h`, `src/pacer/display_clock.h`) and tells DirectX 10 to 12 and OpenGL to swap whole frames. Leaves displays with G-SYNC or FreeSync running alone | 2027-01-02 (2.24) | per-frame work in the game; changes how the game's frames reach the display; CI has no real display to test it on |

Check-in dates: feature 1: 2026-12-20 (14 days), 2027-01-20 (45 days). Feature 2: 2026-12-25, 2027-01-25.
Feature 3: 2027-01-06, 2027-02-06. Feature 4: 2027-01-06, 2027-02-06, and it needs reports from AMD owners first.
Features 5 and 6: 2027-01-16, 2027-02-16; 6 needs reports from people with a fixed refresh rate.
EeK won't test the overlay, RGB app and before/after parts of feature 1 by hand, so its check-in rests on the
automated tests (unit tests and the Experimental UI tests on CI) and what they cover.

**Motion clarity always stays marked experimental** (EeK, 2026-12-23; shorter name 2026-12-29). Everything on the Motion tab keeps
that mark, and the switch at the top keeps its exact words, "Motion clarity (experimental)",
even if it moves to Stable or Flatline ever has a single build, so people know it isn't fully battle-tested.

## Moved to Stable

| Feature | Version | Where |
| --- | --- | --- |
| In-game shortcuts | 1.88 (EeK, 2026-12-23) | Settings > Shortcuts |
| NVIDIA driver low latency | 1.88 (EeK, 2026-12-23) | Overview, a choice under Pacing for each game (since 2.11) |
| Prefer layered on DXGI swapchain | 1.88 (EeK, 2026-12-23) | G-SYNC tab |

They are still off by default. When a feature moves, its settings lose the "exp." prefix in
`Flatline.ini` and carry over (`src/core/moved_settings.h`; the present method has none, its noted
old driver value says whether it is on), and going back to Stable no longer
turns it off.

## Publishing

Publish an Experimental build only while this table has features. Then every Stable release also gets
an Experimental build (Stable plus the test features, same version), and its notes list the features
with where to turn each on; a release with only fixes says "Same as Stable x.y, no new experimental
changes" and still lists them. The notes go under "### Experimental" in `docs/CHANGES.md`. When the table is
empty, write "none" there: publishing then takes the Experimental files off `builds`, and the app gives the
Experimental channel Stable and says "No experimental features right now" (1.70).

## How each one is undone

- **Overlays**: Flatline's mark is one access-denied entry for S-1-5-4 with exactly the
  FILE_EXECUTE right, set on the file itself. Undo removes that entry and nothing else, on the
  files noted in `exp.overlayblock.files` and on any file in the overlays' usual folders that
  still carries it, so undo works even without the note.
- **Background apps**: `exp.bgapps.state` notes each service's start type (and delayed start)
  and whether it ran, and each startup entry's previous StartupApproved bytes. Restore writes
  those back (or removes the value when there was none) and starts the services that ran.
- **Lower the cap in heavy scenes**: nothing is changed outside the game's limiter. Unchecking the box
  gives the normal cap back with the game's next frame. The Stable build never asks the limiter for it;
  the game keeps its two profile lines (`load-cap`, `load-cap-low`), which do nothing there. The saved
  cap itself is never written.
- **Hide tearing**: nothing is changed outside the game. Turned off, the normal cap is back with the game's next frame,
  and OpenGL gets the game's own swap interval back. The Stable build never asks the limiter for it; the profile line
  (`hide-tearing`) does nothing there.
- **AMD switches**: the driver's old values are written to `Data\amd-backup.ini` before each change and put
  back when the app leaves the front, the game closes, Flatline closes or Windows shuts down. After a crash
  the next start does it, in both builds, and so does uninstalling. A value that no longer holds what Flatline
  set (changed in AMD Software since) is left alone (`src/core/gpu_apis.h`).
- **Motion clarity**: nothing is changed outside the game. Unchecking the box (or the shortcut,
  closing the game, or starting the Stable build) removes Flatline's window and thread with the
  game's next frame; the game presents as before. Each game's saved mode stays in its profile
  and does nothing while the box is unchecked. The 120 Hz display switch for 60 fps games is put
  back when the game closes or the mode goes off, as before.
