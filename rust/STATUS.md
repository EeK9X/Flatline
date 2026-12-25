# Flatline (Rust preview): where it stands

Paused on 2026-12-25. Unfinished: nothing to download yet. The normal version on `main` is not touched by any of this.

## Works

- **core/**: settings, game rules, game detection, frame statistics, latency, real and generated FPS, overlay items, other overlays, presentation path, G-SYNC and HDR rules, ReShade import. No Windows calls, no `unsafe`, no packages. Its own tests pass. Compared with the C++ code (`compare/`, last run 2026-12-25): measuring gives the same answers to all 71,804 questions; settings, rules and detection differ in 2 of 172,836, the number of the Settings tab, because the Motion tab is left out. `compare.rs` still has to be told about that, so it fails for now.
- **app/**: the window, the whole Overlay tab and the whole Settings tab, shortcuts, tray icon, "Start with Windows", import of the normal version's settings, update row, uninstall. Runs under Wine.
- **native/**: the two parts that stay C++ in the first version, built from the sources in `src/` with names of their own: `FlatlineTrace.dll` (frame times, PresentMon) and `FlatlineRustPacer.dll` / `FlatlineRustPacer32.dll` (the in-game limiter). `guard.cpp` gives a game back its own frame rate and picture when the app is gone.
- `.github/workflows/rust.yml` builds everything and runs the tests on real Windows, on pushes to `rust` only. It publishes nothing. No run has passed yet: the first one found build errors, fixed since; look at the newest run first.

## Written, not used yet

- `app/src/trace.rs` (reads `FlatlineTrace.dll`), `probe.rs` (a game's DLLs and what other tools set for it), `gamestart.rs` (notices a game as it starts), `win.rs` (programs, windows, displays).

## Left, in this order

1. `game.rs`: which window is a game and what is known about it (`main.cpp` 1127-2135 and 4150-4216).
2. `engine.rs`: a thread with a window of its own that samples the game (every 500 ms, or 2 s without one), reads frames (every 100 ms while something shows them, else every second), holds the shortcuts and the caps, and draws the overlay. `shared.rs` is ready for it.
3. `pacer.rs` and `limiter.rs`: load the in-game limiter and follow it; status texts (`main.cpp` 6120-7620, `pacer_host.cpp`). The app holds the lock that `guard.cpp` waits for, on the engine's thread, for each game it touched.
4. The overlay's drawing (`main.cpp` 2135-4161).
5. NVIDIA driver caps and G-SYNC values, sensors, AMD and Intel reads, HDR display facts.
6. The Overview, Analyzer, G-SYNC and HDR tabs, reports, the rest of the tray menu.
7. Statuses in `PARITY.md`, UI tests, speed and size next to the normal version, `THREAT_MODEL.md`, then the preview on the branch `rust-builds`.

## Build and test

- The comparison does nothing unless `FLATLINE_OLD` and `FLATLINE_OLD_MEASURE` name the programs that `compare/build.sh <folder>` makes.
- `cargo build -p flatline` and `cargo test -p flatline` in `rust/` (MinGW and Wine).
- `cargo test -p flatline-core --target x86_64-unknown-linux-gnu`.
- The trace test needs real Windows: it runs in the workflow.
