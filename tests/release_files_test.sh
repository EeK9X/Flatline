#!/usr/bin/env bash
# Tests tools/release-files.sh: the zips and update files a release is published from. No network.
set -uo pipefail
src=$(cd "$(dirname "$0")/.." && pwd)
t=$(mktemp -d); trap 'rm -rf "$t"' EXIT
fails=0
check() { if eval "$2"; then echo "ok: $1"; else echo "FAIL: $1"; fails=$((fails+1)); fi; }

export CHANGES=$t/CHANGES.md
mkdir -p "$t/s" "$t/x"; echo stable > "$t/s/Flatline.exe"; echo experimental > "$t/x/Flatline.exe"
printf '# Changes\n\n## 1.93\n### Stable\nnone\n\n### Experimental\n- Try "this" \\ that\n\n## 1.92\n### Stable\n- One\n- Two\n### Experimental\n- Three\n\n## 1.91\n### Stable\n- Old\n\n## 1.90\n### Stable\nNone.\n### Experimental\n- New\n' > "$CHANGES"
echo linux > "$t/linux.tar.gz"
files() { rm -rf "$t/o"; bash "$src/tools/release-files.sh" "$1" "$t/s" "$t/x" "$t/o" "$t/linux.tar.gz" > "$t/out" 2>&1; }
files 1.92.7; rc=$?
check "release files: both zips, each with its own notes" '[ $rc = 0 ] && [ "$(jq -r .notes "$t/o/latest.json")" = "$(printf -- "- One\n- Two")" ] && [ "$(jq -r .notes "$t/o/latest-experimental.json")" = "- Three" ] && [ "$(jq -r .channel "$t/o/latest-experimental.json")" = experimental ]'
check "release files: Flatline.exe at the root of the zip" '[ "$(unzip -p "$t/o/Flatline-1.92.7-experimental-portable.zip" Flatline.exe)" = experimental ]'
check "release files: the Linux preview, with the checksum its file has" '[ "$(jq -r .zip "$t/o/latest-linux.json")" = Flatline-1.92.7-linux-preview.tar.gz ] && [ "$(sha256sum < "$t/o/Flatline-1.92.7-linux-preview.tar.gz" | cut -d" " -f1)" = "$(jq -r .sha256 "$t/o/latest-linux.json")" ]'
files 1.93.8; rc=$?
check "release files: no Linux preview without Stable" '! ls "$t/o" | grep -q linux'
check "release files: none under Stable gives only the Experimental zip" '[ $rc = 0 ] && [ ! -f "$t/o/latest.json" ] && [ "$(jq -r .notes "$t/o/latest-experimental.json")" = "- Try \"this\" \\ that" ]'
files 1.91.6; rc=$?
check "release files: a version with a part missing is refused" '[ $rc != 0 ]'
files 1.95.6; rc=$?
check "release files: a version with no notes is refused" '[ $rc != 0 ]'

files 1.90.6; rc=$?
check "release files: a misspelled none is refused" '[ $rc != 0 ]'
exit $fails
