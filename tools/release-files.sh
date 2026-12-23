#!/usr/bin/env bash
# Makes the files a release is published from (tools/publish.sh): the zips, latest.json and latest-experimental.json, with
# the notes of this version from docs/CHANGES.md. A section that says "none" gets no zip: "none" under Stable is an
# Experimental-only version, "none" under Experimental means there are no experimental features.
# Usage: tools/release-files.sh <version> <Stable files folder> <Experimental files folder> <output folder>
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
make() {   # <Stable|Experimental> <folder> <suffix>
  local text zip="Flatline-$version$3-portable.zip"
  text=$(notes "$line" "$1")
  if [ "$text" = none ]; then return; fi
  [ -f "$2/Flatline.exe" ] || { echo "No Flatline.exe in $2"; exit 1; }
  (cd "$2" && zip -qX "$out/$zip" ./*)
  jq -n --arg version "$version" --arg zip "$zip" --arg sha256 "$(sha256sum "$out/$zip" | cut -d' ' -f1)" --arg channel "${3#-}" --arg notes "$text" \
    '{version: $version, zip: $zip, sha256: $sha256} + (if $channel == "" then {} else {channel: $channel} end) + {notes: $notes}' > "$out/latest$3.json"
}
make Stable "$2" ""
make Experimental "$3" -experimental
