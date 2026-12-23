# Flatline

A Windows frame-rate limiter and frame-time analyzer for flat frame times with VRR/G-SYNC on, and as little OLED VRR flicker as the hardware allows.

## Screenshots

Flatline at 4K, Dark theme, with sample data (made-up game and values). Click a picture for full size.

<table>
<tr>
<td width="50%" valign="top"><a href="docs/screenshots/overview.png"><img src="docs/screenshots/overview.png" width="400" alt="Overview tab: FPS 138, 1% low 131, frame time 7.2 ms, a flat frame-time graph, and the limiter on Recommended with Flatline's method"></a><br><b>Overview</b>: live FPS, 1% low and frame time for the game in front, with Flatline's own frame limiter set per game.</td>
<td width="50%" valign="top"><a href="docs/screenshots/analyzer.png"><img src="docs/screenshots/analyzer.png" width="400" alt="Analyzer tab: frame-time graph with display and present lines, and a table of frame metrics for the last 10 seconds and the whole session"></a><br><b>Analyzer</b>: a frame-time graph and every figure of the session: dropped frames, 1% lows, display rate, flatness, spikes and LFC.</td>
</tr>
<tr>
<td width="50%" valign="top"><a href="docs/screenshots/overlay.png"><img src="docs/screenshots/overlay.png" width="400" alt="Overlay tab: corner, margin, graph span, update rate, OLED care, style and colors of the in-game overlay"></a><br><b>Overlay</b>: choose what the in-game overlay shows, where it sits and how often it updates.</td>
<td width="50%" valign="top"><a href="docs/screenshots/gsync.png"><img src="docs/screenshots/gsync.png" width="400" alt="G-SYNC tab: frame doubling, frame smoothing and cursor refresh rate settings for an NVIDIA GeForce RTX 4090"></a><br><b>G-SYNC</b>: NVIDIA driver settings that reduce G-SYNC flicker on OLED screens, backed up first and undone with one click.</td>
</tr>
<tr>
<td width="50%" valign="top"><a href="docs/screenshots/hdr.png"><img src="docs/screenshots/hdr.png" width="400" alt="HDR tab: the display's HDR brightness values, the game's HDR source (RenoDX), and fixes for HDR games"></a><br><b>HDR</b>: what your display and the game use for HDR, and fixes for HDR that looks gray or loses highlights.</td>
<td width="50%" valign="top"><a href="docs/screenshots/settings.png"><img src="docs/screenshots/settings.png" width="400" alt="Settings tab with the Display section open: the VRR minimum slider at 48 Hz, and the other sections collapsed"></a><br><b>Settings</b>: everything else in sections you open as needed, such as your screen's VRR range.</td>
</tr>
</table>

## Download

Get `Flatline-<version>-portable.zip` from the [latest release](https://github.com/EeK9X/Flatline/releases/latest). The Experimental build is there too (`Flatline-<version>-experimental-portable.zip`), and each release lists the SHA-256 of its zips if you want to check the download.

## First run on Windows

Flatline isn't code-signed yet, so Windows may warn you the first time you run it.

- **"Windows protected your PC"** (Microsoft Defender SmartScreen): click **More info**, then **Run anyway**.
- **Smart App Control** (Windows 11): when it's on, Windows blocks apps that aren't signed. There's no Run anyway button and no way to allow a single app, so Flatline can't run on a PC with Smart App Control on.
- **Administrator prompt**: it shows "Publisher: Unknown". That's expected for an app that isn't signed.

## Requirements

- Windows 10 or 11 (64-bit)
- Administrator rights. Windows asks each time Flatline starts, because only administrators can:
  - start the Windows event trace that measures frame timing (the one PresentMon and CapFrameX use);
  - load Flatline's frame limiter into games, many of which run with rights a normal app can't reach;
  - change the NVIDIA driver settings you ask for (old values are saved first);
  - start with Windows, if you turn that on: a scheduled task starts Flatline with these rights at sign-in without asking each time;
  - in the Experimental build, block overlay files or stop RGB/sensor services, only if you turn that on.

  Flatline installs no service or driver, starts with Windows only if you turn that on, and sends nothing anywhere: it goes online only to check for updates (once a day when it starts, unless you turn that off) and when you click **Find HDR mods**. Uninstall puts back everything it changed.

  Without administrator rights Flatline doesn't run at all: with no event trace it can't measure frames, and everything else builds on that. Settings > About > **Why administrator rights?** shows the same in the app.

## Install

1. Unzip the folder anywhere you can write to (for example `Documents\Flatline`).
2. Run `Flatline.exe`.

Flatline is portable: settings, logs and reports stay in its folder. On first start it asks whether to keep a copy of your settings outside the folder (`%APPDATA%\Flatline Settings`, a folder you pick, or no copy, the default).

## Updates

When Flatline starts it waits about 10 seconds and looks once for a newer version, at most once a day. That contacts GitHub (one small file), so GitHub sees your IP address; nothing runs between starts, and a newer version is only announced in Settings > About and on the tray icon, never downloaded or installed without you. Turn it off with **Settings > About > Check at startup**. You can also open Settings > About and click **Check for updates**; if a new version exists, click **Install update**. Your settings are kept. Settings > About > **Update channel** picks Stable (the default) or Experimental.

## Uninstall

Settings > General > **Uninstall Flatline** (or `Flatline.exe --uninstall`) asks whether to keep your settings or delete everything, and reverts every change Flatline made to the system, including NVIDIA driver settings. Deleting the folder also removes the app.

## Features and details

Everything Flatline measures and changes, tab by tab: [docs/DETAILS.md](docs/DETAILS.md). Flatline measures stutter and smooths it out; to find what causes a stutter (a driver, shader compiling, disk reads), run [Stuttometer](https://github.com/xdr0p/stuttometer) alongside it. Experimental features: [EXPERIMENTAL.md](EXPERIMENTAL.md). Files it writes: [docs/FILES.md](docs/FILES.md).

## Build from source

Install Visual Studio 2026 (or 2022) with "Desktop development with C++", then double-click `build-release.cmd`. It builds the program, runs the unit tests and prints where `Flatline.exe` is. The unit tests also build on Linux with CMake.

## License

Copyright © 2026 EeK9X. Licensed under the GNU General Public License v3.0 (GPL-3.0). See [LICENSE.txt](LICENSE.txt). Shared copies and changed versions must stay under GPL-3.0 with their source code.

## Code signing policy

Flatline isn't code-signed yet. Who approves releases, what will be signed and what goes online: [docs/CODE_SIGNING_POLICY.md](docs/CODE_SIGNING_POLICY.md).

## Credits

Developed by EeK9X. Support: [ko-fi.com/eek9x](https://ko-fi.com/eek9x).

Found a bug or have an idea? **Settings > About > Send feedback** opens a new GitHub issue with your Flatline and Windows versions filled in. You can edit it before you submit, and nothing is sent until you do (it needs a free GitHub account).

Flatline builds on other people's work. Thank you to everyone here.

**Code and formulas in Flatline** (versions and licenses: [third_party/README.md](third_party/README.md))

- [PresentMon](https://github.com/GameTechDev/PresentMon) by Intel: frame timing. It includes three fixes from CapFrameX's [CXPresentMon](https://github.com/DevTechProfile/CXPresentMon) and needs [cereal](https://github.com/USCiLab/cereal) and [concurrentqueue](https://github.com/cameron314/concurrentqueue).
- [MinHook](https://github.com/TsudaKageyu/minhook), [NVAPI](https://github.com/NVIDIA/nvapi) and [Vulkan-Headers](https://github.com/KhronosGroup/Vulkan-Headers): the in-game limiter and the NVIDIA settings.
- [CapFrameX](https://github.com/CXWorld/CapFrameX): the overlay's OLED pixel shift. The Tiles overlay style follows its design.
- [CRT beam simulator](https://github.com/blurbusters/crt-beam-simulator) by Mark Rejhon (Blur Busters) and Timothy Lottes, and Lottes' rolling black frame shaders: the CRT beam in motion clarity.
- [PumboAutoHDR](https://github.com/Filoppi/PumboAutoHDR) by Filippo Tarpini: the highlight curve in "Make this game HDR", with a color blend by MaxG3D.

**Ideas only, no code copied**

- [ReLimiter](https://github.com/RankFTW/ReLimiter) and [LatencyFleX](https://github.com/ishitatsuyuki/LatencyFleX): Low latency pacing.
- RTSS (RivaTuner Statistics Server) and [Special K](https://github.com/SpecialKO/SpecialK): limiting from inside the game, and letting NVIDIA's driver pace the frames.
- [Stuttometer](https://github.com/xdr0p/stuttometer): leaving pauses out of the stats, and counting uneven pacing.
- [stutter-guard](https://github.com/Kareem-Shabaka/stutter-guard): flagging frame data that Windows dropped, and finding the second Windows setting that turns MPO off.
- [ZeroHook](https://github.com/GS-ZeroHook/ZeroHook): the wider "Check other apps" list, and blocking overlays.
- [NvidiaGsyncTweaks](https://github.com/Orbmu2k/NvidiaGsyncTweaks) by Orbmu2k, and u/PykeFeed on Reddit: research behind the G-SYNC tab.
- [Luma](https://github.com/Filoppi/Luma-Framework) by Filippo Tarpini: HDR.
- [BFI Presenter](https://github.com/artzox/BFI-Presenter) and [ShaderBeam](https://github.com/mausimus/ShaderBeam): motion clarity.

Is something missing? Please open an issue and I'll add it.
