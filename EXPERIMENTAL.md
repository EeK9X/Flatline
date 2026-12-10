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
| **2. Prefer layered on DXGI swapchain**: sets NVIDIA's global "Vulkan/OpenGL present method" (G-SYNC tab check box; the read-only check and suggestion are in Stable) | 2026-12-07 (1.53) | (1) driver setting change; (4) CI can't test it on an NVIDIA driver |
| **3. NVIDIA driver low latency**: "Let the NVIDIA driver pace Low latency" (Settings > Limiter). In Low latency pacing with a cap, FlatlinePacer.dll hands the cap to the NVIDIA driver (NvAPI_D3D_SetSleepMode with low latency mode on and the cap as minimum frame interval, NvAPI_D3D_Sleep once per frame after Present), as RTSS's NVIDIA Reflex limiter mode does. NVIDIA, 64-bit Direct3D 11 and 12 only; games with their own Reflex are left alone | 2026-12-10 (1.57) | (1) driver behavior change; (4) CI can't test it on an NVIDIA driver; per-frame work |

Check-in dates: features 1 and 2: 2026-12-20 (14 days), 2027-01-20 (45 days). Feature 3: 2026-12-24, 2027-01-24.
EeK won't test the overlay, RGB app and before/after parts of feature 1 by hand, so its check-in rests on the
automated tests (unit tests and the Experimental UI tests on CI) and what they cover.

## How each one is undone

- **Overlays**: Flatline's mark is one access-denied entry for S-1-5-4 with exactly the
  FILE_EXECUTE right, set on the file itself. Undo removes that entry and nothing else, on the
  files noted in `exp.overlayblock.files` and on any file in the overlays' usual folders that
  still carries it, so undo works even without the note.
- **Present method**: `Data\present-method-backup.ini` notes the global profile's name and its
  old value (or that it had none). Undo writes that value back, restores NVIDIA's predefined
  one, or removes the profile's own value so the driver default (Auto) applies.
- **Background apps**: `exp.bgapps.state` notes each service's start type (and delayed start)
  and whether it ran, and each startup entry's previous StartupApproved bytes. Restore writes
  those back (or removes the value when there was none) and starts the services that ran.
- **NVIDIA driver low latency**: nothing is stored in the driver; its sleep mode lasts only while
  the game runs. Unchecking the box or leaving Low latency sets low latency mode off and the
  interval to 0 on the next frame. A game whose own Reflex is on is never touched.
