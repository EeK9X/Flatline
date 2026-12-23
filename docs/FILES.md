# What Flatline writes, and where

Flatline 1.18 and later. "Portable" is the zip (the default download); "installed" is the setup program.

| What | Portable | Installed | Removed by Uninstall |
|---|---|---|---|
| Program files (`Flatline.exe`, `FlatlinePacer*.dll`, `PresentMon.exe`, licenses) | the unzipped folder | `C:\Program Files\Flatline` | yes |
| Settings and per-game profiles (`Flatline.ini`, `Apps\*.ini`) | `Profiles` in the folder | `%APPDATA%\Flatline\Profiles` | asks: keep my settings or delete everything |
| Settings copy (opt-in, chosen on first start or in Settings > General) | `%APPDATA%\Flatline Settings` or a folder you pick, updated on every save (settings and profiles only, never logs) | — | keep: stays (and is refreshed); delete everything: Flatline's files in it are deleted |
| Update download and settings backup (only while updating) | `Data\update`, `Data\settings.pre-update` | `%LOCALAPPDATA%\Flatline\…` | yes |
| Portable settings (`Flatline-portable.ini`: where the settings copy is) | the folder | — | yes |
| Session log, driver backup, Verify captures | `Data` in the folder | `%LOCALAPPDATA%\Flatline` | yes (the driver backup is kept with the profiles when the caps are kept) |
| Saved reports | `Reports` in the folder, or the folder picked in Settings | `Documents\Flatline`, or the folder picked | asks (only Flatline's own report files) |
| Start with Windows (opt-in) | Task Scheduler task "Flatline"; Flatline offers to move its folder to `C:\Program Files\Flatline Portable` first (1.94), and then removes its files from the old folder | the task | yes (a copy elsewhere leaves the task of the copy in Program Files alone) |
| Driver frame-rate caps | NVIDIA driver profile of each capped game (Max Frame Rate) | same | asks: remove (restores each game's original value) or keep |
| G-SYNC driver values (opt-in, G-SYNC tab) | `vrrFrameSplitBehavior`, `enableVrrFrameSmoothing`, `vrrDeflickerMaxUs`, `vrrMonAdj`, `minVrrCursorFPS` in the NVIDIA adapter's driver key (`HKLM\SYSTEM\CurrentControlSet\Control\Class\{4d36e968-e325-11ce-bfc1-08002be10318}\000N`); their old values in `Data\gsync-backup.ini` | same; backup in `%LOCALAPPDATA%\Flatline` | yes: always put back as they were before Flatline |
| AMD switches (opt-in, Experimental build) | FreeSync and Radeon Chill in the AMD driver, only while a checked app or a capped game runs; old values in `Data\amd-backup.ini` meanwhile | same; backup in `%LOCALAPPDATA%\Flatline` | yes: always put back as they were |
| Vulkan/OpenGL present method (opt-in, G-SYNC tab) | NVIDIA global profile, setting `OGL_CPL_PREFER_DXPRESENT`; its old state in `Data\present-method-backup.ini` | same; backup in `%LOCALAPPDATA%\Flatline` | yes: always put back as it was before Flatline |
| Shortcuts (opt-in) | — | Start menu, desktop | yes (setup) |
| Uninstall entry | — | Windows Apps list | yes (setup) |
| Older versions' data | — | `%LOCALAPPDATA%\SpikeBuster` (copied once on first start) | yes |

Nothing else is written: no registry keys (only the setup's own uninstall entry and the G-SYNC driver values you choose), no services, no drivers. Flatline's own limiter (Method: Flatline) runs inside the game while Flatline runs and leaves no files.

Deleting the portable folder by hand removes everything in it (the opt-in settings copy stays, by design). The Start with Windows task, driver caps and G-SYNC driver values live outside the folder, so use Settings > General > Uninstall Flatline when any of them is on (or G-SYNC tab > Restore NVIDIA defaults first).
