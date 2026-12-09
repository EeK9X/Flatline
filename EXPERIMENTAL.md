# Experimental features

Features that exist only in the Experimental build (`-DFLATLINE_EXPERIMENTAL=ON`,
`Flatline-<version>-experimental-portable.zip`, `latest-experimental.json` on the `builds`
branch). Each has its own setting, off by default and labeled "(experimental)". Their undo
code is in both builds: turning a feature off, going back to Stable, starting the Stable
build, and uninstalling all put back what it changed. At most 3 features at a time (EeK allowed a 4th on 2026-12-07); after
14 days EeK chooses: move to Stable, keep testing, or remove (after 45 days: Stable or
remove). A feature moves to Stable only with EeK's go.

| Feature | Added | Why Experimental (app rules criteria) |
| --- | --- | --- |
| Keep overlays out of games: deny "execute" to INTERACTIVE on the chosen overlays' DLLs, re-blocked when the overlay app updates (folder watch while Flatline is open, and at start) | 2026-12-06 (1.48) | (1) changes file permissions outside the app folder; (4) CI can't test it against real overlays and games; (10) new design |
| Stop RGB and sensor apps: services to Manual and stopped, startup entries off (Task Manager's switch), Restore puts back the noted state | 2026-12-06 (1.48) | (1) changes services and startup entries; (4) needs the real apps; may affect fan or pump control |
| Prefer layered on DXGI swapchain: sets NVIDIA's global "Vulkan/OpenGL present method" (G-SYNC tab check box; the read-only check and suggestion are in Stable) | 2026-12-07 (1.53) | (1) driver setting change; (4) CI can't test it on an NVIDIA driver. A 4th feature with EeK's go (2026-12-07) |
| Before and after: compares each game's sessions in `Data\sessions.csv` before and after the last experimental change (3+ sessions of 60 s or more each side, medians) | 2026-12-06 (1.48) | (10) new design; EeK asked for it with the two features above |

Check-in dates: 2026-12-20 (14 days), 2027-01-20 (45 days).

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
