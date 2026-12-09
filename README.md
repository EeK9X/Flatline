# Flatline

A Windows frame-rate limiter and frame-time analyzer for flat frame times with VRR/G-SYNC on, and as little OLED VRR flicker as the hardware allows.

## Download

Get `Flatline-<version>-portable.zip` from the [`builds` branch](https://github.com/EeK9X/Flatline/tree/builds). `latest.json` there lists the current version and its SHA-256, if you want to check the download.

## Requirements

- Windows 10 or 11 (64-bit)
- Administrator rights: Windows only lets administrators start the event trace that measures frame timing, so Flatline asks each time it starts.

## Install

1. Unzip the folder anywhere you can write to (for example `Documents\Flatline`).
2. Run `Flatline.exe`.

Flatline is portable: settings, logs and reports stay in its folder. On first start it asks whether to keep a copy of your settings outside the folder (`%APPDATA%\Flatline Settings`, a folder you pick, or no copy, the default).

## Updates

Flatline never checks for updates on its own. Open Settings > About and click **Check for updates**; if a new version exists, click **Install update**. Your settings are kept. Settings > About > **Update channel** picks Stable (the default) or Experimental.

## Uninstall

Settings > General > **Uninstall Flatline** (or `Flatline.exe --uninstall`) asks whether to keep your settings or delete everything, and reverts every change Flatline made to the system, including NVIDIA driver settings. Deleting the folder also removes the app.

## Features and details

Everything Flatline measures and changes, tab by tab: [docs/DETAILS.md](docs/DETAILS.md). Experimental features: [EXPERIMENTAL.md](EXPERIMENTAL.md). Files it writes: [docs/FILES.md](docs/FILES.md).

## Build from source

Install Visual Studio 2026 (or 2022) with "Desktop development with C++", then double-click `build-release.cmd`. It builds the program, runs the unit tests and prints where `Flatline.exe` is. The unit tests also build on Linux with CMake.

## License

Copyright © 2026 EeK9X. Licensed under the GNU General Public License v3.0 (GPL-3.0). See [LICENSE.txt](LICENSE.txt). Shared copies and changed versions must stay under GPL-3.0 with their source code.

## Credits

Developed by EeK9X. Support: [ko-fi.com/eek9x](https://ko-fi.com/eek9x).

Third-party code (PresentMon, cereal, concurrentqueue, MinHook, NVAPI, Vulkan-Headers) and ported formulas (CapFrameX, Blur Busters CRT beam simulator, Timothy Lottes' rolling black frames) are listed with their licenses in [third_party/README.md](third_party/README.md).
