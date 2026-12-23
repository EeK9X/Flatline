# Changes

The notes of each version, for the update dialog and the GitHub release. Merging a new version into main publishes it with
its section here (`tools/release-files.sh`), and `tools/lint.sh` fails when the version in `CMakeLists.txt` has none.
Say what changed for people using Flatline, one short line each. "none" under Stable makes an Experimental-only version;
"none" under Experimental means there are no experimental features.

## 1.96
### Stable
- New: a preview of Flatline for Linux, with a frame limiter and frame-time reports for Vulkan games and for Windows games on Proton. It has not been tried with real games yet, so reports are welcome
- Security fix for Windows: Flatline could load a fake copy of a few Windows system files if another program had put one in Flatline's folder. It now always uses the ones in Windows' own folder

### Experimental
- Nothing new to test
- Still being tested, off by default: Lower the cap in heavy scenes (Overview, under Pacing); Radeon Chill cap and Apps that flicker, AMD cards only (FreeSync tab); keep overlays out of games, stop RGB and sensor apps, before and after (Settings > Experimental)
- Motion clarity (Motion tab) still only measures: nothing is darkened or strobed
- Includes everything in Stable 1.96

## 1.95
### Stable
- Fixed: Low latency pacing could hold DirectX 10 games to a low frame rate. Flatline took them for DirectX 11 games and waited for an answer from the graphics card that never came. The overlay now says DirectX 10 for them as well
- The text size slider is now a plain line with the circle, without dots at each step. The five sizes are the same

### Experimental
- Lower the cap in heavy scenes now also works in DirectX 9 and 10, OpenGL 3.2 or newer, and Vulkan. A Vulkan game that was already running needs one restart. Not yet tried in real games, so reports are welcome (Settings > About > Send feedback)
- Still being tested, off by default: Lower the cap in heavy scenes (Overview, under Pacing); Radeon Chill cap and Apps that flicker, AMD cards only (FreeSync tab); keep overlays out of games, stop RGB and sensor apps, before and after (Settings > Experimental)
- Motion clarity (Motion tab) still only measures: nothing is darkened or strobed. The report (Ctrl+Alt+D) says whether strobing would be safe on your display
- Includes everything in Stable 1.95

## 1.94
### Stable
- Start with Windows now offers to move Flatline to Program Files first, with its settings, logs and reports. Only an administrator can change files there. If you already use Start with Windows, Flatline asks once, when you open it
- Links, the license and Windows settings pages open without Flatline's administrator rights
- Restore from a folder leaves out a reports folder on another computer, unless it's the one you already use
- Smaller checks on the files Flatline loads and reads

### Experimental
- Nothing new to test
- Still being tested, off by default: Lower the cap in heavy scenes (Overview, under Pacing); Apps that flicker and Cap with Radeon Chill for AMD cards (FreeSync tab); keep overlays out of games, stop RGB and sensor apps, before and after (Settings > Experimental)
- Motion clarity (Motion tab) still only measures: nothing is darkened or strobed
- Includes everything in Stable 1.94

## 1.93
### Stable
- On AMD and Intel cards the G-SYNC tab is now called FreeSync or VRR. It shows the card, whether VRR is on and its range, as the driver reports them, and what you can change by hand on AMD. The NVIDIA-only lists and buttons are hidden there. Not yet tried on a real AMD or Intel card, so reports are welcome (Settings > About > Send feedback)
- Fixed: Flatline could think a closed game was still running

### Experimental
- New, AMD cards only, off by default, on the FreeSync tab. Apps that flicker: FreeSync turns off while an app you check is in front. Cap with Radeon Chill: the driver holds the cap in games with anti-cheat, for the whole card while the game runs. Your own settings come back afterwards. Neither has run on a real AMD card yet
- Lower the cap in heavy scenes: it no longer drops right after a loading screen, and it finds its way back up when the graphics card has slowed itself down
- Still being tested, off by default: Lower the cap in heavy scenes (Overview, under Pacing); keep overlays out of games, stop RGB and sensor apps, before and after (Settings > Experimental)
- Motion clarity (Motion tab) still only measures: nothing is darkened or strobed. The report (Ctrl+Alt+D) says whether strobing would be safe on your display
- Includes everything in Stable 1.93
