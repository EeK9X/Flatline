# Motion clarity (Flatline 1.24; rebuilt in 1.60: Experimental, off by default, DirectX 11 and 12)

What the Motion tab does, why it is built this way, and where it stops. Written for the Samsung S90F (QD-OLED, 4K 144 Hz, G-SYNC compatible) on an RTX 4090, but it applies to any display of 110 Hz or more.

## With the display's own strobing (1.99, Experimental)

Some displays shorten each picture's time by themselves. Flatline can't do it as well: a backlight flashes for about a millisecond, software can't go below one refresh. `src/core/display_strobe.h`.

| The display | What it needs | What Flatline does |
| --- | --- | --- |
| A backlight that flashes once per refresh (ULMB, ULMB 2, ELMB, DyAc, PureXP) | a fixed refresh rate, VRR off, a new picture for every flash | steady motion: each refresh gets a picture moved on to it, whatever the game's frame rate |
| G-SYNC Pulsar | G-SYNC on, 90 fps or more (75 at the lowest setting) | nothing in the picture; it says when the game leaves the range |
| Black frames in a TV or an OLED monitor | as the backlight, often 60 Hz only | the same as for the backlight, and it says when steady motion alone is the better choice |

- **One picture per flash** is the rule everything here follows (Mark Rejhon: frame rate = refresh rate = strobe rate). A picture flashed twice is seen twice, side by side. In the simulation a 60 fps game on a backlight that flashes 120 times a second comes to 55 dB or more of one that really draws 120, against 25 to 28 dB as it is (`EveryFlashOfAStrobingDisplayShowsAPictureOfItsOwn`).
- **No dark frames of Flatline's own on top.** The CRT beam simulator's authors say to turn a display's strobing off for it. Black frames over a 120 Hz strobe can make a 60 Hz one, which Rejhon suggests for emulators, but it flickers more and is darker, and steady motion fills the flashes instead.
- **Black frames against steady motion.** Reviews measured half the brightness, so a picture is lit for about half of each flash: 8.3 ms at 60 Hz, 4.2 ms at 120 Hz, 2.1 ms at 240 Hz. OLED monitors offer them at up to half their highest rate. One full refresh at the highest rate is as short, with all of the light and no flicker. On the Samsung S90F (60 Hz only, 144 Hz without): 8.3 ms against 6.9 ms.
- **Nothing tells a PC that a display flashes.** NVAPI has a "supports ULMB" bit and no "is on", Pulsar has no public setting, the DDC/CI codes differ from model to model (and one BenQ owner got a double image out of writing them). So Flatline writes nothing to the display. The user picks the kind, turns it on in the display's menu, and the test picture proves it: the lower row moves on every second refresh, so a flashing display shows each line twice and any other smears it into one wide line (`TheTestPictureTellsAFlashingDisplayFromOneThatDoesNot`).
- Not proven: any real flashing display, and how the small errors of moved-on pictures look when they are flashed.

Read for this, 2026-12-23: the crt-beam-simulator header and issue 4; Rejhon in ShaderBeam discussions 2 and 20, ShaderGlass PR 193, BFI-Presenter issue 67 and RetroArch issue 10754 (GitHub); the libretro forum's BFI thread; NVIDIA's Pulsar and ULMB 2 pages, Pulsar firmware notes (support answer 5803) and NVAPI headers; ASUS support answers 1056460 and 1045888; TFTCentral's reviews of the PG27AQDP, PG27AQWP-W, XG27AQDMG Gen 2 and XG27AQNGV; ChooseTV's S90F reviews; Samsung's 2025 TV guide, which covers the S90F. blurbusters.com and its forums refuse automatic readers, so Rejhon's articles there were only seen as search results.

## 1.98

**1.98: Black frames and CRT beam may strobe again, in the Experimental build only** (EeK's go, 2026-12-23).

- `core::MotionStrobeAllowed`: the Experimental build, and its flicker warning accepted. Both builds ship the same FlatlinePacer.dll, so Flatline.exe tells it (`PacerBlock::motionMayStrobe`, 0 by default). Stable never sets it, and Stable strobing needs a go of its own.
- Then the proof of 1.89 (`core::StrobeGuard`) has to stand on that PC: 2 minutes without a miss, 5 after one, 10 after two, and the third miss ends it for that game.
- Until then the picture is as bright as the game's own. At any frame rate it is moved on as in steady motion, so the check runs under the same load as the strobing. With a picked frame rate the game is held to it from the start.
- `core::StrobeSwitch`: once the proof stands the picture dims to the strobing's brightness over 2 seconds, then the strobing grows over 1 second (`core::StrobeEase`). A miss stops it with the next picture.
- The DLL stops it as well when Flatline.exe hasn't counted up `motionAppBeat` for 10 seconds: a strobe nobody can turn off must not go on.
- Not proven: the check passing, and strobing, on any real display. Builds up to 1.97 saw clean stretches of up to 4 minutes on the first PC.

## 0a. Steady motion (1.97): sharp movement without dark frames

**The idea.** A display that holds each picture until the next one smears movement by the time each picture stays up. Black frames shorten that time by darkening, which costs light and flickers. The other way is a new picture on every refresh. At 144 Hz each one is then up for 6.9 ms, exactly as long as the lit refresh of black frames at 144 Hz, so movement is as sharp, with all of the light and nothing to flicker. Games rarely draw 144 frames a second. Steady motion makes up the difference: it shows the newest game frame with everything moved on to where it will be when the refresh is on the screen.

**Why it suits OLED and G-SYNC users.** The display runs at one fixed rate while the game runs at any rate, so the gamma change that makes OLEDs flicker under VRR can't happen. Strobing and VRR exclude each other for that reason; this needs neither.

**What it can't do.** One refresh is the shortest a picture can stay up without darkening. NVIDIA's Pulsar lights a backlight for about 1 ms, which no software can do on a 144 Hz OLED. The clarity grows with the display's rate: 4.2 ms at 240 Hz, 2.1 ms at 480 Hz.

**How it works** (`src/core/advance_code.h`, `src/pacer/steady_drawing.cpp`):

1. Each new game frame is compared with the one before, in small blocks, from coarse to fine, on the graphics card. The result is where each block came from. The comparison uses a small copy of the picture, and the answer is then made exact on the full picture, or lines 1 or 2 pixels wide at 4K would come out in the wrong place.
2. Blocks that disagree with their neighbors take the neighbor's answer when it fits as well. Things that stay put on the screen (a HUD) are told apart from what moves behind them.
3. For each refresh the movement is carried on, and each pixel of the new picture looks up what lands there. Where something in front uncovers what is behind, the picture before fills in.
   In patterns that repeat (fences, tiles, blinds) many motions fit. The one from the frame before is kept unless another fits clearly better, and the shortest one wins at first. Where bars are only a few pixels wide on a 4K screen and close together, the wrong one can still win: they then jitter instead of gliding.
4. Cuts, flashes and menus are shown as they are, and so is a frame that came apart (1.99): after a hitch the frames compared are far apart, a pattern that repeats fits many motions, and its cells each pick another one. `TornShare` counts cells that move apart from their neighbors: up to 7% in camera flicks, 11% or more in torn pictures, and the limit is 10%. Since 2.00 that only counts when the game's clock shows a hitch (`AdvanceClock::AfterHitch`): pixel art comes apart by up to 26% in an even pan, because its layers move by whole pixels, 2, then 3, then 2. A frame on its own refresh is shown bit for bit.

It goes forward from the newest frame, never between two frames, so no frame waits for the one after it. Frame generation and TV motion smoothing do wait, which is why they add lag.

**What it costs in lag.** What moves is where it should be, so movement is less late than without it (table below). Something new, such as a muzzle flash, needs its frame compared first. A frame that comes too late for that before a refresh shows on the next one, so new things are later by about the time of one comparison on average, and by one refresh at most.

**Light.** Pixels between two others are mixed in light, not as the game encoded them. A bright line 2 pixels wide would otherwise lose up to a quarter of its light between two pixels and shimmer as it moves.

**Timing** (`core::AdvanceClock`). A game hands its frames over unevenly even when its world moves evenly. The clock smooths that, finds how far on each refresh is from the newest frame, and leaves out frames that were presented twice. After 1.25 frames without a new one the picture stops, so a hitch looks like a hitch and nothing flies off.

**One source for the math.** The shaders and the unit tests compile the same text: HLSL on the graphics card, C++ in `tests/advance_cpu.h`. `tests/steady_gpu_test.cpp` compares the two on Direct3D.

**Measured in simulation** (`tests/steady_motion_tests.cpp`; a street with a player, a fence, a HUD and text):

| | The game as it is | Steady motion |
| --- | --- | --- |
| Pictures in between, against what the game would have drawn (240 to 500 pixels a second) | 20 to 29 dB | 33 to 43 dB |
| 60 fps at 120 Hz to an eye that follows the movement, against a real 120 fps (the ground, moving evenly) | 28 to 29 dB | 54 dB or more |
| How far things are from their place at 120 to 240 Hz | 1.9 to 9.8 ms | 0.04 to 0.4 ms (1.5 ms for a very uneven game) |
| How old movement on the screen is, 60 fps at 144 Hz | 18.7 ms | 11.3 ms |
| Light of the whole picture, off the true value by at most | 0.6% | 0.3% (black frames: 100%) |
| Light of any 48 x 45 pixel part, the same way | 10 to 19% | 4 to 6% |

**If the graphics card is too busy** for it (more than half its time, ten seconds in a row), it stops, says so on the Motion tab, and the game goes on as usual.

**Strobing at any frame rate** (behind the check in section 0). The same moved-on pictures let black frames and CRT beam keep their own steady time while the game runs at any rate. The game is not held any more, which was the lag of the fixed rates, and 60 fps on a 144 Hz display no longer needs a switch to 120 Hz. In the simulation a 60 fps game strobed 72 times a second comes to 48 dB or more of one that really draws 72, against 25 dB without. What strobing can't escape is its own flicker: at 72 times a second most people see it on a bright screen, and it takes about 90 or more to fade. That needs a 180 Hz display or faster.

**The first real display (1.99, a 4K 144 Hz OLED TV, a 60 fps pixel art game).** No flicker, but camera pans stuttered. The graphics card had time to spare (0.57 ms per refresh). Two causes, both fixed in 2.00:

- **G-SYNC still ran for Flatline's window**, although Fixed Refresh was set in the profile for the game's exe. Probably the driver knows Xbox app games by another name; that isn't proven, so Flatline's driver settings are unchanged. With VRR the vblank signal only says that the display is done, and with no picture ready it waits for one. Flatline waited 5.15 ms after each signal to show the newest frame, the picture then stayed for a whole refresh, and the next signal came 12 ms or more after the last: 79 uneven pictures a second instead of 144, each drawn for a moment it wasn't shown at. One late picture was enough to start it, and nothing ended it. `core::SteadyPace` now sees a late picture by the signal that follows it, sends the next one at once and the one after it by the clock, so that one is ready before the display is done. In the simulation (`tests/steady_pace_tests.cpp`) that keeps 143 pictures a second at 144 Hz where 1.99 falls to 86, and changes nothing at a fixed rate.
- **1 in 15 game frames wasn't moved on.** `TornShare` took pans over pixel art for torn pictures (point 4 above). The report now counts those apart from cuts.

**Not checked yet**: 2.00 on a real display, and games with frame generation.

## 0. Rebuilt in 1.60 (Experimental only, off by default)

**1.64: check only. Nothing is strobed in any released build.**

The second try on a real PC (2026-12-12, Flatline 1.63, a DirectX 11 game at 60 fps, display at 120 Hz, RTX 4090) did show, and flickered violently in both modes. The report gave the cause: the presenter showed about 6,300 pictures a second on a 120 Hz display. The design below rests on one assumption, that handing a picture to the display with V-SYNC holds the presenter until the next refresh. On that PC the call came back at once (a driver setting can do that; which one is not known yet), so lit and dark pictures reached the screen in no order. The build machine never showed it, because its display always holds.

1.64 does not try a second fix on trust. It removes the possibility and measures:

- **No released build can show a dark refresh** (until 1.98, see the top). With the Motion clarity box checked and a mode picked, Flatline's window shows the game's picture unchanged, the game keeps its own pace and its own V-SYNC setting, and the regular limiter keeps working. The status, the notice in the game and the overlay say "check only".
- **The proof** (`core::RefreshLock`): the presenter measures every picture's turn (plan, draw, hand over) against the refresh period and adds up how far its pictures have run ahead of the display. They may never be more than half a refresh ahead, and the display's own count may show no more than one present per refresh. Two seconds of that prove the lock; one picture that isn't held loses it, and every loss doubles the time needed (up to 64 seconds). Strobing, when it returns, runs only while the proof stands, stops at once when it is lost, and starts again only at the start of a cycle.
- **Never faster than the display**: when the display does not hold a picture, the presenter waits for the next refresh itself, by the display's vblank signal, or by the clock where that fails. A second such picture within a second means the display does not hold pictures at all; from then on the presenter waits for every refresh itself, which gives one picture per refresh on any display. The 6,300 pictures a second cannot happen again whatever the driver does.
- **A fast game still shows**: in check mode the game is not held back, so it can hand frames over faster than their copies finish. The frame queue now keeps the oldest waiting frame (the first that can be shown) instead of dropping it for a newer one whose copy isn't finished; before, such a game could end up as one frozen picture.
- **The report** has three more lines: the verdict ("proven: one picture per refresh" or "NOT locked: the display did not hold 5980 of 6000 pictures"), the display's own count of presents and refreshes, how often Flatline waited itself and by which signal, how long a picture's turn takes, and any present result other than success. That is what decides how the lock is built for real graphics cards.
- **The build's own test** now has a display that does not hold the presenter (the test game's presenter hands pictures over without V-SYNC): the proof must fail, no picture may be strobed, and the pictures may not come faster than the display. It also runs the check mode as released builds do and compares the saved pictures with the game's own.

Strobing comes back to the Experimental build only after a check report from a real PC shows the lock, and with EeK's go.

**1.68: still check only; where each picture lands.** The 1.66 check report from the same PC: the display held none of Flatline's pictures (17,501 of 17,510 came back at once), so the present call can never pace strobing there. Flatline's own wait for the vblank signal did: 17,509 presents on 17,506 refreshes in about 146 seconds, with a few slips. Strobing paced by that wait needs every picture on a refresh of its own, because each slip would be a blink. 1.68 measures exactly that and still strobes nothing:

- **Landing, picture by picture** (`core::LandingCheck`, from DXGI frame statistics): pictures that went up on the refresh right after the one before, pictures that shared a refresh with another, refreshes that showed the picture before again, the number of slips and the longest clean stretch.
- **The refresh period** from the display's own vblank times one refresh apart: steady with a fixed refresh, varying where G-SYNC or VRR sets the refresh. And the time from each present call to the refresh the picture went up on.
- **The NVIDIA settings that apply to the game** (Flatline's presenter runs inside it, so the game's driver profile applies to it too): Vertical sync, Monitor Technology and G-SYNC globally, with where each value comes from (the game's profile, the global settings or the driver default). Vertical sync Off or Fast would explain why the display didn't hold the pictures.

The next design step, strobing paced by the vblank wait with a proof built from the display's own per-picture count, waits for this report, and strobing still needs EeK's go.

**1.72: still check only; real refresh changes told from time-stamp noise.** The 1.68 report from the same PC (Flatline 1.71, about 7 minutes): with Flatline waiting for the vblank signal itself, every picture went up on the refresh after the one before; the longest clean stretch was 235 s, and most of the 8 slips came from switching windows (the hidden time was counted as 2,430 refreshes showing the picture before). The driver settings were not the cause: Vertical sync "Use the 3D application setting", G-SYNC for full screen only. Open: 9% of refreshes were more than 2% off 8.33 ms (7.62 to 19.90 ms), which could be G-SYNC running on Flatline's window (each stretched lit refresh would be a flash) or noise in Windows' time stamps. 1.72:

- **Judges each refresh that is more than 2% off**: a late or early time stamp makes one refresh look long and the next short by the same amount, so the two add up to two periods (noise). A refresh that isn't made up for by the next one really took longer or shorter. The verdict "varies: G-SYNC or VRR sets the refresh" now rests on those alone.
- **Starts the display's count over each time Flatline's window goes up** and leaves out the first three looks, so window switches no longer count as slips or skipped refreshes.
- **Adds a blink line**: slips plus refreshes that really took longer or shorter, over the time Flatline's window was up, with one every so many seconds. That is what strobing paced by the vblank wait would have shown.
- **Frame analysis no longer rates the game's covered picture**: while Flatline's window covers the game, the game's frames are handed over, not shown, so they count as neither shown nor dropped, and the display lines (display rate, LFC, flicker risk) say they are not rated.

**1.75: still check only; what makes the refreshes uneven.** The 1.72 report (Flatline 1.74, about 9 minutes): 616 refreshes really took longer or shorter (only 5 pairs were time-stamp noise), 167 pictures shared a refresh, so strobing would have blinked about once every 0.7 s. The driver settings say G-SYNC is for full screen only, but a borderless flip-model window shown by independent flip counts as full screen to G-SYNC, and the report's presentation line counted Flatline's own window (it presents twice as often as a 60 fps game) as the game's. 1.75 tells the causes apart:

- **Long refreshes that are a whole number of refreshes** (2, 3 ...) are refreshes left out at a fixed rate (Windows' compositor or the display skipped them); lengths in between come from G-SYNC or VRR. The period line counts both and names the larger as the cause.
- **How Windows shows the pictures**: the present mode of Flatline's window and of the game's own swap chain, apart. G-SYNC can only change the refresh of an independent flip. The game's Presentation line no longer counts Flatline's window.

**1.77: still check only; Flatline's window kept away from G-SYNC.** The 1.75 report (Flatline 1.76, about 5 minutes): Flatline's window was shown by independent flip ("Hardware Composed: Independent Flip"), the game's own picture under it was composed, and 38,379 of 38,718 refreshes took longer than one period, at lengths in between whole refreshes (7.2 to 20.8 ms). G-SYNC was setting the refresh by Flatline's presents. The landing itself was clean: no slips in 323 s. Strobing needs a fixed refresh, so 1.77:

- **Draws Flatline's window at 254 of 255 opacity** (replaced in 1.78). A window that isn't fully opaque can't be an independent flip: Windows composes it with the desktop at the display's fixed rate, which G-SYNC set to "full screen only" leaves alone. No driver setting changes. The game shows through at 1 in 255, which is the same picture. Cost: being composed adds a step before the screen; the late hand-over below wins most of it back.
- **Hands each picture over late in the refresh** (`core::PresentLead`), to win back the delay of being composed. Windows' compositor takes the pictures presented before its turn shortly after a vblank and shows them one refresh later. Before, Flatline presented right after a vblank, so the game frame on screen was up to a refresh older than it needed to be, and the picture raced the compositor. Now, while Flatline waits for the refresh itself, it waits until a short lead before the next vblank, takes the game's newest frame and presents. The lead starts at 3 ms and shortens by 0.1 ms after every 2 s of pictures on their own refresh, down to 0.5 ms. A late picture (a refresh that showed the picture before again, or two on one refresh) lengthens it by 1 ms at once and sets a floor 0.25 ms above the lead that was late, so each display finds its point with a few late pictures at most. After 5 minutes without a late picture the floor comes down a step at a time, so a stray late picture (a hitch elsewhere) doesn't keep the lead long for good.
- **The report times the delay motion clarity adds**: "Latency: game frame to screen" runs from the game handing a frame over to the refresh it first went up on, and the line says the lead Flatline settled on and how often a late picture lengthened it.
- **The report says what the present mode means**: "G-SYNC can set the refresh of Flatline's window" for an independent flip, or "Windows composes Flatline's window" when composed. With it composed, the refresh period line should read "steady: fixed refresh". If Windows still shows it by independent flip, the fallback is fixed refresh in the game's driver profile, which needs EeK's go (it changes driver settings).

**1.78: still check only; a copied window, so nothing goes straight to the display.** The 1.77 report (Flatline 1.77, about 4 minutes): Flatline's window was composed as planned, but the game below it, now showing through at 1 in 255, went to the display by independent flip, and G-SYNC followed the game (nearly every refresh 2 or more periods long). The present-to-screen and latency numbers of that run are not usable: a composed flip-model window's frame statistics don't follow the display. EeK chose to try once more without driver changes before fixed refresh in the driver (which stays the fallback, and may later become a choice in the app). 1.78:

- **Flatline's window is opaque again and copied** (a blt-model swap chain; removed in 1.80): Windows always composes a copied window, and opaque it hides the game, so the game is composed too and nothing on screen is an independent flip that G-SYNC ("full screen only") could take. Cost: the copy and the composition add about one refresh before the screen. HDR needs a flip-model swap chain, so HDR games keep the flip path (`MotionPresentPath::Flip`); there only fixed refresh in the driver keeps the refresh steady.
- **Timing from Windows' compositor** (`DwmGetCompositionTimingInfo`, loaded at run time): a copied window has no frame statistics of its own, so the landing check compares Flatline's presents with the compositor's vblank count, the refresh period comes from the compositor's vblank times one refresh apart, and the way to the screen is estimated as the vblank after the present call plus one refresh (the compositor composes at a vblank and shows it a refresh later). Flatline paces the copied window itself: it presents without waiting (Windows copies the picture at once), waits for the compositor's vblank, then hands the next picture over a short lead before the following one (the 1.77 late hand-over). Nothing queues up, so the picture on screen is the game's newest. (On the build machine a copied window presented with V-SYNC queued pictures: game frame to screen averaged about three refreshes.)
- **The report says which way Flatline's window presents and where its timing came from**, and the present-mode line now also says when the game's own picture is an independent flip (G-SYNC can then set the refresh through the game).

**1.80: still check only; fixed refresh in the game's NVIDIA profile, and Flatline's window straight to the display again.** The 1.78 report (Flatline 1.78, about 4 minutes): the copy path ran, but Windows 11's "Optimizations for windowed games" (turned on by Auto HDR) changed the copied window into a flip-model one, which went to the display by independent flip, and G-SYNC set the refresh again (8.2 to 41 ms). Landing was perfect (no slips in 243 s). With three ways of keeping Windows from handing a picture to the display directly all undone by Windows or the driver, the copy path is removed, and the fallback EeK approved runs instead:

- **Fixed refresh for each game motion clarity is on in** (`SyncMotionFixedRefresh` in `src/app/main.cpp`): Flatline sets Monitor Technology: Fixed Refresh in that game's NVIDIA profile, the same setting as G-SYNC > Apps that flicker (the game shows in that list), and remembers that it set it (`motionFixedApps`). Turning motion clarity off for the game, or its Experimental box off, takes it back out; so does unchecking the game in Apps that flicker, until motion clarity is turned on for it again. Uninstall undoes all fixed refresh. Only NVIDIA cards; elsewhere nothing changes.
- **1.83: also when the game starts.** EeK's first 1.80 check ran in a game that had motion clarity on from an earlier build, so it was never turned on again and fixed refresh was never set (the report said "not set"). Now a game that starts with motion clarity on gets it too (`core::MotionFixedActionFor`), unless it was unchecked in Apps that flicker (`motionFixedOff`).
- **1.83: the late hand-over stays within a quarter of the refresh** (`PresentLead::kMaxShare`). EeK's next run, with fixed refresh on from the game's start, had a steady refresh (8 of 23,137 off) but 9 slips in 193 s; each pushed the lead 1 ms earlier, to 9.4 ms of an 8.3 ms refresh, and the slips kept coming, so they weren't late pictures. The longer lead only added lag (game frame to screen 16.4 ms on average).

**1.84: per game in the Motion tab, says what it changed, and the overlay fix.** EeK's 1.83 runs: lag down to 12.7 ms on average and 3 slips in 498 s with Flatline's overlay hidden, but 1,304 slips in 545 s with it shown. NVIDIA's G-SYNC indicator did not show in the game with motion clarity on (it did in other games), so G-SYNC is off there. NVIDIA lists this Game Pass game under its store package name; Flatline's Fixed Refresh is in a separate profile for its exe, which the NVIDIA Control Panel shows only with "Show only programs found on this computer" unchecked.

- **The overlay is raised only when needed** (`core::OsdNeedsRaise`): it was put back on top once a second, which made motion clarity's window under it lose a refresh each time.
- **The Motion tab starts with the game** (name, status, mode), then `core::MotionDriverText` (what Flatline changed in the NVIDIA driver and how to undo it), `core::MotionGamesText` (the games with motion clarity on) and "Turn off in a game…". The explanation moved below them. The box at the top reads "Allow motion clarity in games (experimental)".
- **In-game messages** name the driver change (`kMotionRestartNotice`) and the shortcut that turns it off; a pause motion clarity didn't choose is told once per game run (`core::MotionPauseWorthTelling`).
- **The driver reads a profile when the game starts**, so the first time the game needs a restart (`core::MotionNeedsGameRestart`, from the G-SYNC setting the game started with). The in-game notice says so, and the report has a "Fixed refresh" line: set or not, by whom, and whether it applies in this run.
- **Flatline's window is the 1.77 flip-model one, fully opaque.** With G-SYNC off in the game, a window that goes straight to the display is the lowest-lag way: the late hand-over (1.77) puts each picture on the very next refresh, with no compositor step.

**1.85: the overlay inside the picture, and no more test runs.** EeK's 1.84 run with the overlay shown still had 4,069 slips in 481 s: raising the window less often didn't help, because each of the overlay's ten redraws a second over motion clarity's window cost a refresh. EeK also asked for no more test runs: Flatline has to measure while EeK plays normally.

- **Flatline's overlay is drawn inside motion clarity's picture** (`core/osd_share.h`), the way RTSS and Special K draw theirs inside the game's. Flatline.exe writes the overlay's pixels to a section the DLL makes (`Local\FlatlineOsd.<pid>`, a sequence lock), the presenter uploads a new one after each present and blends it over the picture (premultiplied; in HDR at Windows' SDR content brightness), and Flatline.exe hides its own overlay window once the DLL says it shows it (`motionOsdShown`). Where the overlay doesn't fit inside the game's window, or the game's frame is stretched to its window, the window stays. A picture not renewed for 3 s is dropped (Flatline closed). The self-test hands over a see-through overlay in every run and fails if it isn't drawn.
- **The check status counts while you play** (`core::MotionLockTallyText`): "So far in this game: 3 slips in 8 min; the longest clean stretch was 4 min." It no longer asks for a report, and neither does the in-game message.
- **"Status: Ready. It shows…"** (one colon), and **no yellow line** while every mode only measures (the flicker warning returns when strobing does).
- Research behind the next step: Blur Busters and the author of ShaderGlass and ShaderBeam describe black frames from a separate window as fragile (they advise VRR and GPU scheduling off, even a second GPU), while RetroArch's runs inside the program's own frame loop. John Carmack's latency rules (little buffering, late hand-over) are what 1.77's late hand-over does. Flatline keeps its own window because the 1.55 design, inside the game's frame loop, flickered on every late game frame.

Motion clarity was turned off in 1.56 after it flickered at random, lit only half the screen at times and cost frame rate in a game locked to 60 fps. The cause was the design described in section 4: the game's own thread presented every refresh, so one late game frame made the display repeat a refresh that lit only part of the screen, and the present call held the game back while it waited for the added refreshes.

1.60 replaces that design. Sections 1 to 3 still apply; in sections 4 to 6 the parts about how refreshes are presented, Pulsar-style, DirectX 9, Vulkan and OpenGL describe the old engine and are history.

**How it works now**

- **Flatline's own thread shows every refresh.** FlatlinePacer.dll opens a borderless, click-through window of its own over the game, with its own Direct3D 11 device and swap chain, and one thread presents exactly one picture per refresh, with V-SYNC, whatever the game does (`src/pacer/motion_presenter.cpp`).
- **The game only hands its frames over.** Its Present copies the finished frame into a small ring of textures shared with that thread and returns. The game is no longer blocked for the added refreshes.
- **A cycle is always shown whole.** A game frame is taken at the start of a cycle (2, 3 or 4 refreshes). If the next frame isn't there in time, the frame before is shown again as a whole cycle: one repeated picture, the same light, no flash and no half-lit screen.
- **The game is timed to the scan, not the other way round.** A game that runs faster is let go just in time for its frame to be finished shortly before its cycle starts (little added lag). A game that is slower, or uses its own limiter, is never held.
- **If the display itself skips refreshes** (Windows or the GPU was late 3 times within 2 seconds), the strobing stops: the game is shown evenly lit at the same average brightness, and strobing returns after 5, then 15, then 60 seconds without trouble. A flicker fault can only turn into "no strobing", never into random flashes.
- **Whole refresh ratios only.** 60 fps on a 144 Hz or 165 Hz display would need 2.4 or 2.75 refreshes per frame; even with perfect timing the light then swings by 8 to 35% below the strobe rate, which is visible flicker. Those rates are no longer offered: use 60 fps at 120 Hz (Flatline switches the display), 72 fps at 144 Hz, and so on.

**What it supports**

- DirectX 11 and 12 games in borderless or windowed mode. Exclusive fullscreen can't be covered by another window; the Motion tab says so and the game runs as usual.
- DirectX 9, Vulkan and OpenGL games report "not supported yet" and run as usual. Pulsar-style is not offered.
- HDR, the bright-scene guard, split screen, the three CRT beam scans and the LCD guard work as before (same shader).

**How it is checked (nobody has to watch a flickering screen)**

- `tests/refresh_sim_tests.cpp` (Linux and Windows, every build): a simulated display, compositor and game drive the real timing logic (`src/core/refresh_pacing.cpp`) through 120, 144, 165 and 240 Hz, all scans, and eight kinds of game (steady, jittery, hitching, slower, faster, own limiter). It checks that every refresh gets a new picture, every row gets the same light in every cycle, the light has no component below the strobe rate, no frame rate is lost, and a late frame costs one repeated picture at most. The old engine's model fails the same checks.
- `Flatline.exe --motion-selftest` (Windows CI, fails the build): the real presenter in a small test game on Direct3D 11 and 12. From the presenter's own log of every picture it showed: every strobed cycle whole and in order, also while the game hitches and jitters; one picture per refresh; the game's frame rate kept; saved pictures of an even gray frame add up to the same light on every row; turning it off removes it with the next frame; other APIs report "not supported".

**What is not checked** (and why it is Experimental): a real graphics card and display. CI draws with the CPU (WARP) on a virtual display, so sharing frames between a game and the presenter on NVIDIA, AMD and Intel drivers, timing under real GPU load, G-SYNC displays, and other tools' overlays and limiters in the same game are untested until people run it.

**When it doesn't show (1.63)**

The first try on a real PC (2026-12-11, a DirectX 11 game at 60 fps on a 120 Hz display) never showed it: every frame went through the regular limiter and the game ran as usual. Nothing said so. The status was an unlabeled paragraph below every setting, and the report wrote its motion clarity line only with Low latency pacing. 1.63 changes what is said, not how it is shown:

- **The Motion tab's status** is labeled "Status:" and sits right under the game's name. While Flatline's own window is in front it reads "Ready", and says whether it has shown in this game at all ("It has not shown in this game yet" or "it has shown 7200 frames so far").
- **A notice in the game**, once: "Motion clarity is showing: ..." or "Motion clarity can't run in this game. Flatline's Motion tab says why."
- **The report** (Experimental build) always has its motion clarity lines, with any pacing and without a game: the setting, the game's mode and rate, the state in words, why it isn't showing now and every reason seen in this run (another app in front, another window of the game in front, the game drew nothing, the first copied frame never showed), the setup step that failed with its error code, what was there for a first picture (shared images, own swap chain, a game frame, a finished copy), and the counters (window shown, frames handed over, pictures, game frames). None of these is cleared when motion clarity stops, so a report taken after playing still tells. The self-test checks the same fields in every run.
- **The overlay** has a MOTION row while a mode is picked for the game: the mode and frame rate while it shows ("CRT beam · 60 fps"), "not showing" in amber while it is ready but no picture is up, "can't run" in red when the game isn't supported or a setup step failed (`core::MotionOsdRowFor`).

**Known limits**

- Windows composes the overlay window with the desktop. If the GPU is so busy that Windows misses refreshes, the strobing is held steady (above) instead of flickering.
- Frame rate caps from other tools (RTSS, the NVIDIA app) throttle every present in the game, Flatline's too. Turn them off for the game or set them above the refresh rate.
- NVIDIA Reflex 2 Frame Warp shifts the game's own final frame inside the driver; Flatline copies the frame before that, so Frame Warp most likely has no effect while motion clarity runs (not verified). Frame Warp itself needs the game's camera and depth data and can't be added from outside a game.
- Frame generation hasn't been tested with it.

**Sources**: Blur Busters' CRT beam simulator and its notes on frame pacing (github.com/blurbusters/crt-beam-simulator); ShaderBeam's source, which presents from its own window and thread and documents why not to use a waitable swap chain there (github.com/mausimus/ShaderBeam); Microsoft Learn on the DXGI flip model, `IDXGISwapChain::GetFrameStatistics`, `ID3D11Device5::CreateFence`, `ID3D11Device1::OpenSharedResource1` and `ID3D12Device::OpenSharedHandle`; NVIDIA's Reflex 2 Frame Warp article (nvidia.com, December 2026).

**1.89: the proof on each PC, and the stop (check only).** `core::StrobeGuard` (core/strobe_guard.h) replaces the lock check as the gate for strobing. The lock check could never pass where Flatline paces itself, which is what real PCs need. The guard gets the raw DXGI frame statistics once per picture, before the next one is drawn, and two things have to agree:

- the display's count: one new picture on each refresh. A repeat that a lost picture makes up for (two pictures, two refreshes) is caught at the refresh that had no new picture. The older tally ("So far in this game") can count that pair as on time, so it may show fewer slips than the proof does.
- the display's clock: each refresh lasts as long as the display mode says, within 5%. A late time stamp that the next one makes up for is noise. With G-SYNC on, the count was perfect while refreshes took 7 to 21 ms (1.76), so the count alone proves nothing.

The picture is steady while the proof runs: 2 minutes without a miss. A miss afterward ends strobing with the very next picture, and the proof then takes 5 minutes, then 10. The third miss ends it for that game. A hidden window or a new display mode starts the proof over without counting as a miss. No timing from the display means no strobing.

The simulation (tests/strobe_sim.h, tests/strobe_guard_tests.cpp) judges the light on the screen: a change of more than 10% over 50 ms is a blink, the size WCAG 2 counts as a flash. Black frames at 120 Hz, one hour each:

| Display | Without the guard | With the guard |
| --- | --- | --- |
| Good, 120 to 240 Hz | no blinks | strobes 97% of the hour, no blinks |
| 1.63 (pictures not held), 1.83 (uneven refreshes), 1.84 (overlay on top) | 200 to 550 blinks a minute | never strobes |
| VRR following a 60 fps game | flickers at 30 Hz | never strobes |
| Goes wrong while strobing (G-SYNC, an overlay, numbers stop) | keeps blinking | steady within 2 refreshes, 1 blink at most |
| 4 slips an hour | 4 blinks an hour | 2 on average, never more than 3 a game |

The guard can't foresee the first miss, so 3 blinks a game is its limit, not 0.

**PC freezes (1.89).** When a PC stops for a moment, the last picture stays up, and while strobing that is a black or a doubly bright one. So the presenter hands over a second, steady picture right after each refresh. It waits for the next refresh, and the real next picture replaces it in time. In a freeze the steady one goes up instead.

- `DXGI_PRESENT_RESTART` drops the waiting picture where the display queues pictures. Where it shows the newest one instead (Flatline's window on every real PC so far), the next picture replaces it anyway. That is also why the two aren't handed over together: the steady one would always win there.
- Still open: a freeze that starts between a picture's hand-over and its refresh, 1.75 of 8.3 ms in the 1.83 run. In the simulation a half-second freeze leaves a black or bright picture up in every case without the steady one, and in about a fifth with it.
- A display that keeps showing them (20 times and more than 2%) doesn't replace them, so it would lose refreshes: none are sent for the rest of the run (`core::StandbyCheck`).
- The counts leave these pictures out. If one goes up, that is a refresh without a new picture, so the guard stops the strobing.
- It runs only where Flatline sets the pace itself and the display reports its timing. Without it nothing may strobe in a game. A display that holds each present (none seen on a real PC so far) therefore never strobes yet.
- The self-test freezes the presenter for 400 ms while it strobes and reads the screen: steady with the waiting picture, black or bright without it.
- Windows 11's composition swapchain could close the open part: a present can carry a [target time](https://learn.microsoft.com/en-us/windows/win32/comp_swapchain/comp-swapchain) and be canceled later. That would replace the whole output path, so it is for later, and only if real PCs need it.

**Gentle start and stop (1.89).** Going straight into full strobing is a 17% change in light over 50 ms at 120 Hz (25% at 240 Hz), and so is leaving it. `core::StrobeEase` lets the strobe grow out of the steady picture over one second, evenly in both directions, so every cycle gives the same light. In the simulation the start doesn't show up at all (0%).

A stop can't fade, because a picture just failed. The first steady picture is darker or brighter instead, by the light the strobe was off its middle. That leaves 8% at 120 Hz, 11% at 180 Hz and 13% at 240 Hz, once. With the Brightness setting turned up, near-white areas have no room for more light and get less of it. Turning motion clarity off or switching to another window removes Flatline's window at once, without this.

Before the Stable build may strobe, the proof has to stand for whole play sessions on real PCs, by the report's own line.

A perfect lock is still a 60 to 72 Hz strobe, like a CRT. It isn't safe for everyone (see section 5), and turning it on stays a decision, not a result of this check. DXGI's counters: [flip model](https://learn.microsoft.com/en-us/windows/win32/direct3ddxgi/dxgi-flip-model). Flash limits: [WCAG 2](https://www.w3.org/WAI/WCAG22/Understanding/three-flashes-or-below-threshold.html).

## 1. Why moving pictures blur on an OLED

An OLED switches pixels in well under a millisecond, so the blur you see in motion is not the panel. It comes from **sample-and-hold**: each frame stays lit for the whole refresh while your eyes follow the moving object smoothly. The image smears across your retina by the distance the object moves while the frame is held.

Blur Busters' rule of thumb: **1 ms of persistence = 1 pixel of blur per 1000 pixels/second of motion.** At 144 fps on a 144 Hz display a frame is held 6.9 ms, so an object moving at 1920 px/s (half a 4K screen per second) smears about 13 px. At 72 fps it is held 13.9 ms: 27 px.

There are only two ways to shorten persistence: more frames per second (each shown for less time), or showing each frame for less than its full frame time and keeping the screen dark for the rest. A CRT did the second: each spot of phosphor glowed for about a millisecond.

## 2. What NVIDIA G-SYNC Pulsar does

G-SYNC Pulsar (2024 and later, on selected LCD monitors with a G-SYNC module or MediaTek scaler) combines **variable refresh rate with a strobed backlight**:

- The backlight flashes once per frame, after the LCD has finished changing, so each frame is seen for a short flash instead of the whole frame time.
- Because VRR changes the frame time all the time, the module **adjusts the flash's brightness and timing per frame**, together with adaptive overdrive, so the brightness stays steady and there is no flicker from the varying rate.
- The backlight is strobed in a **rolling** pattern that follows the LCD's scan-out, so the top and bottom of the screen are equally clear.

NVIDIA's own figure: a 360 Hz Pulsar monitor gives the motion clarity of a sample-and-hold display running at over 1000 Hz.

Pulsar is hardware: it needs a backlight. An OLED has none. Software can't flash a backlight, but it can do the next best thing on a fast panel: **draw black refreshes** between the game's frames.

## 3. What software can do on an OLED

The only tool software has is the refresh: it decides what each refresh shows. At 144 Hz one refresh is 6.94 ms, so:

- **Persistence can't go below one refresh** (6.94 ms at 144 Hz). Hardware strobing reaches 1 ms; software black frames at 144 Hz reach 6.9 ms, the same clarity as true 144 fps.
- **The game must run at half the refresh rate or lower** (72 fps at 144 Hz), because every frame needs at least one dark refresh after it.
- **Brightness drops** by the share of dark time: 50% at 2 refreshes per frame. HDR games have headroom above their white to win some of it back; SDR games don't.
- **The screen flickers** at the game's frame rate (72 Hz). Below about 55 Hz most people see it clearly, which is why Flatline offers no rate below 55 fps.
- **Every frame must arrive on time.** If a game frame is late, the TV repeats the previous refresh. With black frames that is a whole extra black refresh: a visible flash. Flatline pauses motion clarity when that happens 3 times within 2 seconds and resumes after 3 seconds at full rate.
- **VRR (G-SYNC) and fixed patterns don't mix.** With G-SYNC on, the display waits for frames instead of refreshing on a clock, so a late frame stretches the dark time and the brightness pumps. Blur Busters and ShaderBeam both advise turning VRR off for black frame insertion and the CRT simulator. Flatline's Pulsar-style mode is the exception, built for G-SYNC (section 4).

So on the S90F at 144 Hz the best any software can do is **72 fps with the clarity of 144 fps**, or 60 fps with a CRT-like scan. That is a real, visible gain for 60 to 72 fps games (retro games, emulators, console ports, games capped at 60), and no gain for games that already reach 144 fps.

## 4. Flatline's three modes

All three run in FlatlinePacer.dll, inside the game. The DLL takes over the game's Present call: for every game frame it presents 2 or more refreshes itself, with V-SYNC, drawing each one into the game's own back buffers (see `src/pacer/motion_dxgi.cpp` and `core/motion.h`).

| Mode | Each game frame | Frame rates at 144 Hz | G-SYNC | Brightness (SDR) |
| --- | --- | --- | --- | --- |
| Black frames | 1 lit refresh, then black | 72 fps, or 60 fps at 120 Hz | Off (fixed refresh) | 50% |
| CRT beam | A rolling scan from top to bottom with a phosphor fade (Blur Busters' CRT beam simulator) | 72 fps, 60 fps at 2.4 refreshes per frame, or 60 fps at 120 Hz | Off (fixed refresh) | about 50 to 70% |
| Pulsar-style | 1 lit refresh, then dark until the next frame | 72 fps, stepping down evenly to 50; or up to 60 fps at 120 Hz | On | about 50%, held steady |

- **Black frames** is the clearest: each frame lit for exactly one refresh. The plain case doesn't even copy the frame: the game's own frame is presented as it is, and the added refreshes are cleared to black. The Brightness slider above the clearest setting lets bright pixels spill into the next refresh (Timothy Lottes' idea of variable per-pixel persistence): brighter, with a little blur on bright things only.
- **CRT beam** uses the formula from Blur Busters' open-source CRT beam simulator (Mark Rejhon and Timothy Lottes, MIT license), rewritten for Flatline's schedule. Each row of pixels is "lit by the beam" at its own time through the frame and gives off its light from then on; each refresh shows the part of that light that falls inside it. Light is added up in linear light (the game's gamma is undone first), so there are no bands and the average brightness is exactly the Brightness setting. Rows near the bottom carry into the next frame's first refresh, as on a real CRT, which is why the shader reads the last three frames. Its flicker is softer than black frames because no refresh is fully dark, and it works at fractional ratios (60 fps on 144 Hz is 2.4 refreshes per frame), which black frames can't do without uneven flicker. Default brightness follows Blur Busters: 0.5 at 2 to 3 refreshes per frame, 0.7 at 3 or more.
- **Pulsar-style** is Flatline's take on Pulsar for an OLED with G-SYNC: each frame is presented, then one black refresh. With G-SYNC the display shows the frame for one refresh (6.9 ms) and holds the black until the next frame comes, however long that takes. So persistence stays at 6.9 ms whatever the frame rate, and the game can vary between 50 and 70 fps. Like Pulsar, it keeps the brightness steady when the frame rate drops: in HDR it brightens the lit refresh (up to 2.5x, using the TV's headroom); in SDR it lights the held refresh dimly instead (a little blur on slow frames rather than a brightness pump). The game is held just under half the refresh rate, where the V-SYNC queue times the two refreshes exactly, as in black frames.

  **Even frame times (1.27).** The first version let each frame come whenever the game finished it. On an OLED that flickers: the dark refresh lasts until the next frame, so every small wobble in the game's frame times changes how long each frame stays lit against dark, from one frame to the next, and the panel shows it as a brightness shimmer much like OLED VRR flicker. A strobed LCD backlight hides this; an OLED can't. Since 1.27 every lit refresh comes after the same time (the period), timed by Flatline to the microsecond. While the game keeps up, the period is two refreshes (72 fps at 144 Hz). When frames come late, the period goes up at once, by at most 15% a frame, never past 50 fps; once the game has had room to spare for 2 seconds it comes down again by 0.2% a frame. The brightness compensation follows the period, so it changes smoothly too. The game is let go just in time for its next lit refresh (its longest recent frame plus a margin), which keeps the added lag small. The Motion tab shows the frame rate Pulsar-style is giving ("up to 72 fps (now 61)").

### 60 fps games at 120 Hz (1.31)

60 fps is 2.4 refreshes at 144 Hz. Only the CRT beam can split refreshes like that; black frames and Pulsar-style ran a 60 fps game at 72 fps, which it can't reach, so they paused again and again, and each pause changed the brightness (a 60 fps console port with menus and loading at 58 to 60 fps showed this all the time). So every mode now offers **60 fps · display at 120 Hz**: while the game runs, Flatline runs the display at 120 Hz (`ChangeDisplaySettingsEx` with `CDS_FULLSCREEN`, a temporary mode Windows never saves) and every 60 fps frame gets exactly 2 refreshes, as 72 fps does at 144 Hz. The display goes back to Windows' own setting when the game closes, when motion clarity is turned off, when monitoring pauses and when Flatline exits; if Flatline is closed some other way, Windows restores its own setting itself, and a restart always does. At 120 Hz G-SYNC's top end is 120, well inside its range. The choice is only offered on displays above 125 Hz that have a 120 Hz mode at the same resolution and where 60 isn't already a whole share of the refresh (it is at 120 and 240 Hz). A TV may go dark for a moment at each switch; switching before the game sets up its graphics (when Flatline joins it as it starts) keeps that to the start.

**Auto** is the default frame rate. Since 1.97 it leaves the game at its own rate and moves each lit picture on to its moment (section 0a). Until then it held the game to refresh ÷ 2, or to 60 fps at 120 Hz.

### Pauses (1.31)

`core::MotionPauseGuard` decides when motion clarity pauses because the game fell behind:

- A stall over 250 ms (loading, alt-tab) is ignored: the picture froze anyway.
- Black frames and CRT beam: a frame half a period late made the display repeat a refresh, which flashes. Three within 2 seconds pause.
- Pulsar-style: a late frame only makes one dark refresh longer (G-SYNC holds it), so single slow frames don't count. It pauses only when the last 50 frames averaged below 50 fps.
- It resumes once every frame has kept up for 3 seconds. A pause within 30 seconds of the last resume waits 10 seconds, then 30, so a game on the edge doesn't switch on and off; a minute without a pause resets it.
- While paused, an SDR game is shown once per refresh at the same average brightness it had with motion clarity (the split screen's "game as it is" path of the shader), so only the sharpness changes, not the brightness. HDR games run at full brightness with motion clarity, so they pass through as they are.

### Brightness (1.31)

The Brightness setting is the picture's average light against the game without motion clarity. Each pixel's light for one game frame (brightness × refreshes per frame × the pixel's own brightness, in refreshes of full brightness) is packed into as few refreshes as it fits in: Timothy Lottes' variable per-pixel persistence.

- At the lowest setting (50% at 2 refreshes per frame) every pixel is lit for one refresh: the sharpest picture, at half the light. This is the default for black frames and Pulsar-style.
- Higher: a pixel that doesn't fit in one refresh at full brightness spills into the next. Dark and mid tones stay sharp; bright areas blur a little more. The picture is brighter.
- At 100% the picture is as bright as without motion clarity, but only pixels below half brightness still fit in one refresh: bright skies, white text and highlights blur as much as before. That is why it isn't the default in SDR, and why it is a setting: how much light you trade for sharpness depends on the game and the TV's own brightness.
- CRT beam's setting is Blur Busters' GAIN_VS_BLUR, the same trade (default 50% at 2 to 3 refreshes, 70% above).

In **HDR** the lit refresh can be brighter than the game's own white, up to the TV's peak. At 100% nearly everything (up to half the TV's peak) still fits in one refresh, so the picture keeps its brightness and stays sharp. HDR games therefore always run at 100% (before 1.31 black frames and Pulsar-style ran HDR at 50%); the slider is for SDR games and shows 100% (grayed) while an HDR game runs. The text under the slider says what the current position does.

### Bright-scene guard for OLEDs (1.33)

An OLED can show a small highlight far brighter than a full white screen: when much of the screen is bright at once, the TV lowers the brightness of the whole picture (ABL, automatic brightness limiting). The S90F holds roughly 250 to 300 nits on a full white screen against well over 1000 on a small window. With motion clarity in HDR the lit refresh carries the light of the dark one too, so a bright scene (snow, sky, a white menu) asks for about twice the game's own average, and the TV dims that refresh: the picture pumps or looks duller than the game.

Since 1.33 Flatline measures each frame's lit refresh on the GPU (a 64 x 36 grid of samples, sorted into brightness bins; read back a few frames later, no waiting) and keeps its average within the display's full-screen brightness. That value comes from Windows (`MaxFullFrameLuminance`, which the Windows HDR Calibration app sets); 250 nits is used when Windows doesn't know it. When the game itself already asks for more than that, the lit refresh is held to the game's own average, never brighter than without motion clarity.

- **Black frames:** the most light one refresh may carry is lowered; what doesn't fit spills into the next refresh, the same per-pixel spill the Brightness setting uses. The picture keeps its brightness; only the bright parts of a bright scene lose some sharpness while it lasts.
- **Pulsar-style:** its dark refresh must stay dark (G-SYNC holds it for a varying time), so the lit refresh is dimmed instead.
- The limit comes down within a few frames and goes back up over about a second, so it never jumps. The Motion tab's status says when a bright scene is being held ("bright scene held to 250 nits so the display won't dim it").
- CRT beam needs no guard: its rolling scan spreads the light over every refresh, so each refresh's average is the game's own.
- DirectX 11 and 12 since 1.33, Vulkan since 1.34 (the build server now compiles Vulkan's shaders, `tools/build-shaders.sh`). DirectX 9 and OpenGL have no HDR output.

The idea comes from BFI Presenter's ABL guard (artzox, GPL-3.0). Flatline's version is written from its description; no code is taken.

### Lower lag in black frames and CRT beam (1.33)

Flatline lets the game go at an even pace just above the frame rate and lets V-SYNC time each refresh exactly. That pace is slightly faster than the display, so the queue of presented refreshes slowly fills to the driver's limit (about three), and every frame waited that long before it was seen.

Where the swap chain reports when the refresh on screen started and how many presents wait behind it (DXGI frame statistics; DirectX 11 and 12 with flip-model swap chains, which nearly every current game uses), Flatline now holds the game until only the current frame's refreshes are left, plus room for the game's longest recent frame and a 2 ms margin. The game's next frame then starts later, with fresher input, and is shown sooner: up to about one game frame less lag (14 ms at 72 fps). A frame that still comes late widens the room by one refresh (at most three, which is the old behavior); 20 seconds without one narrows it again. Swap chains that give no timing (Vulkan, DirectX 9, OpenGL, and some windowed games) keep the old pacing. Pulsar-style already released the game just in time (1.27).

Idea from BFI Presenter's just-in-time release (artzox, GPL-3.0); Flatline's own code.

### Timing priority (1.33)

Blur Busters' advice to BFI Presenter (issue 67): a late refresh flickers, while a late game frame only stutters, so the strobe's timing comes first, then the driver, then the game. Flatline presents its refreshes on the game's own thread, so while it does that (and while it waits for the right moment) the thread runs at a higher priority, and the game's own priority comes back before its next frame starts. Flatline's waits already sleep with a high-resolution timer and spin on the clock for the last fraction of a millisecond before each present, as that advice recommends. The tips also name the Windows settings that make timing uneven: a power mode other than Best performance, and Dynamic refresh rate.

### LCD displays: no ghost images (1.34)

An LCD that is driven with the same polarity for a long time builds up a charge in its pixels, which shows as a faint ghost of the last picture (image retention). LCD panels flip each pixel's polarity on every refresh, so a pattern that lights every second refresh, as black frames at 2 refreshes per frame do, always meets the same polarity. Within minutes the panel can show a ghost that takes a while to fade; Blur Busters and the BFI Presenter issues (#57) report it on many LCD monitors. OLED, plasma and CRT have no such charge.

Since 1.34 the Motion tab asks which kind of display it is on first use ("Display type": OLED, plasma or CRT, or LCD; LCD is the safe default). On an LCD Flatline moves the lit refresh now and then, so every pixel meets both polarities:

- **2 refreshes per frame** (72 fps at 144 Hz, 60 fps at 120 Hz): every 5 seconds the lit refresh moves to the other one, eased over half a second so the picture doesn't jump.
- **4, 6 or more refreshes per frame**: the light moves slowly over one refresh and back, about 8 minutes each way, too slow to see.
- **3, 5 or other odd ratios**: nothing to do, the lit refresh already alternates polarity. CRT beam's fractional ratios spread the light too. Pulsar-style is left alone (its dark refresh must stay dark); the tips suggest black frames or CRT beam for long sessions on an LCD.

Each frame still gets the same amount of light, so brightness and sharpness don't change; only the moment of the light moves within the frame. OLED owners can pick OLED and skip it.

### Power settings and other tips (1.34)

When motion clarity starts, the Motion tab warns if Windows isn't on the Best performance power mode (Settings > System > Power & battery > Power mode), because the other modes let the CPU slow down between refreshes, which makes refreshes late. The tips also cover Pulsar-style on LCDs (it keeps the light on the same refresh, so long sessions can leave a faint ghost; black frames and CRT beam move it by themselves), laptops with two GPUs (connect the display to the port wired to the NVIDIA or AMD GPU, or set the laptop's GPU mode to that GPU only; copying each refresh across GPUs makes timing uneven), and several displays at different refresh rates (play in full screen, or close video and animations on the other displays if you see stutter).

### CRT beam: global refresh and colors kept together (1.49)

**Scan** (Motion tab, CRT beam only; for all games): **Top to bottom (softer flicker)**, the rolling scan and the default, or **Whole screen at once (no bands)**, Blur Busters' global refresh.

- *Why the rolling scan can band.* Each row is lit by the beam at its own moment, so the light of a row near a refresh boundary is split over two refreshes, while a row in the middle of a refresh gets it in one. The eye adds both up to the same brightness only if the display turns pixel values into light exactly as the shader assumes (a pure power law at the chosen Display gamma). A TV whose gamma differs, one that crushes the darkest steps to black, or one that dims as more of the screen lights up (ABL), turns that difference into horizontal bands; at fractional ratios (60 fps at 144 Hz is 2.4 refreshes per frame) the bands move. Blur Busters' known-issues page names the same causes, and their planned update listed near-black clipping as one.
- *Global refresh* is the Blur Busters CRT beam simulator's "global refresh" scan (`SCAN_DIRECTION 0`, "good to eliminate banding, best at FRAMES_PER_HZ >= 3"): every row is lit at the same moment and fades the same way, like an instant-scanout CRT or "phosphorescent BFI", Blur Busters' hybrid of black frames and the CRT simulation. Every row is split over the refreshes identically, so a display mismatch can only change the brightness of the whole picture, never one band of it (the unit test `GlobalRefreshHasNoBandsOnAMismatchedDisplay` models a gamma 2.4 TV with crushed blacks: the rolling scan's rows differ, global refresh's rows are identical).
- *The trade.* The whole screen flashes at once, so it flickers about as much as black frames rather than the rolling scan's softer flicker. At whole ratios (72 fps at 144 Hz, 60 fps at 120 Hz) every frame's light lands the same way; at 2.4 the start of each frame falls at a different point within a refresh, so the light is distributed a little differently frame to frame, which can show as a faint pulse. The Motion tab says so when that rate is picked.
- In HDR, global refresh puts the light into the first refresh as black frames do, so it gets the same bright-scene guard (an OLED's full-screen limit; 1.33). The rolling scan needs none.
- The LCD image-retention guard (1.34) works the same with either scan.

### CRT beam: Top to bottom, sharper (1.52)

A third **Scan** choice, from Timothy Lottes' rolling black frame shaders (RBF and BF2, MIT, (c) 2024 Timothy Lottes and Mark Rejhon; license in `third_party/lottes-rbf`).

- *The problem it solves.* In the rolling scan, a row whose turn falls mid-refresh has its light split half and half over two refreshes. That row is held on screen twice as long (twice the blur) and depends on the display adding the two halves up exactly (bands).
- *Lottes' anti scan-and-hold timing.* Each row's start, measured on the refresh grid, keeps its whole part and bends its fraction q to q^8 / (q^8 + (1 - q)^8), so it moves quickly past the middle. Most rows then light within one refresh, with thin soft seams between a few bands (2 bands at 2 refreshes per frame). The seams sit still at whole ratios and drift slowly at fractional ones (2.4), as the rolling scan's bands do.
- *The trade.* Each refresh still lights only its share of the screen, so an OLED's full-screen limit is no more stressed than with the rolling scan, and it needs no bright-scene guard; most rows get global refresh's sharpness. The light per frame is unchanged (unit tests `SharpRollingKeepsBrightnessPerFrame`, `SharpRollingLightsMostRowsInOneRefresh`).
- The warp is applied per frame (c, c-1, c-2) relative to the refresh grid, so fractional ratios keep their brightness, and the LCD guard's shift is added after it, so it still slides smoothly. Lottes' strength 8 is fixed.
- Not taken: Lottes' energy reservoir (Flatline's stateless spread over frames c to c-2 already conserves the light, with no per-pixel history to reset) and his ghost de-chroma slider (1.49 already keeps colors together).

**Colors kept together** (both scans). The original formula spreads each color channel on its own. A bright, saturated pixel, say a vivid red, has its red channel spill into the next refresh while its green and blue fit into the first. The sharp first refresh is then grayer than the pixel (green and blue at full share, red capped), and the spilled refresh shows only red: a duller picture with a colored trail behind moving bright objects. Timothy Lottes said in December 2025 that he had fixed "some of the greying issues" in his newer versions (Shadertoys MXdyzS, variable frame rate, and l3tyRX, fixed 2 frames) by changing the energy redistribution. Since 1.49 every channel of a pixel follows its brightest channel's timing, each at its own share. Each refresh shows the pixel's own color, no refresh is brighter than full in any channel, and the light per frame is exactly what it was. Dim channels of very bright pixels are spread over the same time as the bright one, so they are a little less sharp than before; gray and dark pixels are unchanged. Black frames and Pulsar-style are unchanged.

Lottes' shaders are CC BY-NC-SA, and they could not be opened from the build environment (Shadertoy blocks it), so Flatline's version is its own, written from his description of the problem; nothing is taken from them. His third Shadertoy (43VyRw) mixes spatial and temporal energy redistribution in a CRT scaler, which belongs to Phosphor (masks, scanlines) rather than Flatline. His variable frame rate version (MXdyzS) points at a CRT beam that follows G-SYNC; Flatline's CRT beam still needs a fixed refresh rate.

### HDR

FP16 swap chains are scRGB (linear, 1.0 = 80 nits); 10-bit swap chains are PQ only when the game set the HDR10 color space (`SetColorSpace1`, recorded by a read-only hook since 1.41). Before 1.41 every 10-bit swap chain on an HDR display counted as PQ, which washed out Unreal Engine games that draw SDR into 10-bit buffers; when the game set its color space before Flatline joined, the old guess is still used and the HDR tab says it is a guess. The display is read again when the game's color space, its monitor or its format changes. Flatline decodes either to linear light, scales by the TV's peak brightness (from Windows' display data), does the math there and encodes back. Because the TV's peak is usually well above the game's paper white, the CRT beam and Pulsar-style modes can make the lit refresh brighter and recover part of the brightness lost to the dark refreshes. SDR uses a pure power gamma (2.2 by default, as Windows and most TVs in PC mode use).

### Graphics APIs (1.25)

The modes work the same in every API; only the drawing differs. FlatlinePacer.dll hooks each API as the game loads it, and every API shares one frame loop (`motion_loop.cpp`), so the schedule, pauses and brightness are identical. On the test pattern (**A** switches the API) the refreshes of DirectX 9, Vulkan and OpenGL come out pixel for pixel the same.

| API | How the refreshes are drawn | Notes |
|---|---|---|
| DirectX 11, 12 | Flatline's shaders on the game's swap chain buffers | SDR and HDR (scRGB, HDR10). |
| Vulkan | Flatline's SPIR-V shaders on the game's swap chain images, on the game's queue | SDR and HDR. Flatline adds copy usage to the swap chain and asks for V-SYNC (FIFO) with 3 or more images when the swap chain is made, so **Flatline must be running before the game starts** (see below). |
| DirectX 9 (and 9Ex) | Shader Model 3 shaders compiled in the game, on the game's back buffer; the device state is saved and put back around each draw | SDR (8 and 10 bit). Flatline turns V-SYNC on when the device is made, follows Reset and ResetEx, and never keeps the game's device alive. |
| DirectX 8 and older, DirectDraw | Through a wrapper: d3d8to9 (DirectX 8 to 9) or dgVoodoo2 (set to DirectX 11) | Without one, the tab says the API isn't supported. |
| OpenGL | Flatline's own OpenGL context on the game's window, sharing the game's objects; the GPU waits for the game's frame (no CPU stall) and the game's context is given back before SwapBuffers returns | SDR (8 and 10 bit), OpenGL 2.0 or later for the CRT beam. |

**Joining a game as it starts.** A game whose profile has a motion mode is joined the moment Windows starts it, before it sets up its graphics: Flatline watches Windows' process-start events (one event per program start, no polling) while at least one game has a mode picked. Vulkan needs this, because a Vulkan swap chain can't be changed after it is made. The first time you pick a mode in a running Vulkan game, the tab asks for a restart; from then on the game is joined at its start. For the other APIs it means motion clarity runs from the first frame. If a DirectX 9 game made its device without V-SYNC before Flatline joined, the tab asks for a restart too.

### Frame pacing

In black frames and CRT beam, the game is released at an even rate just above refresh ÷ refreshes-per-frame, and the V-SYNC queue does the exact timing. Flatline's own frame cap is not used then (motion clarity sets the pace), and Flatline lifts its own NVIDIA driver cap for the game, because a driver cap below the refresh rate would throttle the added refreshes. The driver only drops a cap when the game starts, so the Motion tab says when a game restart is needed once.

PresentMon sees every refresh the DLL presents. The DLL writes the start time of each game frame into its shared block, and Flatline folds the added refreshes back into their game frame (`core::SubframeMerger`), so the overlay, the Analyzer and the reports show the game's own frame times (72 fps, flat), not 144 fps. The QD-OLED low-rate flicker rating is turned off while motion clarity runs, because the TV then runs at a fixed refresh.

## 5. Where it can't work

- **Games with anti-cheat**: the DLL can't load (the same rule as Flatline's limiter). Picking a mode there shows why and leaves it off, Alt+M says so, and fixed refresh isn't set. If the user allowed Flatline's limiter anyway, motion clarity asks on its own (`ConfirmLoad`, 2.01).
- **DirectDraw, DirectX 8 and older without a wrapper, software-drawn games**: not supported. Use d3d8to9 or dgVoodoo2 (DirectX 11 output). The tab says when no supported API draws the game.
- **Vulkan games started before Flatline**: the swap chain is already made; restart the game with Flatline running. Vulkan games that present from a queue without graphics or compute, or with a swap chain format Flatline can't copy, are not supported (rare).
- **HDR in DirectX 9 and OpenGL**: not supported (these APIs have no standard HDR output; Windows' Auto HDR works on top). Floating-point OpenGL windows are left alone.
- **Multisampled OpenGL windows** (anti-aliasing on the window itself, not in the game's own buffers) and OpenGL below 2.0: black frames only, or not supported. Most games render to their own buffers and are fine.
- **DirectX 9 games on other swap chains**: only the device's main swap chain gets motion clarity; extra windows run as usual.
- **Some DirectX 12 games**: Flatline's added refreshes use the game's own swap chain buffers. Almost every engine asks the swap chain which buffer to draw into next, but a game that counts its buffers itself would draw into the wrong one (a jumping picture or old frames). Turn motion clarity off for such a game. DirectX 11 games can't have this problem.
- **Displays below 110 Hz**: no room for a dark refresh at a frame rate that doesn't flicker badly.
- **Games that can't hold the frame rate**: motion clarity pauses (see Pauses). 60 fps games: use Auto (1.97), or 60 fps at 120 Hz. Otherwise lower the game's settings, or pick a lower rate.
- **Other frame rate caps** (RTSS, the NVIDIA app, the game's own) below the refresh rate hold the added refreshes back. RTSS starts with MSI Afterburner; give the game no RTSS limit, or one above the refresh rate.
- **Frame generation** works (the generated frames count as game frames) but adds its own lag.
- **Flicker**: these modes flicker at 55 to 72 Hz. They are off by default, warn before the first use, and should not be used by anyone with photosensitive epilepsy or flicker sensitivity.

## 6. Settings for the S90F

- Picture mode **Game** (Game Mode on), Motion Plus / LED Clear Motion and other motion smoothing off.
- 4K at 144 Hz in Windows.
- Black frames and CRT beam: G-SYNC off for that game (NVIDIA Control Panel > Manage 3D settings > Program Settings > Monitor Technology: Fixed Refresh). Pulsar-style: G-SYNC on.
- Raise the TV's brightness (Brightness / Peak Brightness) to make up for the darker picture. In HDR games Flatline uses the TV's spare brightness by itself.
- Try the test pattern first (Motion tab > **Open test pattern…**): 1 to 4 pick a mode, C split screen (left half off, right half the mode; the off half is dimmed to the same average brightness, so only the sharpness differs), F frame rate (only CRT beam has a second one at 144 Hz: 60 fps), G scan (CRT beam: top to bottom or whole screen at once), Up and Down speed, Esc closes. Moving lines should look sharp, with no doubled or trailing edges.

## 7. Sources

- NVIDIA, "G-SYNC Pulsar" announcement and technology pages (CES 2024, 2025 monitor launches).
- Blur Busters: "Blur Busters Law: The Amazing Journey To Future 1000Hz Displays", motion blur and persistence articles, and the forums on software BFI.
- Blur Busters CRT beam simulator, https://github.com/blurbusters/crt-beam-simulator (MIT, Mark Rejhon and Timothy Lottes), and its README's settings advice (SDR, VRR off, GAIN_VS_BLUR).
- Blur Busters, "CRT Simulation in a GPU Shader, Looks Better Than BFI" (https://blurbusters.com/crt), the simulator's `SCAN_DIRECTION` global refresh option and its known-issues page (banding causes), and the planned winter 2025 update's global mode and near-black fix. Mike Chi (RetroTink) confirmed in December 2025 that RetroTink 4K uses this Blur Busters variant of the rolling scan.
- Timothy Lottes, December 2025 replies on the CRT beam: greying fixes by changed energy redistribution (Shadertoy MXdyzS, l3tyRX) and spatial plus temporal redistribution (43VyRw). The Shadertoy pages carry a CC BY-NC-SA label, but the code headers are MIT (RBF, BF2: Lottes and Rejhon) and MIT-0 (DBM: Lottes); 1.52 uses the RBF/BF2 anti scan-and-hold timing under MIT.
- ShaderBeam (MIT), a desktop BFI and CRT-simulator overlay: notes on VRR, GPU load and flicker.
- RetroArch's BFI and "Shader subframes" (the same subframe idea in an emulator).
- BFI Presenter, https://github.com/artzox/BFI-Presenter (GPL-3.0): the ABL guard and just-in-time release ideas behind 1.33, and the LCD image-retention and setup advice in its issues #57 and #67 behind 1.34 (no code used).

## Fixes for HDR games (1.42)

The same shader carries three fixes for games with their own HDR (core/hdr_fix.h, tested in tests/hdr_fix_tests.cpp): a gamma 2.2 black floor below the SDR reference white, a brightness factor and the BT.2390 EETF on the brightest channel (a 10,000-nit source fitted under the display's peak or a chosen peak; the other channels are scaled with it, so hue is kept). They are applied right after decoding to linear light, so motion clarity works on the fixed picture. With motion clarity off, `GradeFrame` (motion_loop.cpp) copies the game's frame, draws the fixed picture back into the same image and the game's own Present (DXGI) or Flatline's present of that image with the game's semaphores (Vulkan) shows it: no extra refreshes, no change to the sync interval. SDR frames are left alone.

Details: scRGB colors outside sRGB have negative channels; the fixes grade each channel's size and keep its sign, so wide-gamut colors survive with motion clarity off. With motion clarity off, DirectX 11 and 12 keep one copy of the game's frame instead of three (the ring grows when motion clarity turns on; Vulkan always has three). Presents with `DXGI_PRESENT_DO_NOT_WAIT` or `DXGI_PRESENT_TEST` are left alone, since the game may send the same frame again. A swap chain where the fixes can't start is marked for the HDR tab only and isn't tried again until the fixes are turned off; motion clarity's own state isn't touched.

## SDR to HDR (1.43)

`pacer/sdr_hdr.cpp` (math in `core/sdr_hdr.h`, tested in `tests/sdr_hdr_tests.cpp`). Its hooks go in only after the app sets `sdrHdrOn` for the game and signals the DLL's wake event (`Local\FlatlinePacerWake.<pid>`): DXGI's `CreateSwapChain`, `CreateSwapChainForHwnd` and `CreateSwapChainForCoreWindow`, the swap chain's `GetBuffer`, `GetDesc`, `GetDesc1`, `ResizeBuffers`, `ResizeBuffers1` and `CheckColorSpaceSupport`, and the device's `CreateRenderTargetView` and `CreateShaderResourceView`; `SetColorSpace1` and `Present` were already hooked.

- An 8-bit SDR Direct3D 11 or 12 swap chain is created (or resized) as `R16G16B16A16_FLOAT` with the scRGB color space. The game gets stand-in textures in its own format family (typeless, so `_SRGB` views work as they do on real swap chain buffers), and the swap chain's description still reports the game's format. Views made without a description, and each stand-in's `GetDesc` (through a per-object copy of its vtable), report the game's typed format.
- Before each Present, on the game's own queue: a 1 x 1 pass measures a 32 x 18 grid of the frame for the bright-scene limiter (ping-ponged, so it eases from frame to frame), then a full-screen pass decodes the stand-in (gamma 2.2 or sRGB), puts it at Windows' SDR white and stretches luminance above 0.5 toward the chosen peak, keeping hue. The game's own Present shows the real buffer.
- Direct3D 11: the game draws into one stand-in for buffer 0 (as with any DirectX 11 swap chain), and the passes run on the immediate context under Flatline's own device context state (`SwapDeviceContextState`), so the game's bound state is untouched. An older bitblt (DISCARD or SEQUENTIAL) swap chain is made a flip-model one (HDR needs it), with at least 2 buffers; the game still sees its own swap effect and buffer count. Its shaders are built for shader model 4.0, so feature level 10 devices work too.
- A game that switches to a 10-bit or float format of its own gets its swap chain back unchanged. A swap chain made before the hooks went in is converted at its next resize.
- Off (with a reason for the HDR tab) for other APIs, DLSS Frame Generation, Special K, RenoDX/Luma/AutoHDR add-ons, vkd3d-proton, DXVK, GDI-compatible, multisampled or composition swap chains, and when Windows HDR is off on the game's display. Turned off while running, the shader keeps the converted swap chain at plain SDR brightness.

## ReShade preset import (1.44)

`core/reshade_preset.cpp` (tested in `tests/reshade_preset_tests.cpp`), in the app only; nothing changes in the DLL. A preset is parsed as ReShade writes it: the lines before the first section are ReShade's own (`Techniques=Name@File.fx,...` lists the effects that are on), and each `[File.fx]` section holds `UNIFORM=value` lines (vectors comma separated). Settings a preset leaves out are at the effect's default.

- **AdvancedAutoHDR** (Pumbo, MIT): `IN_COLOR_SPACE` 4 or 5 (scRGB, HDR10) means a game with its own HDR: `FIX_SRGB_2_2_GAMMA_MISMATCH_TYPE` -> deeper blacks, `HDR_TONEMAP` and `HDR_PEAK_WHITE` -> highlight fit and its peak, `OUTPUT_WHITE_LEVEL_NITS / SOURCE_HDR_WHITE_LEVEL_NITS` -> brightness. Otherwise an SDR game: with an `AUTO_HDR_METHOD` (and `AUTO_HDR_SHOULDER_START_ALPHA` under 1) it becomes SDR to HDR with `AUTO_HDR_MAX_NITS` as the peak; `IN_COLOR_SPACE` Auto or sRGB -> the sRGB curve, gamma 2.2 -> gamma 2.2. Inverse tone mapping alone has no match.
- **RenoFX HDR Toolkit** (MIT): `INPUT_TRANSFER` HDR10 or scRGB (or Auto with `HDR_BOOST` 1x) means a game with its own HDR: `GAMMA_CORRECTION` -> deeper blacks, `TONEMAP_ENABLED` and `TONEMAP_PEAK_NITS` -> highlight fit, `GAME_BRIGHTNESS_NITS / INPUT_SCALING_NITS` -> brightness. With `HDR_BOOST` above 1x it is SDR to HDR: peak = boost x `GAME_BRIGHTNESS_NITS`, at most `TONEMAP_PEAK_NITS` while the tone mapper is on; sRGB (or Auto) without SDR EOTF emulation -> the sRGB curve; `HDR_BOOST_APL_LIMITER` -> the bright-scene limiter.
- Peaks are kept between 200 and 10,000 nits (the sliders then stop at the display's peak) and brightness between 50% and 200%. Paper white always follows Windows' SDR content brightness. Every other setting of the effect that the preset moved off its default is listed as not imported. With both effects in a preset, the one that is on (else the first listed) is used.
