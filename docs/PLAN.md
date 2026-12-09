# SpikeBuster — Plan

Prepared 2026-11-05. Base: ResID 0.12.0 buildfix1 (its unchanged copy is in git history).

## 1. Summary in plain words

SpikeBuster will be a Windows frame-rate limiter whose single job is to make every frame arrive at exactly the same interval, so the frame-time graph is flat and the OLED's refresh rate stops moving around. A refresh rate that does not move is the most effective way to suppress OLED VRR flicker while leaving VRR/G-SYNC on.

Two facts shape the plan:

1. **OLED VRR flicker is rooted in the panel hardware.** It cannot be removed by software. It can be made close to invisible by keeping the refresh rate steady, because the flicker only appears when the refresh rate changes.
2. **No limiter can remove every spike.** A limiter can only delay frames that arrive early. If the game itself stalls (shader compilation, asset streaming, CPU hitch), that frame is late and nothing outside the game can make it on time. What SpikeBuster can do is choose a cap with enough headroom that those stalls become rare, avoid making them worse, and recover from them without the "catch-up" bursts that other limiters produce.

ResID is a resolution and presentation analyzer, not a limiter. Its useful parts carry over directly: the Windows event tracing (ETW) collector built on Intel PresentMon, foreground-game detection, the overlay, RTSS output, and the safe settings code. The limiter itself is new work.

## 2. Is OLED VRR flicker hardware-based? Yes.

OLED panels are calibrated (gamma and drive voltages) for a fixed refresh rate. With VRR, each frame is held on screen for a different length of time, which changes how much charge each sub-pixel receives. The result is a visible brightness change, strongest in dark gray and near-black content, where the eye is most sensitive. TFTCentral's measurements describe it as gamma moving away from its optimum, with "overcharging and misfiring of the OLED subpixels". Rtings, DisplayNinja and oled.reviews all agree that unstable frame rates are the trigger.

Specific triggers, from the sources:

- Large or sudden frame-rate swings, even inside the VRR range.
- Low frame rates. QD-OLED panels show random gamma spikes that become more frequent as the refresh rate falls.
- Crossing the LFC boundary (where the GPU starts doubling frames below the VRR minimum). TFTCentral calls the shade change at that point "fairly significant and jarring".
- Loading screens and menus: dark, and the frame rate jumps between very high and very low.
- Unit-to-unit variation. Two identical displays can flicker differently.

Implications for the S90F:

- Samsung's 2025 OLEDs, including the S90F, support NVIDIA G-SYNC Compatible and up to 144 Hz. Depending on size and region, an S90F uses either a Samsung QD-OLED or an LG WOLED panel. Your 77" model is confirmed QD-OLED. On QD-OLED, flicker shows up as random gamma spikes that get more frequent at lower refresh rates. WOLED panels behave differently: their gamma tracks the frame rate closely.
- Owners of the closely related S95F report strong flicker in Unreal Engine 5 games. A cap near 80 fps helped somewhat, a 60 fps cap made it much worse, and narrowing the VRR range with CRU is not possible over HDMI. That matches the hardware explanation: the fix is a steady, reasonably high refresh rate, not a display-side setting.
- Display-side anti-flicker modes exist on some monitors. They narrow the VRR range and reduce the size of the flicker but never remove it. The S90F has no such toggle, so SpikeBuster has to work on the source side.

Conclusion: flicker cannot be eliminated with VRR on. It can be made rare and small by (a) holding the frame interval constant, (b) keeping the frame rate high and well above the LFC boundary, (c) never letting the rate jump sharply, and (d) covering the menus and loading screens where the worst swings happen.

## 3. What existing tools do

| Tool | How it limits | Strengths | Weaknesses for this goal |
| --- | --- | --- | --- |
| RTSS | Injects into the game and waits inside the Present call. Async, front-edge and back-edge modes; also a Reflex-based mode for D3D11/12 | Very flat frame times; works in almost any game | Adds about one frame of latency versus in-game caps (Blur Busters, Battle(non)sense). Back-edge mode "catches up" after a stutter with a very short frame (18 ms then 2 ms), which is a refresh-rate jump the OLED can show |
| Special K | Injects; high-resolution timers with a short busy-wait at the end; can drive NVIDIA Reflex sleep itself; Latent Sync for VRR-off use | Best-in-class pacing and latency, render-queue control, Reflex injection | Large, hook-heavy, game-specific quirks; Latent Sync is a VRR-off feature |
| framepacer (Steam) | Injects a DLL and holds each finished frame until its slot, using a high-resolution timer; switches to a Reflex-based limiter under frame generation | Simple, flat graphs | Anti-cheat risk (EAC/BattlEye/Vanguard warnings), latency cost, no flicker logic |
| Latence | Measures through PresentMon/ETW without injecting | Anti-cheat safe measurement | Measurement only |
| endjynn/frame-pacer | Linux Vulkan layer / preload shim | Clean layer design (MIT) | Linux only; useful as a design reference |
| NVIDIA driver "Max Frame Rate" | Driver-level, no injection | Anti-cheat safe; low latency; cooperates with Reflex | Slightly less flat than RTSS; no flicker logic; manual per-game setup |
| In-game limiters | Engine-level, before simulation | Lowest latency | Quality varies widely by game |

None of them decide the cap for you, avoid LFC, smooth unavoidable rate changes, or treat menus and loading screens specially. That gap is where SpikeBuster adds value.

## 4. NVIDIA Reflex: principles to reuse

Reflex keeps the GPU's render queue empty by making the CPU wait before it starts a frame, instead of after the frame is finished. The NVAPI and Vulkan `VK_NV_low_latency2` specifications expose three pieces SpikeBuster can use:

1. **Wait at the start of the frame, not at Present.** Waiting before input sampling gives the same flat timing as a Present-side wait without a frame of extra latency. SpikeBuster's precision pacer (section 5) places its wait there when it can.
2. **A minimum present interval is a limiter.** Reflex's `minimumIntervalUs` caps the present rate inside the driver's sleep. In games that already ship Reflex, SpikeBuster can set this interval rather than adding its own wait. This is the approach RTSS and Special K use for frame-generation games.
3. **Per-stage latency markers.** Reflex reports simulation, render submit, driver, queue and GPU times per frame. SpikeBuster uses the same breakdown in its diagnostics, built from ETW where Reflex is absent, so it can show whether a spike came from the CPU, the GPU or the queue.

The default upper cap copies the cap Reflex applies by itself when G-SYNC and V-SYNC are on. The community measures it as roughly refresh − refresh²/3600, which gives 138 fps at 144 Hz.

## 5. SpikeBuster architecture

Two layers. The first works everywhere. The second is optional and per game.

### Layer A — External controller (no injection, safe with anti-cheat)

Runs as a normal Windows app, like ResID does today.

- **Measure.** Upgrade the vendored PresentMon analysis from 1.10 to the current 2.x PresentData so SpikeBuster records both when the game submits frames and when the display actually changes. Display-change timing is what drives the OLED's refresh rate, so it is the number that matters for flicker.
- **Apply the cap through the driver.** On NVIDIA, write the per-game Max Frame Rate (and, where useful, Low Latency Mode) into the game's driver profile using NVIDIA's documented profile API (NVAPI DRS). No hooks and no game memory access are involved, and the driver's own limiter does the waiting. Changes are recorded and restored on exit. AMD (ADLX frame-rate target) is a later phase.
- **Choose the cap automatically (Auto-Lock).** Sample the game for a short period, take its sustained low (for example the 1st percentile of frame rate), subtract a safety margin, and clamp the result between a floor above the LFC boundary and the Reflex formula ceiling. Re-evaluate slowly with hysteresis so the cap does not hunt.
- **Flicker Guard** (section 6).
- **Report.** Overlay, RTSS line and a session log: flatness score, spike count, LFC crossings and a flicker-risk score.

### Layer B — Precision pacer (opt-in, per game, single-player only)

For the last stretch of flatness and for frame-generation games, an optional module that loads into the game's process, the way RTSS and Special K do:

- Waits on a high-resolution waitable timer, then spins for the final fraction of a millisecond for sub-0.1 ms accuracy.
- Waits at frame start (Reflex principle 1) where the API allows it, otherwise at Present.
- Uses Reflex `minimumIntervalUs` in Reflex-enabled games instead of its own wait.
- Never makes catch-up frames after a stall (unlike RTSS back-edge mode). The schedule restarts from the late frame so the refresh rate moves once, not twice.
- Refuses to run when known anti-cheat is present, and lists games where it is off.

Layer B breaks ResID's "no injection or hooks" rule. It is therefore opt-in, kept in a separate module, and blocked in games with anti-cheat. You approved this on 2026-11-05 (section 10).

## 6. Flicker Guard: keeping VRR on with as little flicker as possible

Each feature targets one of the triggers in section 2. Items marked *hypothesis* are new ideas that need testing on your S90F before they become defaults.

1. **Hard flat cap.** One fixed interval, chosen by Auto-Lock so the game can hold it nearly 100% of the time. This removes most refresh changes.
2. **LFC floor.** The cap is never set below a floor safely above the TV's VRR minimum (by default about 80 fps, assuming the usual 48–144 Hz HDMI range, which SpikeBuster will read from the display). This avoids LFC switching, which the sources identify as the harshest flicker, and matches S95F owners' reports that 60 fps was worse than 80.
3. **Rate ramping (*hypothesis*).** When the cap must change, step it over many frames (for example 1% per frame) instead of jumping. The panel's brightness then drifts slowly rather than flashing. The same applies when Auto-Lock lowers the cap for a heavy area.
4. **No catch-up after stalls.** See Layer B. This also applies to how Layer A sets the driver limiter.
5. **Menu and loading-screen guard.** Keep the cap active outside gameplay so menus cannot jump to hundreds of fps, and detect loading phases (very unstable intervals with low GPU load) to hold the last steady rate.
6. **Dark-scene headroom (*hypothesis*).** Since flicker is mostly visible in dark scenes and SpikeBuster may not read the screen, offer a per-game "safe cap" a few percent lower for dark, demanding games (horror, UE5) that the user can switch on.
7. **Display recipe for the S90F.** Game Mode on, VRR on, G-SYNC Compatible on in the NVIDIA app, driver V-SYNC on as a safety net (Blur Busters G-SYNC 101), in-game V-SYNC off, and 144 Hz. The recipe also tests Shadow Detail and black-level settings, which change how visible near-black flicker is.

## 7. "Perfect frame times": targets

Targets are measured with PresentMon display-change timing during a fixed 5-minute run per game:

- At least 99.5% of frames within ±0.2 ms of the target interval (Layer B) or ±0.5 ms (Layer A).
- Zero frames shorter than the target interval minus 0.5 ms (no catch-up bursts).
- Zero LFC crossings during gameplay.
- Added latency no higher than the NVIDIA driver limiter (Layer A) or an in-game limiter (Layer B, Reflex games).
- Long frames caused by the game itself are reported separately as "game stalls", not counted as limiter failures, so the numbers stay honest.

Flicker is checked visually. A phone's slow-motion camera on a dark gray test scene is the cheap reference method. Rtings and TFTCentral use a light sensor.

## 8. Roadmap

Each phase ends with a working, tested build you can run.

| Phase | Delivers | Done when |
| --- | --- | --- |
| 0. Foundation | Rename to SpikeBuster; CMake test target for pure logic (ResID's handoff asked for this); GitHub Actions Windows build; PresentMon 2.x upgrade | Release build and tests pass in CI |
| 1. Analyzer | Live frame-time graph, flatness score, spike and LFC counters, flicker-risk score, session log, CSV export | Numbers match PresentMon's console tool on the same run |
| 2. Driver cap + Auto-Lock | NVIDIA profile cap with backup and restore, Auto-Lock, LFC floor, per-game rules | Targets in section 7 for Layer A met on 3 of your games |
| 3. Flicker Guard | Menu/loading guard, rate ramping, dark-scene safe cap, S90F recipe check | Slow-motion test shows less flicker than a plain cap at the same average fps |
| 4. Precision pacer (approved) | Opt-in in-process module: timer + spin, frame-start wait, Reflex interval, anti-cheat block list | Layer B targets met; latency no worse than RTSS |
| 5. Polish | AMD support, installer, tray, per-game profiles UI | — |
| 1.14 Overlay check | Finds other limiters and overlays (RTSS, Special K, Lossless Scaling, Steam, Discord, ReShade, OBS...) by one check at game start plus ETW process and DLL-load events, no timers. Offers to close only real conflicts (never Afterburner, Steam or Discord) and shows fixes; RTSS's own limit is read, never written | RTSS with a limit is flagged, ReShade is not; report shows DLL load events arriving |

Testing on your PC needs your OK per run, as the ResID handoff requires. The cloud environment can build and run unit tests, not games.

## 9. Risks and limits

- Some games stall for reasons only the developer can fix. SpikeBuster will show this clearly rather than hide it.
- Driver profile settings can be overwritten by the NVIDIA app. SpikeBuster re-checks them when a game starts.
- Panel variation means the hypothesis features need testing on your TV specifically.
- Layer B carries the same anti-cheat ban risk as RTSS, Special K and framepacer when misused. The block list and opt-in exist for that reason.
- Windows HDR, DLSS frame generation and "Smooth Motion" each change the present path. Each one gets its own test case.

## 10. Decisions needed from you

1. **Optional in-process pacer (Layer B): approved 2026-11-05.** It is opt-in, single-player only, blocked in games with anti-cheat, and built after Layer A and Flicker Guard ship.
2. **Hardware (provided 2026-11-05, resolved):** Samsung 77" S90F (QN77S90FAGXZD, EU model) and NVIDIA RTX 4090 (MSI Suprim Liquid X). The user confirmed the panel is QD-OLED, so Flicker Guard defaults are tuned for QD-OLED: random gamma spikes that become more frequent at lower refresh rates. This favors a high, steady cap and a firm LFC floor. The RTX 4090 supports Reflex, DLSS Frame Generation and driver Smooth Motion, so the NVIDIA paths in Layers A and B are the primary target; AMD stays a later phase.

## 11. Sources

- TFTCentral, Exploring and testing OLED VRR flicker — https://tftcentral.co.uk/articles/exploring-and-testing-oled-vrr-flicker
- Rtings, VRR Flicker Problem in Monitors — https://www.rtings.com/monitor/learn/research/vrr-flicker
- oled.reviews, OLED VRR flicker guide — https://oled.reviews/guides/oled-vrr-flicker/
- DisplayNinja, What is VRR brightness flickering — https://www.displayninja.com/what-is-vrr-brightness-flickering/
- Blur Busters, G-SYNC 101 optimal settings — https://www.blurbusters.com/gsync/gsync101-input-lag-tests-and-settings/14/
- Blur Busters forum, Battle(non)sense "Cap your fps" discussion — https://forums.blurbusters.com/viewtopic.php?p=44278
- Blur Busters forum, Special K Latent Sync — https://forums.blurbusters.com/viewtopic.php?p=74924
- Guru3D, RTSS async vs back-edge vs front-edge — https://forums.guru3d.com/goto/post?id=6124865
- Guru3D, RTSS development thread (Reflex limiter) — https://forums.guru3d.com/threads/msi-ab-rtss-development-news-thread.412822/page-218
- NVIDIA, Reflex SDK latency article — https://developer.nvidia.com/blog/optimizing-system-latency-for-esports-with-nvidia-reflex-sdk
- Khronos, VK_NV_low_latency2 — https://docs.vulkan.org/spec/latest/chapters/VK_NV_low_latency2/low_latency2.html
- NVIDIA, NVAPI driver settings (DRS) API — https://docs.nvidia.com/nvapi/group__drsapi.html
- framepacer — https://framepacer.com/
- Latence, framepacer analysis — https://latence.app/en/framepacer-frame-pacing
- endjynn/frame-pacer — https://github.com/endjynn/frame-pacer
- ComputerBase forum, Samsung S95F VRR flicker reports — https://www.computerbase.de/forum/threads/samsung-s95f-schreckliches-vrr-flackern.2257589/
- TechSpot, Samsung 2025 OLED TVs support G-SYNC — https://www.techspot.com/news/107979-samsung-2025-oled-tv-lineup-support-nvidia-g.html
