# Threat model of the Rust preview

What this version protects, from whom, and what it doesn't try to. Update this page with any change to updates, administrator rights, file actions or what loads into a game.

## What it protects

- **Your files.** Uninstall and updates touch only files the app wrote or shipped. A file with one of its names but someone else's text stays, and nothing is deleted through a link. A `Data` folder that belongs to another program is refused.
- **Your settings.** A settings file is replaced only when the new one is complete, and a damaged one is set aside instead of overwritten.
- **The normal Flatline.** Own folder, settings, startup task, window and shared memory names. Its settings are only read, when you press Import. While it runs, it alone caps games.
- **Windows and the graphics driver.** The old value is saved before a change. Turning a feature off, or Uninstall, puts it back; what can't be put back is named.
- **Administrator rights.** Another program must not get them through this one. Links open through the desktop's own Explorer, without them.
- **Your game accounts.** Nothing loads into a game before you agreed to it once, and not into one with known anti-cheat unless you allow it for that game.

## Where input comes in

| Input | What happens with it |
|---|---|
| Updates from GitHub (branch `rust-builds`) | HTTPS only, installed when you ask. The SHA-256 must match the published one, and the exe inside must have the promised version. A failed update puts the old files back |
| A zip you pick | The same checks without the SHA-256. It asks first |
| Settings, game rules, imported or restored ones | Values out of range are corrected, sizes are limited. A report folder on another computer is left out |
| RenoDX and Luma lists | Read when you press the button, for names and links only. Links open only on known sites |
| ReShade presets | Read as text, 1 MB at most. Nothing in them is run |
| Window names, frame events, memory shared with the part in the game | Numbers and text with limits. The Rust code can't read past the end of what it was given |
| DLLs | Windows' own from System32, also when a file with the same name is next to the exe (`late.py`). Flatline's three from its own folder, by full path |
| Test switches (environment variables) | They choose a tab, name a file to log links to, or point the update check at this same PC. The program that starts Flatline has to set them |

## What it trusts

Windows, the graphics driver, this repository, and anyone who is already an administrator on the PC. The parts that are still C++ (the three DLLs and PresentMon) are trusted like in the normal version.

## What it does not defend against

- **Someone who is already an administrator on the PC.**
- **A program that replaces the files in a folder any program can write to.** Windows asks before each start. Start with Windows doesn't, so turning it on there warns first and names the safer place.
- **A takeover of the GitHub account.** The update and its checksum come from the same place, and the app isn't code-signed.
- **Bans.** Known anti-cheat is looked for, but one can be missed. The limiter in games is for single-player only.
- **A game or another tool in the game that attacks Flatline's part there.** They share the same process.
