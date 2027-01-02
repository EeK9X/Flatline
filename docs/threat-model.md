# Threat model

What Flatline protects, from whom, and what it doesn't try to. Update this page with any change to updates, administrator rights, file actions or what loads into a game.

## What it protects

- **Your files.** Flatline can share a folder with other files and keep its settings copy in a folder you picked. It copies and deletes only the files listed in `src/core/own_files.h`, and doesn't delete or move files through a link.
- **Windows and the graphics driver.** Before Flatline changes a driver or system setting, it saves the old value. Turning the feature off, or Uninstall, puts it back. The Windows HDR switch is the exception: it does what Windows' own switch does, and stays the way you leave it. HDR that Flatline turned on for a game goes off when the game or Flatline closes, or at Flatline's next start after a crash.
- **Administrator rights.** Flatline runs as administrator, so another program must not be able to use it to get those rights.
- **Your game accounts.** Nothing loads into a game with known anti-cheat unless you allow it for that game.

## Where input comes in

| Input | What Flatline does with it |
|---|---|
| Updates from GitHub | HTTPS only. Installed when you ask, and only if the SHA-256 matches the published one. Only plain files at the top of the zip are used. A failed update puts the old version back |
| Settings, game profiles, a restored copy | Values out of range are corrected. A folder on another computer is left out of restored settings |
| RenoDX and Luma game lists from GitHub | Read when you press the button, for names and links only. Nothing is downloaded or run |
| ReShade presets you import | Read as text. Nothing in them is run |
| Windows and game data (window names, frame events, shared memory) | Treated as numbers and text, with length limits |
| CPU temperature from a monitoring tool (shared memory, or Libre Hardware Monitor's page on this PC) | Read only, size-limited. Uses only 1 to 125 °C. Nothing leaves the PC |
| Files in Flatline's own folder | Windows' DLLs are loaded from System32, never from here |
| Guide, Source code and other links | Fixed addresses on GitHub and Ko-fi, opened in the browser without administrator rights |
| Test switches (environment variables) | A file or folder they name must be inside Flatline's own folder |

## What it trusts

Windows, the graphics driver, this repository and its releases on GitHub, and anyone who is already an administrator on the PC.

## What it does not defend against

- **Someone who is already an administrator on the PC.** They can change anything, Flatline included.
- **A program that replaces Flatline.exe in a folder any program can write to.** Windows still asks before each start. Start with Windows doesn't ask, so Flatline offers to move to Program Files first.
- **A takeover of the GitHub account.** The update and its checksum come from the same place, and Flatline isn't code-signed yet.
- **Bans.** Flatline looks for known anti-cheat, but can miss one. The limiter in games is for single-player only.
- **A game or another tool in the game that attacks Flatline's part there.** They share the same process.
