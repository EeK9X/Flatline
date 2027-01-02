# Flatline guide

The longer explanations behind Flatline's tabs. The **Guide** links in the app open the matching section.

- [Opening Flatline from a game](#opening-flatline-from-a-game)
- [Window size](#window-size)
- [Limiter](#limiter)
- [Overlay](#overlay)
- [G-SYNC and FreeSync](#g-sync-and-freesync)
- [Motion clarity](#motion-clarity)
- [HDR](#hdr)
- [Experimental features](#experimental-features)

## Opening Flatline from a game

Press Alt+O in a game to open Flatline on the Overview tab for that game, then press it again to go back. Flatline's window returns to how it was: in the tray, minimized or open. The game loses focus while Flatline is open, and a game in exclusive fullscreen may minimize, so borderless works best.

The shortcut works only while a game is in front, so Alt+O stays free in other apps. Change it in **Settings > Shortcuts**, or press Backspace there to clear it. It starts empty if another Flatline shortcut already uses Alt+O.

## Window size

Settings > General > View has two choices:

- **Compact**: a narrow window, one setting under another.
- **Expanded**: a wider window with the settings side by side, so there is less to scroll and open.

Both have the same settings. If your screen is too narrow for Expanded, Flatline opens in Compact there.

## Limiter

### Picking a cap

**Recommended** caps a little below your screen's refresh rate (138 fps at 144 Hz), so the game stays inside the VRR range. **Manual** takes any number. If the frame-time graph still isn't flat, try a lower cap: one the game can always reach leaves fewer late frames.

### Who holds the cap

| Method | How it works | Anti-cheat |
| --- | --- | --- |
| **Flatline** | Flatline's own limiter loads into the game. The flattest frame times, and changes apply at once. | No. Online it can get you kicked or banned. |
| **Driver** | The NVIDIA driver holds the cap. It applies the next time the game starts. | Yes |
| **Game** | You set the cap in the game's own settings. Flatline shows the number and checks that it holds. | Yes |

The highlighted method is the one in use. When Flatline finds anti-cheat it keeps its own limiter out and uses what you picked under **Settings > Limiter > Anti-cheat**. Detection can miss something, so pick **Driver** or **Game** yourself for any online game.

You can allow Flatline's limiter in one game anyway. Motion clarity and the HDR features then stay off until you turn them on and accept a warning for each. Only do that offline.

### Pacing

All choices hold the same cap. The difference is when the waiting happens.

**Auto pacing** picks for you and highlights the choice in use. To pick one yourself, click it. That turns Auto off for that game.

Auto starts with Smooth. If a game stays below its cap for a while, Auto tries Low latency for 15 seconds. It keeps it if the graphics card was the cause, and Flatline remembers that the next time the game starts. Auto never picks NVIDIA. In games with NVIDIA Reflex or frame generation, it stays on Smooth.

- **Smooth** holds each finished frame until it's due. This gives the most even motion, with a little more input lag. Best for slower games.
- **Low latency** waits before the game starts its next frame, so that frame uses newer input. It helps most when the graphics card is maxed out, but can cost a few percent of your fps then. Its help with a maxed-out card doesn't work in OpenGL older than 3.2, and a Vulkan game may need a restart for it.
- **NVIDIA** has the NVIDIA driver do the waiting, which gives the least input lag. You need an NVIDIA card and a DirectX 9 to 12 or Vulkan game. If the game has its own NVIDIA Reflex, use that instead. After picking NVIDIA for a Vulkan game, restart the game once with Flatline running. The choice is gray in OpenGL games because NVIDIA offers nothing for them. DirectX 9 and 10 support depends on the driver. If the driver is too old or can't hold the cap, Flatline paces the game.

### Hide tearing

Only in the Experimental build, and only with Flatline's own limiter. It's for screens without G-SYNC or FreeSync, or with them turned off. Turn V-Sync off in the game, then turn on **Hide tearing** on the Overview. It's saved for each game.

V-Sync feels slow because finished frames wait in line for the screen. Hide tearing hands over each frame just before the screen needs it, so normally none wait. The game then runs at your screen's refresh rate. With a manual cap it runs at half, a third or a quarter of it, whichever is the highest that fits your cap. A cap of 60 gives 60 fps at 120 Hz and 48 fps at 144 Hz. The recommended cap, or anything above it, gives the full refresh rate.

First it checks the screen for about a second. If G-SYNC or FreeSync is running, there is nothing to hide, and your normal cap stays. Point at the switch to see what it's doing.

When the graphics card needs almost the whole refresh, one frame waits in line. That adds one refresh of lag and keeps the motion even. If a game can't reach the rate at all, it will stutter, so lower its settings or set a manual cap of half your refresh rate.

**Settings > Limiter > Hide tearing** has two ways:

- **Whole frames** never tears. It works in DirectX 9 to 12, OpenGL and Vulkan games. If a Vulkan game or a fullscreen DirectX 9 game was already running when you turned it on, the tear line may be used until you restart the game. Flatline then joins that game at its start from now on. Turned off in a fullscreen DirectX 9 game, it stops waiting for the screen after you press Alt+Tab and go back, or restart the game.
- **Tear line, like RTSS** swaps frames in the short gap between two refreshes, where you can't see the tear. This has the least lag, but when the graphics card is maxed out the tear shows. If you see a line at the top or bottom, move it off the screen with the **Tear line** slider.

It doesn't run together with NVIDIA pacing, motion clarity, frame generation or Lower the cap.

## Overlay

Click a title, such as **Look**, to close or open its settings. **Preset** picks a ready set of items. Under **Items** you can change it: check a group to show all of it, click its count to choose single items, and drag the dots to move the group.

Some settings appear only while they do something. **Graph span** and **Stutter line** are inside the Frames group while *Frame time graph* is checked, and **Latency shows** while *Latency* is. **More options** has the layout, titles, update speed, vendor colors and OLED care. The layout and card settings are only there in the Classic style, because Tiles doesn't use them.

Fewer updates a second cost a little less CPU, which can keep frame times flatter on a slow PC. **OLED care** moves the overlay by 1 pixel every 3 minutes, so it doesn't stay on the same pixels.

### CPU temperature

Experimental build only. **Read from** sets where the reading comes from.

- **Automatic**, the default, uses a monitoring tool you keep running, and Windows' own sensor when none runs.
- **Windows only** never looks at other tools.

The overlay says **CPU TEMP** for a tool's reading and **SYS TEMP** for Windows' sensor. On many desktops Windows' sensor gives nothing. On other PCs it often reads the motherboard.

With several tools running, Flatline uses the first one in this list that has a CPU reading.

| Tool | What to turn on |
|---|---|
| HWiNFO | **Settings > Shared Memory Support**. The free version turns it off after 12 hours, so turn it on again |
| Core Temp | Nothing, just keep it running |
| MSI Afterburner | **Settings > Monitoring > CPU temperature** |
| AIDA64 | **Preferences > External Applications > Enable shared memory**, and pick the CPU temperature |
| Libre Hardware Monitor | **Options > Remote Web Server > Run**. Keep port 8085 |
| GPU-Z | Nothing, just keep it running. Some PCs show no CPU temperature in it |

CPU-Z and HWMonitor don't share readings with other apps, so Flatline can't use them.

## G-SYNC and FreeSync

Many OLED screens change brightness slightly when the refresh rate jumps, and you see that as flicker. A steady cap is the first thing to try. The settings below help with what is left, on NVIDIA cards.

| Setting | What it does |
| --- | --- |
| **Frame doubling** | At low frame rates the driver shows each frame twice, and the refresh rate jumps. NVIDIA starts doing that early: at 144 Hz with a 48 Hz minimum, below 52.5 fps. **Only when needed** waits until the game is below your screen's minimum. |
| **Frame smoothing** | Holds a frame back slightly, so uneven frames come out even. **Limit** is the most one frame may wait, and **Strength** is how much of each difference is evened out. Higher is steadier, with more latency. |
| **Cursor refresh rate** | How often the screen refreshes for the mouse while a game is stalled, such as on a loading screen. Lower flickers less, with a choppier cursor. |

They apply to every game, after **Restart graphics driver** or a restart of Windows. Restarting the driver turns all screens black for a few seconds, and open games can crash, so close them first. Flatline saves NVIDIA's old values before it changes any, and **Restore NVIDIA defaults** puts them back.

**Flicker fix** turns G-SYNC off for the desktop apps you pick, such as a browser or the Xbox app. Games keep it. An app picks the change up the next time it starts.

**Vulkan and OpenGL games**: with *Prefer layered on DXGI swapchain*, the driver shows these games the way DirectX games are shown. That means less latency, and G-SYNC in borderless windows. By hand, it is in NVIDIA Control Panel > Manage 3D settings.

On AMD and Intel cards this tab is called FreeSync or VRR and shows what the driver reports. AMD has no settings for doubling or smoothing. If one game still flickers, turn FreeSync off for that game in AMD Software, or variable refresh off in Intel Graphics Software.

## Motion clarity

Motion clarity is experimental. It comes only in the Experimental build and is off until you turn it on for a game: start the game, then use the switch beside its name on the Motion tab. It hasn't been tried on many displays yet.

Games you turned it on in stay in the list below, so you can switch them without starting them. Click a game there to change its settings.

Pictures on an OLED or LCD stay lit until the next one arrives, and your eyes smear them while they follow something moving. These modes keep each picture up for a shorter time.

| Mode | Sharpness | Brightness | Flicker |
| --- | --- | --- | --- |
| **Steady Motion** | Better | Full | None |
| **CRT Beam** | Sharper | Dimmer | Some |
| **Black Frames** | Sharpest | Dimmer | Strongest |

> **Flicker warning.** Black Frames and CRT Beam flash the whole screen, 72 times a second at 144 Hz. Don't use them if you have photosensitive epilepsy or are sensitive to flicker. Stop at once if you feel unwell. **Alt+M** turns motion clarity off in the game. You can change the shortcut in **Settings > Shortcuts**.

**Steady Motion** shows a new picture on every refresh. It compares the game's last two frames and moves everything on to where it should be at that moment. The new pictures are a good guess, so look for small errors around the edges of fast things. The higher the game's own frame rate, the fewer there are.

**Black Frames and CRT Beam check your display first.** The picture keeps its normal brightness while you play, and the flashing starts by itself after 15 seconds without a missed refresh. The game keeps its frame rate during the check. If your display can't pass, Flatline turns the mode off after about half a minute, or a few minutes when it only misses now and then, and says why. The stumble right after you pick a mode doesn't count. **Steady Motion** works on such displays. To check again, turn the game's switch off and on. A miss after the flashing has started stops it with the next picture, and the check starts over with a longer wait. The third miss ends it until the game restarts. Switching to another window also starts the check over.

### What it changes on your PC

On NVIDIA cards, Flatline turns G-SYNC off for each game you use it in, because the refresh rate has to stay still. It sets *Monitor Technology: Fixed Refresh* in that game's NVIDIA profile, and lists the game under **G-SYNC > Flicker fix**. Turning motion clarity off for the game or uninstalling Flatline puts it back. The first time, restart the game. Games it can't run in, such as OpenGL games, keep G-SYNC.

With **60 fps · display at 120 Hz**, the display switches to 120 Hz while the game runs, then back.

### Settings

- **Brightness**: lower is sharper and dimmer. Higher is brighter, with more blur on bright areas such as skies and white text. HDR games always run at 100% and use the display's spare brightness.
- **Scan** (CRT Beam): *Top to bottom* flickers least. *Top to bottom, sharper* draws the picture in a few steps, so most of the screen is as sharp as with *Whole screen at once*. *Whole screen at once* never shows bands, and flickers most.
- **Gamma**: match your TV's setting. If you see faint horizontal bands, try another value or *Whole screen at once*.
- **Type**: on an LCD, Flatline now and then shifts which refresh is lit, so long sessions don't leave a faint ghost image. OLED, plasma and CRT don't need that.
- **Split screen**: shows one half with motion clarity and the other without, to compare. It is there while motion clarity is on in the running game.

**Gamma**, **Type** and **Split screen** are under **Display settings**, because they are the same for every game.

### For the best result

- Use it in single-player games on DirectX 11, DirectX 12 or Vulkan, in borderless or windowed mode. Restart a Vulkan game once after you turn it on. It loads into the game, so it can't run beside anti-cheat.
- Keep a cap the game can hold, 60 fps or more if possible.
- Turn off the game's own motion blur, and frame generation.
- Turn off frame rate caps from other tools for this game, or set them above your refresh rate.
- Leave the graphics card some room. If it runs at 95% or more, lower the game's settings a little.
- In Windows, set **Power mode** to Best performance and turn **Dynamic refresh rate** off. Uneven timing shows as flicker.
- On a TV, turn Game Mode on and motion smoothing off.
- On a laptop with two graphics cards, connect the display to the port wired to the faster one.
- Close video and animations on your other displays if you see stutter.

### Displays that flash by themselves

Some monitors and TVs have their own version of this: G-SYNC Pulsar, a flashing backlight (ULMB, ELMB, DyAc, PureXP, MPRT, Aim Stabilizer) or black frames (LED Clear Motion on Samsung, OLED Motion on LG, ELMB on ASUS). **Set up strobing**, under **Display settings**, adds a mode that works with it.

- **G-SYNC Pulsar** needs G-SYNC on and an NVIDIA card. It turns itself off below 90 fps, or 75 if you lower that in the monitor's menu. Keep a cap below the refresh rate, and update the monitor's firmware: updates in 2026 removed double images at low frame rates.
- **60 fps games on a Pulsar monitor:** use ULMB2 60 Hz instead, which needs firmware 1.1.4 or later. Turn G-SYNC off in the NVIDIA app, pick 60 Hz in Windows, turn ULMB2 60 Hz on in the monitor's menu, and turn V-SYNC on in the game. Then set the display up again as a flashing backlight. It flickers more than Pulsar, most of all on still pictures.
- **The others** need G-SYNC, FreeSync or VRR off, and a refresh rate they work at. A rate below the display's highest often leaves fewer ghost images. A shorter pulse width is sharper and darker.
- Don't combine them with Black Frames or CRT Beam. Two kinds of flashing at once double or darken the picture.

## HDR

**Windows HDR** turns HDR on or off for the display Flatline is on, the same as Windows' own switch. It stays the way you leave it, except that HDR turned on for a game goes off with it (see below). While Phosphor has HDR on for a game, the switch is gray, because Phosphor turns it off again when the game closes. When HDR goes off, Flatline also switches Windows' *Automatically manage color for apps* off and on again if you use it, because Windows can stop applying it after HDR.

**Make this game HDR** shows an SDR game in HDR. It works on the finished picture, so any kind of game can use it, pixel art too. Restart the game after you turn it on.

With *Brighter* highlights, the brightest parts go up to the value you set. Menus that stay on screen get brighter too, so a lower value is easier on an OLED. With highlights off, it only fixes the washed-out look Windows gives SDR games in HDR. **Colors** makes colors stronger than SDR can show; 100% leaves them as the game drew them.

In the Experimental build, Windows HDR goes on by itself when the game starts and off when it closes. If HDR was on before the game, it stays on. If you turn it off while you play, it stays off until the next start.

Turn off RTX HDR and Windows Auto HDR for the same game.

**Fixes for HDR games** are for a game that already has HDR, its own or from a mod such as RenoDX or Luma. The switch is gray when the game sends SDR, and in games that Flatline or Phosphor makes HDR, because that picture already has these fixes.

- *Deeper blacks* is for dark scenes that look gray on an OLED.
- *Fit highlights to the display* is for games that send brighter highlights than your display can show. Set **Game's peak** to the number in the game's HDR menu. If it already fits your display, Flatline leaves the highlights alone.

Both load into the game, which can get you banned online, so they don't work with anti-cheat. Flatline warns you when it finds anti-cheat, or can't check the game. The fixes work in DirectX 11, 12 and Vulkan games; Make this game HDR works in DirectX 11 and 12, and in the Experimental build in DirectX 9, 10, OpenGL and Vulkan too. Start games in those four with Flatline already running. In DirectX 9 and OpenGL, use borderless or windowed, since it doesn't work in exclusive fullscreen; it also adds one frame of lag there and can stop G-SYNC from working.

**Import a ReShade preset** copies the settings of AdvancedAutoHDR or the RenoFX HDR Toolkit into the settings above. ReShade itself isn't needed, and the file is only read.

**Find HDR mods** looks the game up in the RenoDX and Luma mod lists on GitHub. The button opens the mod's page, where the download and its instructions are.

## Experimental features

These come only in the Experimental build. Each one is off until you turn it on. Turning it off, going back to Stable or uninstalling Flatline undoes what it changed.

| Feature | Where | Good to know |
| --- | --- | --- |
| **Keep overlays out of games** | Settings > Experimental | The overlays you pick can't load into any game. Their own apps keep working. ReShade, Special K and your GPU's own tools are never blocked. If an Epic, EA or Ubisoft game doesn't start, allow that overlay again. |
| **Stop RGB and sensor apps** | Settings > Experimental | Stops the services and startup entries of the apps you pick. If one controls your fans or pump, they go back to their defaults, so check your temperatures afterward. |
| **CPU temperature** | Overlay tab, under CPU | See [above](#cpu-temperature). |
| **Motion clarity** | Motion tab | See [above](#motion-clarity). |
| **Lower the cap** | Overview, under Pacing | Steps the cap down when the game can't hold it, and back up after 15 seconds with room. Not in games with NVIDIA Reflex or frame generation, or with NVIDIA pacing. If the game lowers its own resolution in heavy scenes, use only one of the two. |
| **Hide tearing** | Overview, under Pacing | See [above](#hide-tearing). Tested with simulated screens only. |
| **AMD switches** | FreeSync tab, on AMD cards | FreeSync off for apps in Flicker fix, and Radeon Chill as the cap in games with anti-cheat. Turn off Radeon Anti-Lag and Radeon Boost first. Your own Chill setting comes back afterward. Not tried on a real AMD card yet. |

**Before and after** compares each game's sessions from before and after your last change: 3 to 10 sessions of a minute or longer on each side. Differences under 15% count as about the same.
