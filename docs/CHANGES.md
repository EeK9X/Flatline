# Changes

The notes of each version, for the update dialog and the GitHub release. Merging a new version into main publishes it with
its section here (`tools/release-files.sh`), and `tools/lint.sh` fails when the version in `CMakeLists.txt` has none.
Say what changed for people using Flatline, one short line each. "none" under Stable makes an Experimental-only version;
"none" under Experimental means there are no experimental features.

## 1.91
### Stable
- "Let the NVIDIA driver pace Low latency" moved from Settings > Limiter to the Overview, right under Pacing. It shows up when Low latency is selected and the running game supports it: 64-bit DirectX 11 or 12, no Reflex of its own, NVIDIA card. Your saved setting is kept
- Fixed: uninstall left two license files behind. About now credits every project Flatline learned from

### Experimental
- "Let the NVIDIA driver pace Low latency" moved from Settings > Limiter to the Overview, right under Pacing. It shows up when Low latency is selected and the running game supports it: 64-bit DirectX 11 or 12, no Reflex of its own, NVIDIA card. Your saved setting is kept
- Still being tested, off by default: Lower the cap in heavy scenes (Overview, under Pacing); keep overlays out of games, stop RGB and sensor apps, before and after (Settings > Experimental)
- Motion clarity (Motion tab) still only measures: nothing is darkened or strobed. The report (Ctrl+Alt+D) says whether strobing would be safe on your display
- Includes everything in Stable 1.91
