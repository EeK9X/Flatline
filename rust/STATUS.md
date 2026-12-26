# Flatline (Rust preview): where it stands

A second preview is ready: everything the Stable version 2.06 does on Windows, except for the rows marked "left out" in `PARITY.md`. The normal version on `main` is not touched by any of this. This branch is never merged into `main`, and no pull request is opened from it.

## What is here

- **core/**: settings, game rules, game detection, frame statistics, latency, real and generated FPS, overlay items, other overlays, presentation path, G-SYNC and HDR rules, ReShade import. No Windows calls, no `unsafe`, no packages. `compare/` asks it and the C++ code of 2.06 the same 244,633 questions; the answers are the same.
- **app/**: the engine beside the window (measuring, caps, shortcuts, power alert), the overlay's drawing, the six tabs, report, tray icon, Start with Windows, import, updates, uninstall.
- **appkit/**: the parts EeK's Rust apps share: window, controls, dialogs, settings file, updates. Its master is elsewhere: never change this copy.
- **native/**: what stays C++ for now: `FlatlineTrace.dll` (frame times, PresentMon) and `FlatlineRustPacer.dll` / `FlatlineRustPacer32.dll` (the part inside games). They are built from the sources of the normal version with a few names replaced; `guard.cpp` gives a game back its own frame rate and picture when the app is gone.
- `PARITY.md`: every behavior of the normal version and whether it is here. `THREAT_MODEL.md`: what is protected and what isn't.

## Not tried yet

A real PC with a real game: the NVIDIA, AMD and Intel driver code (tested with made-up drivers), the overlay and the limiter in a game someone plays, HDR.

## Build and test

- Rust 1.100.1 (`rust-toolchain.toml`), MinGW and Wine. In `rust/`: `cargo build -p flatline`, `cargo test -p flatline`. `app/tests/running.rs` uses the real window and needs a desktop (Xvfb).
- `cargo test -p flatline-core --target x86_64-unknown-linux-gnu`.
- The comparison does nothing unless `FLATLINE_OLD` and `FLATLINE_OLD_MEASURE` name the programs that `compare/build.sh <folder>` makes.
- `--features demo` with `FLATLINE_TEST_OPEN=<tab>` shows a tab with sample data. Never in a release.
- `.github/workflows/rust.yml` builds the C++ parts and runs all tests on real Windows, the frame trace and holding a test program at 60 fps included. It publishes nothing.

## Publish a new preview

1. Raise `version` in `Cargo.toml` (`2.6.0-rust.3`), write `package/notes.txt`, push and wait until the workflow passes.
2. Download its `native` files, then `sh package.sh <that folder> <PresentMon.exe from the normal version's zip>`. The result is in `out/`.
3. On the branch `rust-builds`: the new zip in place of the old one, `latest.json`, and the commit in `README.md`.
