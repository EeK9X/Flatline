---
name: verify
description: Use before each commit in Flatline, and when asked to check that Flatline still works. Runs the quick check, then walks the golden paths in the real app under Wine when a Windows build of the commit exists.
---

# Verify Flatline

Proves the golden paths in `docs/golden-paths.md` still hold. It adds to the tests and never replaces them.

1. Quick check (always, about a minute):
   `set -o pipefail; bash tools/lint.sh && cmake --build build --parallel && ctest --test-dir build --output-on-failure 2>&1 | tail -5`
   (configure once with `cmake -S . -B build -DCMAKE_BUILD_TYPE=Release`).
2. Walk in the real app (when the change touches `src/app`, `tests/ui` or anything a user sees):
   `set -o pipefail; tools/wine-ui.sh 2>&1 | tail -8`. It takes CI's Windows build of this commit, builds the UI test from this
   checkout and drives the app under Wine: first start, every tab, both themes, text sizes, About, update
   channel, Check at startup, restart, uninstall. Exit code 0 means every check passed except the known Wine
   differences it lists as `wine-only`.
   - "No Windows build of this commit yet": push, then start Actions > Build and test > Run workflow on the
     branch, or mark the pull request ready; run it again when that build is done. Until then say the walk was
     skipped and why. `--main` walks the newest main build (useful before a change, to compare).
   - The pictures are in `build-wine/ui/`. For a visible change, look at the ones it touches.
   - Before a release, or after a change to the window or its controls, add a random-click run:
     `tools/wine-ui.sh -- --random <seed> 60` (any new seed). A failure prints its seed and last steps; once
     fixed, add the seed to the Random-click run step in `.github/workflows/build.yml`.
     Windows CI decides: under Wine, seed 3 spins forever inside Wine's own dialog keyboard code
     (`IsDialogMessageW` > `DIALOG_IsAccelerator`, seen with `winedbg`), and the same seed passes on Windows.
3. Report: which steps ran, the pass and fail counts, and anything skipped.
4. Ask: does this change need a new line in `docs/golden-paths.md`? A feature or bug fix does; add it with the
   test that proves it.

Wine notes: a new container needs `apt-get install -y wine64 xvfb g++-mingw-w64-x86-64-posix imagemagick`
(the cloud environment's setup script may already have them). Wine can't run the motion clarity or latency
self-tests, NVIDIA driver settings or real games; CI and EeK's PC cover those.
