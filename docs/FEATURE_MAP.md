# Feature map and test coverage

Each feature, what checks it automatically, and what only a real gaming PC can check.
Unit tests: `tests/*.cpp` (Linux and Windows). UI tests: `tests/ui/flatline_ui_test.cpp` (Windows CI, and under Wine with `tools/wine-ui.sh`).
What must always work, one test per line: `docs/golden-paths.md`.
Self-tests: `Flatline.exe --osd-preview`, `--motion-selftest`, `--latency-selftest` (Windows CI).

| Feature | Checked automatically | Only on a real PC |
|---|---|---|
| Frame analysis (FPS, lows, spikes, flatness, LFC, flicker risk) | Unit: frame_analysis_tests (incl. golden numbers vs. a NumPy-style reference), property_tests | Values in a real game match PresentMon or RTSS |
| Frame limiter (Flatline pacer, driver cap, game's limiter) | Unit: pacer_tests, limiter_tests (Reflex cap formula, per-game rules) | Flat frame times in games; driver cap on NVIDIA |
| Low latency pacing and GPU lag cut | Unit: low_latency_tests; self-test: --latency-selftest (DirectX 11/12) | Feel and measured lag with LDAT or a camera |
| Latency readings and Phosphor off/on comparison | Unit: latency_tests | Phosphor in a game (status block read live) |
| Find conflicts (overlays, conflicts, Phosphor's cost) | Unit: overlay_tests | Each tool really running beside a game |
| Lower the cap in heavy scenes (Experimental, off by default, 1.90) | Unit: load_cap_tests (steps, simulated play sessions against a fixed cap, profile round trip); self-test: --latency-selftest (goes down, comes back, off at once, cost per frame; DirectX 9 to 12 on CI, OpenGL without sync objects keeps the normal cap; Vulkan and OpenGL with `tools/wine-loadcap.sh`); UI: only in the Experimental build, off | How the steps feel in real games and on VRR displays |
| Hide tearing (Experimental, off by default, 2.24) | Unit: tear_hide_tests (display clock, G-SYNC and FreeSync left alone, shares of the refresh rate, a simulated game, GPU and display at 30 to 130% load, the tear line), present_mode_tests (Vulkan: which swap chains and presents change, how often a game is asked for a new one); self-test: --latency-selftest (made-up 50 Hz display: rate and moment of each frame, half rate, a display that follows the game, off, DirectX 9 in fullscreen; DirectX 9 to 12 on CI, Vulkan, OpenGL and 32-bit games with `tools/wine-loadcap.sh <apis> <folder> tearhide [32]`); UI: only in the Experimental build, off, the Tear line slider | Tearing, lag and evenness on a real display with a fixed refresh rate |
| Overlay (OSD) | Unit: osd_tests; self-test: --osd-preview pictures | Drawn over a real game at 4K |
| Real and generated FPS on the overlay (off by default, 2.02), in the Analyzer, report and CSV (2.03) | Unit: frame_gen_tests; frame_gen_etw_test (a stand-in game with DLSS, FSR, Fluid Motion Frames and Lossless Scaling events, through a real trace session) | A real game with each kind of frame generation, against its own counter |
| Game detection (built-in list, allow/block lists, anti-cheat) | Unit: game_filter_tests | Store games (Xbox app, Game Pass) |
| G-SYNC tab, Flicker fix, present method | Unit: gsync_tests | NVIDIA driver profile writes (no NVIDIA GPU on CI) |
| AMD and Intel cards: FreeSync or VRR tab, report, AMD switches (Experimental, 1.93) | Unit: other_gpu_tests; UI: `--other-gpu` run against a stand-in driver | Everything the real AMD and Intel drivers do |
| HDR tab, Windows HDR switch, HDR fixes, SDR to HDR, ReShade presets | Unit: hdr_tests, hdr_fix_tests, sdr_hdr_tests, reshade_preset_tests, windows_hdr_tests; UI: SDR to HDR in small games, the switch on a test display | Picture on an HDR display; the switch on a real one |
| Motion clarity (Experimental, off by default, 1.60) | Unit: refresh_sim_tests (display-timing simulation of the pacing logic: late frames, 120/144/165/240 Hz, jitter, even light per row, no frame rate lost), motion_tests; self-test: --motion-selftest (real presenter on WARP, Direct3D 11 and 12; **fails the build**); UI: the switch is off by default and only in the Experimental build | A real graphics card and display: frame sharing on NVIDIA/AMD/Intel drivers, timing under GPU load, G-SYNC displays, other overlays and limiters |
| Dialogs (themed, details links, text fit) | UI tests drive them; --osd-preview dialog-check.txt fails on cut-off text (100-525%) | Look at 4K / 300% with each text size |
| Window, tabs, text size, resize | UI tests (every tab fits, no embossed text), resize-check.txt | Dragging and multi-monitor DPI changes |
| Updates and channels | Unit: update_tests; UI test switches channel | A real download from the builds branch |
| Experimental features and their undo | Unit: experimental_tests, overlay_block_tests; UI tests (Experimental build) | Blocking real overlay files, service changes |
| NVIDIA pacing (per game, 2.11; a check box since 1.57) | Unit: driver_pacing_tests (when it applies, interval, Flicker Guard ramp, status text), moved_settings_tests; UI: hidden without an NVIDIA card | The driver's sleep in a real NVIDIA DirectX 11/12 game; latency against Low latency (Record before/after) |
| Uninstall (keep / delete everything) | UI tests run both | Registry and driver changes put back on a real PC |

Real-user flows the cloud can't run: launching, closing and switching between real games,
alt-tabbing out of exclusive fullscreen, Game Pass games, and anything that needs an NVIDIA GPU
or a VRR/OLED display. Those stay on EeK's checklist for each release.
