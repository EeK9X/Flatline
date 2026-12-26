Flatline (Rust preview)

A preview of Flatline rewritten in Rust. It's unfinished and hasn't been tried on a real PC with a real game yet. It does what the Stable version 2.06 does, except for what is listed under "Not in this preview".

It runs next to the normal Flatline and doesn't touch it: it has its own folder, settings and startup entry.

Start
1. Unzip the folder somewhere you can write to, such as Documents.
2. Run Flatline-Rust.exe. It isn't code-signed, so Windows may show "Windows protected your PC": click More info, then Run anyway. With Smart App Control on, Windows blocks it and there is no way around that.
3. Windows asks for administrator rights. Settings > About > "Why administrator rights?" says what they are for.
4. To bring your settings and caps along: Settings > General > Import settings, then pick your Flatline folder. That folder is only read.

While the normal Flatline is open, this one leaves the caps of your games to it. Close the normal one to try the limiter here.

The limiter and the HDR fixes load into the game. Use them in single-player games only.

Updates
It asks GitHub once a day, when it starts, whether there is a newer preview. It never downloads or installs one by itself. You can turn that off in Settings > About.

Not in this preview
- Anything newer than 2.06
- The Experimental features: motion clarity, FreeSync and Radeon Chill switches, blocking overlays, stopping background apps
- Moving itself to Program Files for Start with Windows
- Settings from Flatline 1.8 or older. Open them once in a current Flatline, then import

Remove it
Settings > General > Uninstall Flatline. It puts back every change it made to Windows and the NVIDIA driver, and asks whether to keep your settings. Files it didn't make stay.

Problems: https://github.com/EeK9X/Flatline/issues (please say it's the Rust preview)
Source code: https://github.com/EeK9X/Flatline/tree/rust
License: GPL-3.0, see LICENSE.txt. Other people's software in it: THIRD-PARTY.txt
