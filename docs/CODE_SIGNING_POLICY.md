# Code signing policy

Flatline isn't code-signed yet. We're applying to SignPath Foundation, and this policy applies from the first signed release:

Free code signing provided by [SignPath.io](https://about.signpath.io/), certificate by [SignPath Foundation](https://signpath.org/).

## Who does what

- Committer, reviewer and approver: [EeK9X](https://github.com/EeK9X), who maintains Flatline.

EeK9X approves every signing request by hand.

## What gets signed

Only files built from this repository by its [GitHub Actions workflow](../.github/workflows/build.yml): `Flatline.exe`, `FlatlinePacer.dll` and `FlatlinePacer32.dll`. `PresentMon.exe` in the same zip is Intel's own release and isn't signed by us.

## Privacy

Flatline collects no data about you or your PC. It goes online only in these cases:

- **Update check:** once a day when it starts, and when you click **Check for updates** or **Install update**. It contacts GitHub, so GitHub sees your IP address. Turn the daily check off in Settings > About > **Check at startup**.
- **Find HDR mods:** when you click it, Flatline reads the RenoDX and Luma mod lists from GitHub.

Links such as **Send feedback** open in your browser. See [GitHub's privacy statement](https://docs.github.com/en/site-policy/privacy-policies/github-general-privacy-statement).

## Changes to your system

Some features change NVIDIA driver settings or Windows settings. Flatline saves the old values first, and uninstalling puts them back. The [README](../README.md) explains why it needs administrator rights and how to uninstall it.
