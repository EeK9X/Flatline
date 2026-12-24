# <img src="docs/icon.png" width="48" height="48" align="absmiddle" alt=""> Flatline

A Windows frame-rate limiter and frame-time analyzer for flat frame times with VRR/G-SYNC on, and as little OLED VRR flicker as the hardware allows.

- Caps the frame rate from inside the game or through the NVIDIA driver, set separately for each game.
- Shows what the frame rate hides: every frame's time, 1% lows, spikes, dropped frames and latency, live and in an overlay you can arrange.
- Changes the NVIDIA settings behind G-SYNC flicker on OLED screens, and puts the old ones back when you ask.
- Shows how your display and the game use HDR, and fixes HDR that looks gray or loses highlights.

Common questions: [anti-cheat](#does-it-work-in-games-with-anti-cheat), [Smooth and Low latency](#smooth-or-low-latency), [OLED flicker settings](#which-settings-help-with-oled-flicker), [how light it is](#how-light-is-it).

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

From version 1.96 on there is also a preview for Linux, not yet tried with real games: [Flatline for Linux](docs/LINUX.md).

## Quick start

1. Unzip the folder anywhere you can write to (for example `Documents\Flatline`) and run `Flatline.exe`.
2. Choose whether to keep a copy of your settings outside the folder. No copy is the default. Flatline is portable, so settings, logs and reports stay in its folder either way.
3. Start a game. The Overview tab shows its name and frame times.
4. Under Limiter, click **Recommended**. That caps a little below your screen's refresh rate (138 fps at 144 Hz), which keeps the game inside the VRR range. **Manual** takes any number you like.
5. If the frame-time graph still isn't flat, try a lower cap. No limiter can fix a frame the game itself delivers late, but a cap the game can always reach leaves fewer of them.

Flatline remembers the cap for each game.

## First run on Windows

Flatline isn't code-signed yet, so Windows may warn you the first time you run it.

- **"Windows protected your PC"** (Microsoft Defender SmartScreen): click **More info**, then **Run anyway**.
- **Smart App Control** (Windows 11): when it's on, Windows blocks apps that aren't signed. There's no Run anyway button and no way to allow a single app, so Flatline can't run on a PC with Smart App Control on.
- **Administrator prompt**: it shows "Publisher: Unknown". That's expected for an app that isn't signed.
- **Antivirus warnings**: some scanners flag Flatline. It's unsigned, and its limiter loads into games, which scanners treat as suspicious. Download it only from this repository, and compare the zip's SHA-256 with the one on the release page if you're unsure.

## Requirements

- Windows 10 or 11 (64-bit)
- Administrator rights. Windows asks each time Flatline starts, because only administrators can:
  - start the Windows event trace that measures frame timing (the one PresentMon and CapFrameX use);
  - load Flatline's frame limiter into games, many of which run with rights a normal app can't reach;
  - change the NVIDIA driver settings you ask for (old values are saved first);
  - start with Windows, if you turn that on: a scheduled task starts Flatline with these rights at sign-in without asking each time;
  - in the Experimental build, block overlay files or stop RGB/sensor services, only if you turn that on;
  - in the Experimental build, switch FreeSync or Radeon Chill on AMD cards, only if you turn that on (old values are saved first).

  Flatline installs no service or driver, starts with Windows only if you turn that on, and sends nothing anywhere: it goes online only to check for updates (once a day when it starts, unless you turn that off) and when you click **Find HDR mods**. Uninstall puts back everything it changed.

  Without administrator rights Flatline doesn't run at all: with no event trace it can't measure frames, and everything else builds on that. Settings > About > **Why administrator rights?** shows the same in the app.

## Common questions

### Does it work in games with anti-cheat?

Yes, but not with Flatline's own limiter. That one loads a DLL into the game, so it's for single-player games. When Flatline finds anti-cheat it keeps the DLL out and tells you.

| Your graphics card | What caps the game instead |
| --- | --- |
| NVIDIA | The NVIDIA driver's own frame cap. Flatline sets it for you, and it applies the next time the game starts. |
| AMD or Intel | The game's own limiter, or one in your graphics driver that you set yourself. Set **Settings > Limiter > Anti-cheat** to the game's limiter; Flatline then shows the number to enter in the game and checks that it holds. On AMD, the Experimental build can set the cap for you with Radeon Chill (**Cap with Radeon Chill** on the FreeSync tab). |

Motion clarity and the HDR features also run inside the game, so they can't be turned on there. In other games, Flatline warns you about the ban risk the first time you turn one of them on. Frame times and the overlay still work, because Flatline gets the timing from Windows and draws the overlay in a window of its own.

You can override the block for the limiter in a single game. Motion clarity and the HDR features then stay off until you turn them on and accept a warning for each. Don't do that online, because it can get you kicked or banned. Anti-cheat detection can also miss something, so for any online game, pick **Driver** or **Game** as the limiter method yourself.

### Smooth or Low latency?

Both hold the same cap with Flatline's own limiter. They wait at different moments.

- **Smooth** holds each finished frame until it's due. Motion is at its most even, with a little more input lag.
- **Low latency** waits before the game starts its next frame, so the frame uses newer input. It helps most when the graphics card is maxed out, and can cost a few percent of your fps there.

Start with Smooth for slower games and Low latency for fast ones.

### Which settings help with OLED flicker?

Many OLED screens change brightness slightly when the refresh rate jumps, and you see that as flicker. A steady cap is the first thing to try. After that, the G-SYNC tab has these on NVIDIA cards:

| Setting | What it's for |
| --- | --- |
| **Frame doubling** | At low frame rates the driver shows each frame twice, and the refresh rate jumps. **Only when needed** makes it wait until the game is below your screen's VRR minimum. |
| **Frame smoothing**, with its limit and strength | How much the driver evens out long and short frames. More means a steadier refresh and slightly more latency. |
| **Cursor refresh rate** | How often the screen refreshes for the mouse while a game is stalled, such as on a loading screen. A lower number flickers less, but the cursor gets choppier. |
| **Apps that flicker** | Turns G-SYNC off for desktop apps you pick, such as a browser or the Xbox app. Games keep it. |

The first three apply to every game once you restart the graphics driver from the same tab. Flatline saves the old values before it changes any of them. Flicker can get much better this way, but some screens will always show a little.

### How light is it?

I haven't benchmarked it yet, so I won't quote a number. Flatline is one program with no service or driver behind it, and it limits and measures only in games. **Measure input lag** costs a little extra CPU while the mouse moves, so it's off until you want it.

### Does it do black frame insertion?

The Experimental build can try, in DirectX 11 and 12 games. Steady motion on its Motion tab shows a new picture on every refresh, which makes movement sharper without flicker or a darker picture. Black frames and CRT beam are sharper still, but they flash 72 times a second on a 144 Hz display and dim the picture. They start only after your display has gone 2 minutes without a missed refresh, and one miss stops them. Don't use them if you have photosensitive epilepsy or flicker bothers you. If your monitor or TV flashes by itself (G-SYNC Pulsar, ULMB, its own black frames), Flatline can work together with that instead. None of this has been tried on a real graphics card yet.

### Do I need an NVIDIA card?

No. The limiter, measurements, overlay and HDR tools work on any card. The limiter runs in DirectX 9 to 12, Vulkan and OpenGL games, 32-bit ones included. What differs is what each driver lets Flatline do:

| | NVIDIA | AMD | Intel |
| --- | --- | --- | --- |
| Limiter, measurements, overlay, HDR | Yes | Yes | Yes |
| VRR range | You set it in Settings | Read from the driver | Read from the driver |
| Frame doubling, smoothing and cursor settings | Yes | No | No |
| VRR off for apps that flicker | Yes | Experimental build | No |
| Cap set in the driver | Yes | Experimental build | No |
| Driver low latency | Yes | No | No |

On AMD and Intel cards the G-SYNC tab is called FreeSync or VRR. Those parts are only tested against a stand-in driver so far, not a real card. If you own one, a report from Settings > About > **Send feedback** helps a lot.

If you turn on **Start with Windows**, Flatline offers to move itself to `C:\Program Files\Flatline Portable` first, settings included. It starts as administrator at sign-in, and files there can only be changed by an administrator. You can also keep it where it is.

## Updates

When Flatline starts it waits about 10 seconds and looks once for a newer version, at most once a day. That contacts GitHub (one small file), so GitHub sees your IP address; nothing runs between starts, and a newer version is only announced in Settings > About and on the tray icon, never downloaded or installed without you. Turn it off with **Settings > About > Check at startup**. You can also open Settings > About and click **Check for updates**; if a new version exists, click **Install update**. Your settings are kept. Settings > About > **Update channel** picks Stable (the default) or Experimental.

## Uninstall

Settings > General > **Uninstall Flatline** (or `Flatline.exe --uninstall`) asks whether to keep your settings or delete everything, and reverts every change Flatline made to the system, including NVIDIA and AMD driver settings. Deleting the folder also removes the app.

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
- AMD's [Display Library](https://github.com/GPUOpen-LibrariesAndSDKs/display-library) definitions: reading and switching FreeSync and Radeon Chill.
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
