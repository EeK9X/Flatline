# Review instructions

Important here means a change that could leave a system change behind: an NVIDIA driver setting, HDR or display change, blocked overlay file, stopped service or startup task that is made without saving the old value first, or that Turn off and Uninstall don't put back. Also Important: anything that adds work to every game frame (the frame limiter and overlay run inside games) without measuring it, and a crash or hang inside a game. Data loss, a broken update or uninstall, a crash, and personal data or secrets in code or builds are always Important.

- A claim about behavior needs a file and line as evidence, not a guess from names.
- If a bug is part of a pattern, say so and list every place.
- An existing test that was changed or deleted needs a reason in the PR description; flag it if there is none or the test got weaker.
- Check the `CLAUDE.md` rules a test can't: risky features (driver, display or system changes, hooks, flicker, per-frame work) sit behind their own off-by-default Experimental setting; a new reason for administrator rights is explained in About and the README; nothing is written outside the app folder unless the user opted in; no new dependency, network use, background process, telemetry or start with Windows unless asked; updates are never downloaded or installed without the user; pure logic goes in `src/core` with unit tests, Windows-only code in `src/app`; text sizes and fonts follow the text rule.
- Skip what the tests and `tools/lint.sh` already check (US English, no MessageBox or TaskDialog, no forced ClearType, no personal paths or e-mail, no new skip markers), the admin manifest CI check, generated files, build output and `third_party/`.
- Style and naming are Nits. Report at most five.
