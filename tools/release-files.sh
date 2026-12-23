#!/usr/bin/env bash
# Makes the files a release is published from (tools/publish.sh): the zips, latest.json and latest-experimental.json, with
# the notes of this version from docs/CHANGES.md. A section that says "none" gets no zip: "none" under Stable is an
# Experimental-only version, "none" under Experimental means there are no experimental features.
# The Linux preview goes out with Stable, so an Experimental-only version has none. Its window reads latest-linux.json.
# Usage: tools/release-files.sh <version> <Stable files folder> <Experimental files folder> <output folder> [<Linux tar.gz>]
#        tools/release-files.sh --check    fails when the version in CMakeLists.txt has no notes (tools/lint.sh)
set -euo pipefail
cd "$(dirname "$0")/.."
changes=${CHANGES:-docs/CHANGES.md}
notes() {   # <major.minor> <Stable|Experimental>
  awk -v v="## $1" -v s="### $2" '/^## /{on=($0==v); part=0; next} /^### /{part=($0==s); next} on && part && NF' "$changes"
}
check() {
  local stable experimental
  stable=$(notes "$1" Stable) experimental=$(notes "$1" Experimental)
  [ -n "$stable" ] && [ -n "$experimental" ] || { echo "$changes: version $1 needs a \"### Stable\" and an \"### Experimental\" part, with notes or \"none\""; return 1; }
  if grep -vE '^(- .*|none)$' <<<"$stable"$'\n'"$experimental"; then echo "$changes: each line for version $1 is a \"- \" bullet or exactly \"none\""; return 1; fi
  [ "$stable" != none ] || [ "$experimental" != none ] || { echo "$changes: version $1 has \"none\" for both"; return 1; }
}
if [ "$1" = --check ]; then check "$(sed -n 's/^project(Flatline VERSION \([0-9]*\.[0-9]*\) .*/\1/p' CMakeLists.txt)"; exit; fi

version=$1 line=${1%.*} out=$4
check "$line"
mkdir -p "$out"; out=$(cd "$out" && pwd)
describe() {   # <file> <channel or nothing> <notes>
  jq -n --arg version "$version" --arg zip "$1" --arg sha256 "$(sha256sum "$out/$1" | cut -d' ' -f1)" --arg channel "$2" --arg notes "$3" \
    '{version: $version, zip: $zip, sha256: $sha256} + (if $channel == "" then {} else {channel: $channel} end) + {notes: $notes}'
}
make() {   # <Stable|Experimental> <folder> <suffix>
  local text zip="Flatline-$version$3-portable.zip"
  text=$(notes "$line" "$1")
  if [ "$text" = none ]; then return; fi
  [ -f "$2/Flatline.exe" ] || { echo "No Flatline.exe in $2"; exit 1; }
  (cd "$2" && zip -qX "$out/$zip" ./*)
  describe "$zip" "${3#-}" "$text" > "$out/latest$3.json"
}
make Stable "$2" ""
make Experimental "$3" -experimental
if [ -n "${5:-}" ] && [ -f "$out/latest.json" ]; then
  linux="Flatline-$version-linux-preview.tar.gz"
  cp "$5" "$out/$linux"
  describe "$linux" "" "$(notes "$line" Stable)" > "$out/latest-linux.json"
fi
