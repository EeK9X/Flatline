# Remove Flatline and Phosphor

`Remove-Flatline-and-Phosphor.cmd` removes both apps from a PC and first saves their settings to a folder you choose. One file, double-click to run (Windows PowerShell 5.1 or newer, built into Windows 10 and 11).

## What it does

1. Looks for Flatline and Phosphor: running copies, the Windows Apps list, Downloads, Desktop, Documents, Program Files and the top folders of every fixed drive.
2. Shows what it found and asks to continue.
3. Asks where to save the settings. It makes a new folder there, "Flatline and Phosphor settings <date and time>", and refuses a folder that would be removed.
4. Closes the apps. If Flatline set driver frame-rate limits, it asks whether to remove them (Flatline opens once and you click "Remove all Flatline caps") or keep them.
5. Saves the settings, checks the copy is complete, and writes "HOW TO BRING YOUR SETTINGS BACK.txt".
6. Removes the apps. If it cannot save the settings, it removes nothing.

## What it removes

| App | Removed |
|---|---|
| Flatline | The installed copy (through its own uninstaller) or the portable folder's Flatline files, `%APPDATA%\Flatline`, `%LOCALAPPDATA%\Flatline`, `%LOCALAPPDATA%\SpikeBuster`, the "Flatline" Start with Windows task, a leftover Apps list entry. |
| Phosphor | The program files, `Data` and `Profiles` next to a portable copy, `%LOCALAPPDATA%\Phosphor`, `%APPDATA%\Phosphor` (including Phosphor's own backup copy there), its Vulkan loader and layer values, its Start with Windows value and its Apps list entry. Other apps' values are never touched. |

Only known Flatline and Phosphor files are deleted. A folder is removed only when it is empty afterward, so a file you put in there stays. Files a running game still holds are deleted at the next restart.

## Left alone on purpose

Flatline reports in `Documents\Flatline`, Phosphor's backup in `Documents\Phosphor Backup`, a profiles folder you picked in Phosphor, and the NVIDIA driver limits if you chose to keep them.

## Test

`test-removal.ps1` runs on Windows in CI (`Test the removal tool` step): fake copies, a dry run, a refused backup folder, the real run, then the real Flatline installer installed and removed. Options for testing: `-Auto -BackupFolder FOLDER -Caps Keep -SearchRoot FOLDER -NoDefaultSearch -DryRun`.
