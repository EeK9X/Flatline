# Flatline (Rust preview): where it stands

Paused on 2026-12-25. Unfinished: nothing to download yet. The normal version on `main` is not touched by any of this. Close to a first preview: one tab, a review and the checks before publishing are left.

## Works

- **core/**: settings, game rules, game detection, frame statistics, latency, real and generated FPS, overlay items, other overlays, presentation path, G-SYNC and HDR rules, ReShade import. No Windows calls, no `unsafe`, no packages. Compared with the C++ code (`compare/`): measuring gives the same answers to all 71,804 questions; settings, rules and detection differ in 2 of 172,836, the number of the Settings tab, because the Motion tab is left out. `compare.rs` still has to be told about that, so it fails for now.
- **app/**: the engine beside the window (measuring, caps, shortcuts, power alert), the in-game overlay's drawing, the Overview, Overlay, Analyzer, G-SYNC and Settings tabs, the report, tray icon, "Start with Windows", import of the normal version's settings, update row, uninstall that puts every driver change back.
- **native/**: the parts that stay C++ in the first version: `FlatlineTrace.dll` (frame times, PresentMon) and `FlatlineRustPacer.dll` / `FlatlineRustPacer32.dll` (the in-game limiter). `guard.cpp` gives a game back its own frame rate and picture when the app is gone.
- `.github/workflows/rust.yml` passes on real Windows (commit e688ad9): all tests, the frame trace and holding a test program at 60 fps included, and the app starts. It publishes nothing.
- `sh build.sh` makes the exe to publish and checks it (Rust 1.100.1, see `rust-toolchain.toml`).

## Written, not reviewed

- `gsync_tab.rs`: compiles and shows, seen only at the top with sample data.
- `hdr_mods.rs`: finds HDR mods for the game, tests pass; nothing uses it yet.

## Left, in this order

1. `hdr_tab.rs` is an empty page: display and game facts, HDR fixes, SDR to HDR, ReShade import, mods (`main.cpp` 11719-12420). `Ask::HdrCompare`, `limiter.rs` and `hdr_display.rs` are ready for it. The limiter's question (`accept_limiter`) comes before any of it loads into a game.
2. Review the G-SYNC tab, "Apps that flicker" and the present method included, and the overlay's pictures with real Segoe UI (`cargo test -p flatline pictures -- --ignored`).
3. The anti-cheat message on the overlay should follow the Warnings item.
4. Statuses in `PARITY.md` (all still `todo`), the comparison's known difference, UI tests of the running app, speed and size next to the normal version, `THREAT_MODEL.md`.
5. The package: exe, the three DLLs (the workflow's `native` files), `PresentMon.exe`, `LICENSE.txt`, `README.txt`, `THIRD-PARTY.txt`; then the preview on the branch `rust-builds`.

Never tried on a real PC: NVIDIA, AMD and Intel driver code (tested with made-up drivers), a real game, HDR.

## Build and test

- The comparison does nothing unless `FLATLINE_OLD` and `FLATLINE_OLD_MEASURE` name the programs that `compare/build.sh <folder>` makes.
- `cargo build -p flatline` and `cargo test -p flatline` in `rust/` (MinGW and Wine).
- `cargo test -p flatline-core --target x86_64-unknown-linux-gnu`.
- `--features demo` with `FLATLINE_TEST_OPEN=<tab>` shows a tab with sample data.
- The trace test needs real Windows: it runs in the workflow.
