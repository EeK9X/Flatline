# Project instructions

Short form of EeK's app rules. Full rules: the `app-standards` skill (master: EeK9X/dev-rules APP_RULES.md). Load the skill only when a task touches what it covers (new app, updater, uninstall, settings copy, channels, About, CI). Project notes below the end marker win over these rules; EeK's request in the session wins over both.

<!-- eek-app-rules:start -->
## Always
- Lean: no new dependency, network use, background process, telemetry or "Start with Windows" unless asked; say why when adding one.
- Dark theme by default (Light, Dark, Match Windows); themed dialogs only, never MessageBox/TaskDialog.
- Text at 100%: body 14 px Regular, Semibold >= 14 px, captions 12 px Regular only, headings 16-20 px Semibold, max 3 sizes per screen, Segoe UI Variable Text else Segoe UI.
- Must fit at 4K / 300% at every text size (slider, 5 stops: 70/85/100/125/150%, 100% default in the middle, a dot on the track at each stop); window opens at its default size; content scales with width.
- README screenshots: one per main tab or feature, made-up sample data from a screenshot build (never in a release), real Segoe UI Variable under Wine (dev-rules `snippets/screenshots/setup-segoe-wine.sh`), never EeK's PC; re-capture after visible changes. Capture spec: APP_RULES.
- Admin rights: if the app asks for them, About and the README say exactly why, what it does not do, and what works without them.
- Portable: everything in `<app folder>\Data`; nothing outside the folder unless the user opts in. Clean uninstall reverts every change.
- Updates: "Check for updates" button plus a "Check at startup" switch (on by default): at most once a day, silent when offline, never downloads or installs, no service; a newer version shows as a line and a dot on About. README and About say it contacts GitHub once a day and how to turn it off. Reads `latest.json` in the app's builds location (private apps: a public `<App>-builds` repo, no token; public apps: the `builds` branch). Version in one place, in the title bar, About and every file name (`<App>-1.2.0-portable.zip`).
- Experimental channel for risky features (system/driver/display changes, hooks, flicker, untestable on CI, per-frame work, EeK unsure): own off-by-default setting, fully reversible, to Stable only with EeK's go. No experimental features: the channel gives Stable ("No experimental features right now"). Otherwise every release has an Experimental build whose notes list them and where to turn each on.
- US English everywhere. No personal data, usernames, machine names, absolute paths or secrets in code, docs, commits or builds.
- Update tokens (private repos only): remove them from code, history and builds before going public, never mention them anywhere, and remind EeK to delete them on GitHub once unused.
- README has the "First run on Windows" section (not code-signed yet: SmartScreen "More info, then Run anyway"; Smart App Control blocks it, no exception), wording in APP_RULES.md.
- Tests: new features and settings get tests; bug fixes get a test that fails without the fix. Never skip or weaken a test. `docs/golden-paths.md` lists what "works" means, one test per line; add a line with each feature or fix.
- Private repos: no GitHub Actions; Claude runs all tests (Wine for Windows UI) and builds in its session. Public repos: full CI on GitHub (free). If a private app can't be tested or built in Claude's session, stop, tell EeK exactly why in plain words, and offer options before using GitHub.

## Budget (tokens and Actions minutes)
- Run every test that works in the session before pushing; pipe output through `tail`. PRs stay drafts until done, then marked ready once.
- Batch Stable releases (one merge and builds publish per app per day); urgent fixes (crashes, broken features, security) and Experimental builds may ship anytime.
- Threads on different apps may run at the same time; threads on the same app run one at a time unless EeK asks otherwise.
- Specialists are skills (research-first, design-pass, speed-pass, bug-hunt, simplify-pass). At most one helper agent at a time; code search uses Explore on Haiku.
- Model and effort: EeK's choice wins; otherwise pick both per thread or helper from Anthropic's current docs (checked daily, summary in project memory), never a fixed table.
- Every helper agent brief restates: no personal data or secrets; no outside tools; read and report only; nothing destructive.
- Quick check after each batch of edits, full gate once before ready (commands in the project notes below).

## Working style
- When a task matches one of EeK's skills, name it and say when and how to use it. Claude picks skills and runs release-time checks itself; periodic passes come from the monthly reminder, and run only when EeK picks them.
- Every proposed fix also says briefly: the ideal fix with unlimited time, what could be deleted instead, and why this one.
- Research first, scaled to the change; cite sources. Restate goal, the problem behind it, open questions, steps and "done" before bigger tasks. New app or big feature: interview EeK, clickable mockup (`prototype` skill), then build in testable pieces. A new app's project notes get the lines APP_RULES "Notes by kind of app" gives for its kind.
- Keep going on reversible work; ask when a choice changes EeK's goal, is irreversible, or after 3 failed tries. If something needed is missing (repo, secret, tool, connector), say exactly what and stop; never substitute, mock or guess. Corrected twice on the same point: restart from a clean brief (fresh thread or `/clear`), not a third correction.
- Done = a test or check proves it; the PR shows the evidence (checks run and results, before/after screenshots for visible changes) and what wasn't verified. Subtract before adding; search for an existing helper first. After a change of direction, delete the abandoned code; no fallbacks for anything that never shipped.
- Corrections become tests or lint, not prose. Never weaken a check in the PR it judges.
- Before ready: `/code-review` (follows `REVIEW.md`) and `/simplify`, one round each. Handoff notes go in the PR description; a non-obvious "don't change X because Y" goes in the project notes.

## Git and safety
- Work on a branch with a PR. Apps with a builds location: once checks pass (all green; private or no CI: build and test the up-to-date branch in the session, report in the PR), merge and publish without asking, unless EeK said hold or it deletes user data.
- Websites and live databases: open the PR and wait for EeK's go. Docs-only changes may go straight to main.
- Nothing destructive without EeK's approval of that exact action. EeK does repo settings, tokens, force-pushes and deleting unmerged branches by hand; give the steps.
- EeK is not a developer: deliver finished results and exact next steps for Windows and the Claude desktop app. Scripts ship zipped with a double-click `.cmd` that keeps its window open.
<!-- eek-app-rules:end -->

# Flatline notes

- Version: bump MAJOR.MINOR in `project(... VERSION x.y)` in `CMakeLists.txt`; CI adds BUILD and names `Flatline-<version>-portable.zip`.
- Pure logic in `src/core` with unit tests in `tests/` (Linux, run them locally); Windows-only code in `src/app`. Keep the admin manifest and its CI check.
- CI: drafts run Linux unit tests only; the Windows build runs on ready PRs, main, or "Build and test" by hand (workflow_dispatch) when a mid-way Windows build is needed.
- Branch rule (2026-12-17): `main` requires the `gate` check, so every change, docs included, goes through a pull request; Claude merges a docs-only one once `gate` passes. Never make `gate` conditional or require any other job.
- Quick check (after each batch of edits): `bash tools/lint.sh && cmake --build build --parallel && ctest --test-dir build --output-on-failure` (configure once with `cmake -S . -B build -DCMAKE_BUILD_TYPE=Release`). Full gate: the Windows build and tests on CI, started by marking the PR ready.
