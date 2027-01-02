# Changes

The notes of each version, for the update dialog and the GitHub release. Merging a new version into main publishes it with
its section here (`tools/release-files.sh`), and `tools/lint.sh` fails when the version in `CMakeLists.txt` has none.
Say what changed for people using Flatline, one short line each. "none" under Stable makes an Experimental-only version;
"none" under Experimental means there are no experimental features.

## 2.25
### Stable
- A tidier window: explanations moved into tooltips, so point at a setting to read about it. Warnings and things you need to act on stay on screen
- "Learn more" links appear only where a tooltip isn't enough, and the Guide link is in Settings > About
- Switches no longer have the word "On" or "Off" beside them. Screen readers still say it
- "Not a game" is now called "Ignore"
- In Settings > Detection, "Ignored apps" and "Never ignored" are lists of check boxes instead of text boxes. Your lists are kept
- "Apps that flicker" on the G-SYNC tab is now "Flicker fix", with a switch for each app. Your apps are kept
- "Prefer layered on DXGI swapchain" is now a switch
- Features that load into the game show one short line: "Warning: may trigger anti-cheat in online games"
- HDR tab: shorter names, such as Brighter and Peak
- New: Settings > General > View > Expanded opens a wider window with the settings side by side. Compact, the window you know, stays the default
- New: press Alt+O in a game to open Flatline over it, and again to go back. Change or clear it in Settings > Shortcuts
- Fixed: buttons, check boxes and switches flickered when the pointer moved over them
- Fixed: after a shortcut or the tray menu opened another tab, the keyboard still went to a control on the old one
- Fixed: "Fix this game's HDR" did nothing in some DirectX 11 and 12 games
- Fixed: starting a game with "Make this game HDR" on now turns Windows HDR on, instead of asking you to restart every time

### Experimental
- New: Settings > General > View > Expanded opens a wider window with the settings side by side. Compact, the window you know, stays the default
- Motion tab: the running game has its own switch beside its name, replacing the switch for all games. Games where motion clarity was off stay off
- Motion tab: your other games are in a list with a switch each. Sort it by last played, name or date added, and show all games, or only those on or off
- Click a game in that list to change its settings without starting it
- Motion tab: display type, gamma, Split screen and strobing are now under Display settings
- The Alt+M shortcut moved to Settings > Shortcuts
- A tidier window: explanations moved into tooltips, so point at a setting to read about it. Warnings and things you need to act on stay on screen
- "Learn more" links appear only where a tooltip isn't enough, and the Guide link is in Settings > About
- Switches no longer have the word "On" or "Off" beside them. Screen readers still say it
- "Not a game" is now called "Ignore"
- In Settings > Detection, "Ignored apps" and "Never ignored" are lists of check boxes instead of text boxes. Your lists are kept
- "Apps that flicker" on the G-SYNC tab is now "Flicker fix", with a switch for each app. Your apps are kept
- "Prefer layered on DXGI swapchain" is now a switch
- Features that load into the game show one short line: "Warning: may trigger anti-cheat in online games"
- HDR tab: shorter names, such as Brighter and Peak
- Lower the cap is now a switch, and its fps box shows only while it is on
- Radeon Chill cap is now a switch (AMD cards, still not tried on a real one)
- Fixed: after a shortcut or the tray menu opened another tab, the keyboard still went to a control on the old one
- Still being tested, off by default: Lower the cap and Hide tearing (Overview, under Pacing); CPU temperature (Overlay tab); Radeon Chill cap and Flicker fix, AMD cards only (FreeSync tab); keep overlays out of games, stop RGB and sensor apps, before and after (Settings > Experimental); motion clarity (Motion tab)
- Includes everything in Stable 2.25

## 2.24
### Stable
none

### Experimental
- New: press Alt+O in a game to open Flatline over it, and again to go back
- Change or clear the shortcut in Settings > Shortcuts. It starts empty if Alt+O is already one of your Flatline shortcuts
- The overlay's CPU group has CPU temperature, read from HWiNFO, Core Temp, MSI Afterburner, AIDA64, Libre Hardware Monitor or GPU-Z, else Windows' sensor. Or pick Windows only
- New Hide tearing switch on the Overview, for screens without G-SYNC or FreeSync. The screen gets whole frames only, each just before its refresh, so there's less lag than with V-Sync and nothing to tune. Turn V-Sync off in the game
- It keeps working when the graphics card is almost maxed out. If a game can't reach your refresh rate, lower its settings or set a manual cap of half the rate
- It works in DirectX 10, 11, 12 and OpenGL. DirectX 9 and Vulkan games place the tear line between two refreshes instead, as RTSS scanline sync does
- To use RTSS's way in every game: Settings > Limiter > Hide tearing. It has the least lag, tears when the graphics card is maxed out, and comes with a slider that moves the line
- Tested with simulated screens so far. If it tears or stutters for you, please export a report and send it
- Motion clarity (experimental) now works in Vulkan games, HDR ones included. Turn it on for the game, restart the game once, and run it borderless or windowed
- Vulkan motion clarity has only been tested with a software graphics driver, not on a real graphics card. If it doesn't work, export a report (Settings > Reports) and send it
- Phosphor's filter doesn't show in a Vulkan game yet while motion clarity runs in it
- Split screen on the Motion tab shows a line and labels, so you can tell the halves apart. During the display check, it counts down
- Fixed: with Steady motion, menu highlights, scrolling text and parts of pixel art characters juddered when moving up or down
- Fixed: the display check of Black frames and CRT beam could end early because of a stumble right after you pick a mode. A failing check takes about half a minute
- Fixed: starting a game with "Make this game HDR" on now turns Windows HDR on, instead of asking you to restart every time
- Fixed: buttons, check boxes and switches flickered when the pointer moved over them
- Still being tested, off by default: Lower the cap in heavy scenes (Overview, under Pacing); Radeon Chill cap and Apps that flicker, AMD cards only (FreeSync tab); keep overlays out of games, stop RGB and sensor apps, before and after (Settings > Experimental); motion clarity (Motion tab)
- Includes everything in Stable 2.19

## 2.23
### Stable
none

### Experimental
- Fixed: motion clarity wouldn't start in some DirectX 11 and 12 games. Reported for Metroid Prime Origins, not tested in the game itself yet
- Fixed: motion clarity turned G-SYNC off in games where it can't run, such as Vulkan games. Open the game once with Flatline running, then restart it to get G-SYNC back
- Fixed: "Fix this game's HDR" did nothing in some DirectX 11 and 12 games
- Fixed: the Motion tab called DirectX 10 games DirectX 12
- Still being tested, off by default: Lower the cap in heavy scenes (Overview, under Pacing); Radeon Chill cap and Apps that flicker, AMD cards only (FreeSync tab); keep overlays out of games, stop RGB and sensor apps, before and after (Settings > Experimental); motion clarity (Motion tab)
- Includes everything in Stable 2.19

## 2.22
### Stable
none

### Experimental
- NVIDIA pacing now works in Vulkan games: pick it on the Overview, under Pacing, and restart the game once. Tested only with a stand-in driver so far, not on a real NVIDIA card
- Still being tested, off by default: Lower the cap in heavy scenes (Overview, under Pacing); Radeon Chill cap and Apps that flicker, AMD cards only (FreeSync tab); keep overlays out of games, stop RGB and sensor apps, before and after (Settings > Experimental); motion clarity (Motion tab)
- Includes everything in Stable 2.19

## 2.21
### Stable
none

### Experimental
- Make this game HDR now works in DirectX 9, DirectX 10, OpenGL and Vulkan games too, so in every graphics API. Start Flatline before the game
- In DirectX 9 and OpenGL, it needs borderless or windowed mode, not exclusive fullscreen, adds one frame of lag and can stop G-SYNC from working
- Fixed: Make this game HDR and motion clarity didn't work in DirectX 11 games that use DirectX from one thread only
- Still being tested, off by default: Lower the cap in heavy scenes (Overview, under Pacing); Radeon Chill cap and Apps that flicker, AMD cards only (FreeSync tab); keep overlays out of games, stop RGB and sensor apps, before and after (Settings > Experimental); motion clarity (Motion tab)
- Includes everything in Stable 2.19

## 2.20
### Stable
none

### Experimental
- The Overview has a new Auto pacing switch, on by default. It uses Smooth, or Low latency in games that max out your graphics card. If you had picked Low latency or NVIDIA, games Flatline already knows keep your pick
- Pacing and Method now highlight what's actually in use, for example when anti-cheat moves the cap to the driver
- New Pacing item for the overlay, found under Frames
- NVIDIA pacing now works in 32-bit games and in DirectX 9 and 10. If the driver can't hold the cap, Flatline paces the game itself
- Low latency now reduces lag from a maxed-out graphics card in all graphics APIs except OpenGL older than 3.2
- Still being tested, off by default: Lower the cap in heavy scenes (Overview, under Pacing); Radeon Chill cap and Apps that flicker, AMD cards only (FreeSync tab); keep overlays out of games, stop RGB and sensor apps, before and after (Settings > Experimental); motion clarity (Motion tab)
- Includes everything in Stable 2.19

## 2.19
### Stable
- Fixed: Make this game HDR called DirectX 12 games that were already running "not DirectX 11 or 12". Flatline now says to restart the game, and then it works
- Fixed: colors stay right however Windows HDR is turned off: in Windows, by another app or as a game closes
- New Colors slider for Make this game HDR: stronger colors, past what SDR can show
- Make this game HDR now starts with Brighter highlights, because games hardly looked different without it. Games already using it keep their setting
- Fix this game's HDR is gray in games with no HDR to fix
- The ban warning pops up only when Flatline finds anti-cheat, or can't check because the game is closed. A short note stays on the HDR and Motion tabs
- Make this game HDR is now first on the HDR tab, with what it's doing in the game right under it. Side-by-side buttons are equally wide

### Experimental
- Make this game HDR turns Windows HDR on when the game starts and off when it closes. If HDR was already on, it stays on
- Still being tested, off by default: Lower the cap in heavy scenes (Overview, under Pacing); Radeon Chill cap and Apps that flicker, AMD cards only (FreeSync tab); keep overlays out of games, stop RGB and sensor apps, before and after (Settings > Experimental); motion clarity (Motion tab)
- Includes everything in Stable 2.19

## 2.18
### Stable
- Fixed: before a game showed its first frame, only the last letters of "Waiting for frames" were left on the overlay
- Fixed: warnings, messages and long values on a narrow overlay could end in "…". They now show in full, except very long game file names
- Fixed: in the Tiles style, the Stutter line ran through "Waiting for frames"

### Experimental
- Still being tested, off by default: Lower the cap in heavy scenes (Overview, under Pacing); Radeon Chill cap and Apps that flicker, AMD cards only (FreeSync tab); keep overlays out of games, stop RGB and sensor apps, before and after (Settings > Experimental); motion clarity (Motion tab)
- Includes everything in Stable 2.18

## 2.17
### Stable
none

### Experimental
- Fixed: Black frames and CRT beam could stay on "checking" for good and lower the game's frame rate. The check now takes 15 seconds and leaves the frame rate alone
- If your display can't pass the check, the mode turns itself off, usually within seconds, and says why and what to use instead
- The Motion tab and the guide say how to get clear motion in 60 fps games on a G-SYNC Pulsar monitor (ULMB2 60 Hz)
- Still being tested, off by default: Lower the cap in heavy scenes (Overview, under Pacing); Radeon Chill cap and Apps that flicker, AMD cards only (FreeSync tab); keep overlays out of games, stop RGB and sensor apps, before and after (Settings > Experimental); motion clarity (Motion tab)
- Includes everything in Stable 2.16

## 2.16
### Stable
- Fixed: colors could look wrong after you turned Windows HDR off in Flatline. The cure was switching "Automatically manage color for apps" off and on in Windows, and Flatline now does that itself
- Reports now show what your HDR tab settings did in the game

### Experimental
- Fixed: "Make this game HDR" often did nothing. Flatline was switching it back off while the game loaded, and could arrive too late in quick-starting games. Turn on Windows HDR and this setting before you start the game
- Fixed: after a session with motion clarity, the Analyzer and the report could get the whole session's refresh rate and flicker risk wrong, based on the few frames before the motion clarity window opened. The Analyzer now shows a dash instead
- Still being tested, off by default: Lower the cap in heavy scenes (Overview, under Pacing); Radeon Chill cap and Apps that flicker, AMD cards only (FreeSync tab); keep overlays out of games, stop RGB and sensor apps, before and after (Settings > Experimental); motion clarity (Motion tab)
- Includes everything in Stable 2.16

## 2.15
### Stable
- The Overlay tab is much shorter. It has three parts you can close: On-Screen Display, Look and Items. The items open by group, and rarely used settings are under More options
- The HDR and G-SYNC tabs have parts you can close too
- Settings that do nothing at the moment are hidden, on the Overlay, HDR and Motion tabs
- Lists, fields and buttons look the same everywhere, line up at both edges and have the same space between them, and buttons in a row are even
- On/off settings are switches now, such as the overlay, OLED care, Windows HDR and Start with Windows. Lists you pick from keep check boxes
- Shorter hints and pop-ups. The longer explanations are in the guide
- Choices in the Uninstall and Start with Windows windows are centered, and pop-ups no longer break lines early
- Fixed: "Waiting for frames" was drawn over the target line
- Fixed: the arrow after the game's name was cut off, and the HDR tab's sliders sat too high

### Experimental
- Tidier windows for Keep overlays out of games and Stop RGB and sensor apps: Close at the bottom like everywhere else, even margins, no odd line breaks, and a long list fits a 4K TV at 300%
- Still being tested, off by default: Lower the cap in heavy scenes (Overview, under Pacing); Radeon Chill cap and Apps that flicker, AMD cards only (FreeSync tab); keep overlays out of games, stop RGB and sensor apps, before and after (Settings > Experimental); motion clarity (Motion tab)
- Includes everything in Stable 2.15

## 2.14
### Stable
- The overlay's graph no longer shows steady low FPS as stutter. A frame turns yellow when it takes much longer than the ones just before it, the same rule the Analyzer uses
- New: a check box on the Overlay tab for the graph's yellow Stutter line. It works in both styles: on in Tiles, off in Classic until you turn it on
- Fixed: the graph's Target line was hidden behind the frame times, and the end of its sample in Tiles was cut off
- Fixed: a stutter's spike in the graph was yellow on one side only, so it was easy to miss

### Experimental
- Still being tested, off by default: Lower the cap in heavy scenes (Overview, under Pacing); Radeon Chill cap and Apps that flicker, AMD cards only (FreeSync tab); keep overlays out of games, stop RGB and sensor apps, before and after (Settings > Experimental); motion clarity (Motion tab)
- Includes everything in Stable 2.14

## 2.13
### Stable
- Not a game is now a check box next to the game's name. The app stays on the Overview after you check it, so you can undo it there
- Check for updates is a normal button that turns blue when there's a newer version
- Check other apps is now called Find conflicts
- Show overlay moved to the top of the Overlay tab, and Export report to Settings > Reports
- Check boxes line up with the text above and below them

### Experimental
- Still being tested, off by default: Lower the cap in heavy scenes (Overview, under Pacing); Radeon Chill cap and Apps that flicker, AMD cards only (FreeSync tab); keep overlays out of games, stop RGB and sensor apps, before and after (Settings > Experimental); motion clarity (Motion tab)
- Includes everything in Stable 2.13

## 2.12
### Stable
- Fixed: with a mod that turns a game's FSR into DLSS (OptiScaler), the overlay could show Ultra Performance in every mode. It now shows the mode that fits the resolution
- Fixed: a DLSS preset set in the NVIDIA app or DLSSX could show as Default
- The report lists the DLSS mode and preset the game and the driver ask for

### Experimental
- Still being tested, off by default: Lower the cap in heavy scenes (Overview, under Pacing); Radeon Chill cap and Apps that flicker, AMD cards only (FreeSync tab); keep overlays out of games, stop RGB and sensor apps, before and after (Settings > Experimental); motion clarity (Motion tab)
- Includes everything in Stable 2.12

## 2.11
### Stable
- The text in the app is much shorter. Longer explanations moved to a guide on GitHub, and a Guide link opens the right part of it
- New: turn Windows HDR on or off from the HDR tab
- Check for updates is now at the bottom of the Overview, where Flatline also tells you about a newer version
- NVIDIA driver pacing is now a third choice under Pacing, for each game. If you used the old check box, your games keep it
- About is shorter, and all license texts are in one file, THIRD-PARTY-NOTICES.txt
- Fixed: Uninstall and Apps that flicker could misread the list of NVIDIA settings to put back

### Experimental
- Still being tested, off by default: Lower the cap in heavy scenes (Overview, under Pacing); Radeon Chill cap and Apps that flicker, AMD cards only (FreeSync tab); keep overlays out of games, stop RGB and sensor apps, before and after (Settings > Experimental); motion clarity (Motion tab)
- Includes everything in Stable 2.11

## 2.10
### Stable
- The Analyzer tab no longer stutters more the longer you play: its whole-session numbers now take about as long after hours as after a minute
- Flatline opens faster, and switching tabs and resizing the window are quicker
- With no game running, an open Flatline window uses less CPU

### Experimental
- Still being tested, off by default: Lower the cap in heavy scenes (Overview, under Pacing); Radeon Chill cap and Apps that flicker, AMD cards only (FreeSync tab); keep overlays out of games, stop RGB and sensor apps, before and after (Settings > Experimental); motion clarity (Motion tab)
- Includes everything in Stable 2.10

## 2.09
### Stable
- Fixed: the CPU clock could show a wrong number for the first second. It now stays blank until there is a real reading
- Removed: the "Window size mismatch" warning, which could almost never show

### Experimental
- Still being tested, off by default: Lower the cap in heavy scenes (Overview, under Pacing); Radeon Chill cap and Apps that flicker, AMD cards only (FreeSync tab); keep overlays out of games, stop RGB and sensor apps, before and after (Settings > Experimental); motion clarity (Motion tab)
- Includes everything in Stable 2.09

## 2.08
### Stable
- Fixed: games with anti-cheat lost their NVIDIA driver cap each time they closed, so the next start had none. After this update, start such a game once and restart it; the cap then stays
- Fixed: Remove all caps left the cap on games in the background until they closed
- Fixed: if an NVIDIA driver installation replaced the profile Flatline had made for a game, a driver cap set after that stayed when you removed it or uninstalled Flatline. If a game still has one, turn off Max Frame Rate for it in the NVIDIA Control Panel
- Fixed: with Close the game on for the GPU power alert and another app picked by hand in the limiter, Flatline asked that app to close instead of your game

### Experimental
- Still being tested, off by default: Lower the cap in heavy scenes (Overview, under Pacing); Radeon Chill cap and Apps that flicker, AMD cards only (FreeSync tab); keep overlays out of games, stop RGB and sensor apps, before and after (Settings > Experimental); motion clarity (Motion tab)
- Includes everything in Stable 2.08

## 2.07
### Stable
- With AMD Fluid Motion Frames and Lossless Scaling, the overlay now has a TOTAL FPS row: real and generated frames together. The FPS row only counts the game's own frames there
- It comes with Real and generated FPS (Overlay tab) and shows while those two add frames. With DLSS, XeSS and FSR the FPS row already is the total

### Experimental
- Still being tested, off by default: Lower the cap in heavy scenes (Overview, under Pacing); Radeon Chill cap and Apps that flicker, AMD cards only (FreeSync tab); keep overlays out of games, stop RGB and sensor apps, before and after (Settings > Experimental); motion clarity (Motion tab)
- Includes everything in Stable 2.07

## 2.06
### Stable
- The overlay's GENERATED row now reads +78 (2x) instead of 78 · 2x, so it's clear that these frames come on top of the real ones
- Fixed: starting Flatline twice opened a second one, and the last one closed wrote over the other's settings. Now the open one comes to the front
- Fixed: what you changed just before Windows shut down could be lost, and so could the log of the game session still running
- Fixed: when Uninstall couldn't put a graphics driver setting back, it also deleted the note of the old value. The note now stays, and Uninstall says where it is
- Fixed: Flatline's icon next to the clock didn't come back after Windows Explorer restarted
- Fixed: Stable refused Alt+M as a shortcut, keeping it for motion clarity, which only Experimental has
- Fixed: the update button said Checking while an update was downloading
- Fixed: a shortcut mistyped in the settings file, such as F1x, counted as F1

### Experimental
- Still being tested, off by default: Lower the cap in heavy scenes (Overview, under Pacing); Radeon Chill cap and Apps that flicker, AMD cards only (FreeSync tab); keep overlays out of games, stop RGB and sensor apps, before and after (Settings > Experimental); motion clarity (Motion tab)
- Includes everything in Stable 2.06

## 2.05
### Stable
- Fixed: "Never treat as games" and "Always treat as games" kept only their first line after a restart. If you had more than one app there, check that your list is complete
- Fixed: an empty settings file or a full disk could wipe your settings and their copy. Settings are now replaced only once the new file is complete, and an empty file comes back from the copy
- Fixed: choosing Start fresh and then keeping a copy wrote over the earlier settings. They now move to a folder named Earlier settings inside the copy
- Fixed: folder and app names with letters such as Cyrillic or Japanese weren't saved, nor were the settings after them
- Fixed: a game you had switched away from kept its frame cap after Flatline closed. Caps set in the NVIDIA driver still stay, as before
- Fixed: after going back to Stable, G-SYNC stayed off in games that had used motion clarity. Restart the game to get it back

### Experimental
- Going back to Stable now also turns motion clarity off
- Still being tested, off by default: Lower the cap in heavy scenes (Overview, under Pacing); Radeon Chill cap and Apps that flicker, AMD cards only (FreeSync tab); keep overlays out of games, stop RGB and sensor apps, before and after (Settings > Experimental); motion clarity (Motion tab)
- Includes everything in Stable 2.05

## 2.04
### Stable
- Flatline now copies and deletes only its own files, also when its folder or the folder of the settings copy holds other files
- The settings copy has its own folder, Flatline Settings, inside the folder you pick. An existing copy moves there by itself
- Pick a folder that already has a settings copy, and Flatline asks before it replaces anything

### Experimental
- Still being tested, off by default: Lower the cap in heavy scenes (Overview, under Pacing); Radeon Chill cap and Apps that flicker, AMD cards only (FreeSync tab); keep overlays out of games, stop RGB and sensor apps, before and after (Settings > Experimental)
- Includes everything in Stable 2.04

## 2.03
### Stable
- The Analyzer shows real and generated FPS too, for the last 10 seconds and for the whole session, for example 46 / 92 · 3x. "Not used" means no frames were generated, "None found" that Flatline found nothing in the game that could, and a dash that it can't tell
- The report and the session log have the same numbers, with how much of the time frames were generated
- Export CSV has two new columns, RealFps and GeneratedFps. They are what Flatline measured in that second, they don't mark single frames as real or generated
- All of it works without the overlay

### Experimental
- Still being tested, off by default: Lower the cap in heavy scenes (Overview, under Pacing); Radeon Chill cap and Apps that flicker, AMD cards only (FreeSync tab); keep overlays out of games, stop RGB and sensor apps, before and after (Settings > Experimental)
- Includes everything in Stable 2.03

## 2.02
### Stable
- New on the Overlay tab: Real and generated FPS. It adds two rows, one for the frames the game draws and one for the frames that frame generation adds, with the multiplier (for example 46 and 92 · 3x)
- It works with DLSS frame generation up to 6x, XeSS frame generation, FSR frame generation 4, AMD Fluid Motion Frames and Lossless Scaling. Flatline only reads what Windows reports, so nothing is loaded into the game
- FSR 3 and NVIDIA Smooth Motion can be told apart only in games that also support NVIDIA Reflex. In others the rows show a dash
- The choice is off by default, and gray in games with nothing that generates frames
- Lossless Scaling's own window is no longer taken for a game
- It passed Flatline's own tests with stand-in games. It hasn't been tried with real frame generation yet, so reports are welcome (Settings > About > Send feedback)

### Experimental
- Still being tested, off by default: Lower the cap in heavy scenes (Overview, under Pacing); Radeon Chill cap and Apps that flicker, AMD cards only (FreeSync tab); keep overlays out of games, stop RGB and sensor apps, before and after (Settings > Experimental)
- Includes everything in Stable 2.02

## 2.01
### Stable
- The HDR fix and SDR to HDR load into the game, which some online games ban. Flatline now says so the first time you turn one on in a game
- With anti-cheat in the game, a message explains why they can't be used, and they stay off
- Choosing Flatline's limiter in a game with anti-cheat no longer lets them in too. Each one asks first. If you had made that choice, they are off in that game now, and you can turn them back on
- New users are told once, at the first start, that Flatline's limiter loads into games and is for single-player only. The driver cap is the other choice
- Settings no longer shows a gray scroll bar when everything fits
- The dashed line beside "Target" on the Overview has even dashes

### Experimental
- Motion clarity asks and warns the same way. In a game with anti-cheat, Flatline no longer turns G-SYNC off for it, since motion clarity can't run there
- Still being tested, off by default: Lower the cap in heavy scenes (Overview, under Pacing); Radeon Chill cap and Apps that flicker, AMD cards only (FreeSync tab); keep overlays out of games, stop RGB and sensor apps, before and after (Settings > Experimental)
- Includes everything in Stable 2.01

## 2.00
### Stable
none

### Experimental
- Steady motion no longer stutters when the camera pans while G-SYNC or VRR is active. On the first TV it ran on, it showed about 80 uneven pictures a second instead of 144. In Flatline's simulation of that display it now keeps the full rate
- Pixel art games with several background layers pan evenly now. Steady motion took some of their frames for a hitch and didn't move them on
- The report shows how many pictures a second really reached the screen, how long they were up, and how many came too late
- Still being tested, off by default: Lower the cap in heavy scenes (Overview, under Pacing); Radeon Chill cap and Apps that flicker, AMD cards only (FreeSync tab); keep overlays out of games, stop RGB and sensor apps, before and after (Settings > Experimental)
- Includes everything in Stable 1.96

## 1.99
### Stable
none

### Experimental
- New on the Motion tab: Set up display strobing, for monitors and TVs that flash by themselves (G-SYNC Pulsar, ULMB, ELMB, DyAc, PureXP, black frame insertion). You say which kind yours has and turn it on in its menu. A test picture then shows if it really flashes, and only then does Flatline save it and offer the mode With the display's strobing
- With a flashing backlight, the mode gives every flash a picture of its own, so a game that draws fewer frames than the display flashes no longer shows double edges. It works as Steady motion does, for DirectX 11 and 12 games in borderless or windowed mode
- With G-SYNC Pulsar, Flatline leaves the picture and G-SYNC alone. The Motion tab and the overlay tell you when the game drops below 90 fps, where Pulsar turns itself off
- On a TV or an OLED monitor, the setup says when Steady motion at the full refresh rate is likely the better choice. A 144 Hz TV with black frames at 60 Hz smears more than that, at half the brightness and with flicker
- Steady motion no longer tears patterns that repeat, such as fences or bars, right after a hitch. It shows that frame as the game drew it
- The new mode passed Flatline's own tests, but it hasn't been tried on a real flashing display yet. Reports are welcome (Settings > About > Send feedback)
- Still being tested, off by default: Lower the cap in heavy scenes (Overview, under Pacing); Radeon Chill cap and Apps that flicker, AMD cards only (FreeSync tab); keep overlays out of games, stop RGB and sensor apps, before and after (Settings > Experimental)
- Includes everything in Stable 1.96

## 1.98
### Stable
none

### Experimental
- Black frames and CRT beam (Motion tab) work again, after a flicker warning you have to accept. Flatline checks your display first, while you play: the picture keeps its normal brightness, and the flashing starts by itself once 2 minutes have passed without a missed refresh. The status line and the overlay show how far it is
- A missed refresh stops the flashing at once, and you may see one blink. Flatline then checks for 5 minutes, then 10. After the third miss it stays off until the game restarts
- They flash 72 times a second on a 144 Hz display, which many people can see, and the picture is dimmer. Don't use them if you have photosensitive epilepsy or are sensitive to flicker. Alt+M turns them off. Steady motion has no flicker
- They haven't been tried on a real display since the rebuild. Some displays won't pass the check
- Long messages on the overlay are no longer cut after two lines in the Classic design, and they stay up long enough to read
- Still being tested, off by default: Lower the cap in heavy scenes (Overview, under Pacing); Radeon Chill cap and Apps that flicker, AMD cards only (FreeSync tab); keep overlays out of games, stop RGB and sensor apps, before and after (Settings > Experimental)
- Includes everything in Stable 1.96

## 1.97
### Stable
none

### Experimental
- New on the Motion tab: Steady motion. It makes movement smoother and sharper without flicker and without dimming the picture. Flatline works out where everything in the game is moving and shows a new picture on every refresh of your display, also while the game itself runs slower. It works with games at any frame rate, and doesn't wait for the next game frame as frame generation does. Something new, such as a shot you fire, can take up to one refresh longer to show
- Steady motion is for DirectX 11 and 12 games in borderless or windowed mode, and is off until you pick it for a game. Fast things can have small errors around their edges. The split screen shows the difference
- While it is on for a game, Flatline sets Fixed Refresh in that game's NVIDIA profile, which turns G-SYNC off there. Turning it off puts that back
- Steady motion has passed Flatline's own tests, but it hasn't been tried on a real graphics card yet. Reports are welcome (Settings > About > Send feedback)
- Black frames and CRT beam still only measure: nothing is darkened or strobed
- Still being tested, off by default: Lower the cap in heavy scenes (Overview, under Pacing); Radeon Chill cap and Apps that flicker, AMD cards only (FreeSync tab); keep overlays out of games, stop RGB and sensor apps, before and after (Settings > Experimental)
- Includes everything in Stable 1.96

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
