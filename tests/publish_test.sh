#!/usr/bin/env bash
# Tests tools/publish.sh against a local repository and a stand-in for gh. No network.
set -uo pipefail
src=$(cd "$(dirname "$0")/.." && pwd)
t=$(mktemp -d); trap 'rm -rf "$t"' EXIT
fails=0
check() { if eval "$2"; then echo "ok: $1"; else echo "FAIL: $1"; fails=$((fails+1)); fi; }
g() { git -c user.name=t -c user.email=t@example.com "$@"; }
export GIT_CONFIG_COUNT=1 GIT_CONFIG_KEY_0=push.negotiate GIT_CONFIG_VALUE_0=false
export GITHUB_REPOSITORY=o/r GH_LOG=$t/gh.log RELEASES=$t/releases ORIGIN=$t/origin PATH="$t/bin:$PATH"

# gh: releases are folders under $RELEASES. FAIL_CREATE=1: creating fails; =race: someone else publishes it just before.
mkdir -p "$t/bin"
cat > "$t/bin/gh" <<'SH'
#!/usr/bin/env bash
echo "$*" >> "$GH_LOG"
case "$1 $2" in
  "api "*/releases/tags/*)
    [ -z "${FAIL_LOOKUP:-}" ] || { echo "gh: Server Error (HTTP 502)" >&2; exit 1; }
    d=$RELEASES/${2##*/}; [ -d "$d" ] && [ ! -f "$d/draft" ] || { echo "gh: Not Found (HTTP 404)" >&2; exit 1; };;
  "release create")
    if [ "${FAIL_CREATE:-}" = race ]; then mkdir -p "$RELEASES/$3"; exit 1; fi
    [ -z "${FAIL_CREATE:-}" ] || exit 1
    d=$RELEASES/$3; mkdir -p "$d"; rm -f "$d/draft"; echo "$*" > "$d/args"; shift 3
    while [ $# -gt 0 ]; do case "$1" in -R|--title) shift;; --notes-file) shift; cp "$1" "$d/notes";; --*) ;; *) cp "$1" "$d/";; esac; shift; done;;
  "api -X") git -C "$ORIGIN" update-ref -d "refs/${4##*/git/refs/}";;
  "api "*/git/refs) [ "${6#sha=}" != "${REFUSE:-}" ] || { echo "gh: Resource not accessible by integration (HTTP 403)" >&2; exit 1; }
    ref=$4 sha=$6; git -C "$ORIGIN" update-ref "${ref#ref=}" "${sha#sha=}";;
  *) exit 1;;
esac
SH
chmod +x "$t/bin/gh"

# A fresh origin with a hand-made builds branch at 1.88.1 (Stable) and 1.90.2 (Experimental), and a clone to run from.
setup() {
  cd "$t"
  rm -rf "$t/origin" "$t/repo" "$t/seed" "$RELEASES" "$t/dist"; mkdir -p "$RELEASES"; : > "$GH_LOG"
  git init -q --bare "$t/origin"
  git init -q -b main "$t/seed"; cd "$t/seed"
  echo x > code; g add .; g commit -qm code; git push -q "$t/origin" main
  g checkout -q --orphan builds; g rm -qrf .
  mkdir presets; echo keep > presets/a.txt
  put . 1.88.1 ""; put . 1.90.2 -experimental
  g add .; g commit -qm "by hand"; git push -q "$t/origin" builds
  git clone -q -b main "file://$t/origin" "$t/repo"; cd "$t/repo"
  export GITHUB_SHA; GITHUB_SHA=$(git rev-parse HEAD)
}
put() {   # <folder> <version> <suffix>
  mkdir -p "$1"; echo "zip $2$3" > "$1/App-$2$3-portable.zip"
  jq -n --arg v "$2" --arg z "App-$2$3-portable.zip" --arg s "$(sha256sum "$1/App-$2$3-portable.zip" | cut -d' ' -f1)" --arg n "- notes $2$3" \
    '{version:$v,zip:$z,sha256:$s,notes:$n}' > "$1/latest$3.json"
}
linux() {   # <folder> <version>
  echo "linux $2" > "$1/App-$2-linux-preview.tar.gz"
  jq -n --arg v "$2" --arg z "App-$2-linux-preview.tar.gz" --arg s "$(sha256sum "$1/App-$2-linux-preview.tar.gz" | cut -d' ' -f1)" \
    '{version:$v,zip:$z,sha256:$s,notes:"- notes"}' > "$1/latest-linux.json"
}
publish() { bash "$src/tools/publish.sh" App "$1" "$t/dist" > "$t/out" 2>&1; }
builds() { git -C "$t/origin" ls-tree --name-only builds | tr '\n' ' '; }
tip() { git -C "$t/origin" rev-parse builds; }

setup; put "$t/dist" 1.92.5 ""; put "$t/dist" 1.92.5 -experimental
publish 1.92; rc=$?
r=$RELEASES/v1.92.5
check "both editions: succeeds" '[ $rc = 0 ]'
check "both editions: old files replaced, other files kept" '[ "$(builds)" = "App-1.92.5-experimental-portable.zip App-1.92.5-portable.zip latest-experimental.json latest.json presets " ]'
check "the zips on the release are the ones on the branch, with checksums" '(cd "$r" && sha256sum -c --quiet SHA256SUMS.txt && [ "$(wc -l < SHA256SUMS.txt)" = 2 ]) && cmp "$r/App-1.92.5-portable.zip" "$t/dist/App-1.92.5-portable.zip"'
check "both editions: the latest release, not a pre-release" 'grep -q -- "--latest" "$r/args" && ! grep -q -- "--prerelease" "$r/args" && grep -q -- "--title App 1.92.5" "$r/args"'
check "notes of both editions" 'grep -qx -- "- notes 1.92.5" "$r/notes" && grep -qx -- "- notes 1.92.5-experimental" "$r/notes"'
check "the tag is on the commit it was built from" 'grep -q "refs/tags/v1.92.5 -f sha=$GITHUB_SHA" "$GH_LOG"'

before=$(tip); publish 1.92; rc=$?
check "run again: nothing changes" '[ $rc = 0 ] && [ "$(tip)" = "$before" ] && [ "$(grep -c "release create" "$GH_LOG")" = 1 ]'
rm -rf "$t/dist"; put "$t/dist" 1.92.9 ""; publish 1.92; rc=$?
check "a later build of the same version isn't published" '[ $rc = 0 ] && [ "$(tip)" = "$before" ] && [ ! -d "$RELEASES/v1.92.9" ]'

rm -rf "$t/dist"; put "$t/dist" 1.93.10 -experimental; publish 1.93; rc=$?
r=$RELEASES/v1.93.10
check "Experimental only: a pre-release with one zip" '[ $rc = 0 ] && grep -q -- "--prerelease" "$r/args" && ! grep -q -- "--latest" "$r/args" && [ "$(ls "$r"/*.zip | wc -l)" = 1 ]'
check "Experimental only: Stable stays on the branch" '[ "$(builds)" = "App-1.92.5-portable.zip App-1.93.10-experimental-portable.zip latest-experimental.json latest.json presets " ]'

rm -rf "$t/dist"; put "$t/dist" 1.94.11 ""; publish 1.94; rc=$?
check "Stable only: the Experimental files leave the branch" '[ $rc = 0 ] && [ "$(builds)" = "App-1.94.11-portable.zip latest.json presets " ]'

before=$(tip); rm -rf "$t/dist"; put "$t/dist" 1.91.12 ""; publish 1.91; rc=$?
check "an older version is refused" '[ $rc != 0 ] && [ "$(tip)" = "$before" ]'
rm -rf "$t/dist"; put "$t/dist" 1.95.13 ""; echo changed > "$t/dist/App-1.95.13-portable.zip"; publish 1.95; rc=$?
check "a zip that doesn't match its checksum is refused" '[ $rc != 0 ] && [ "$(tip)" = "$before" ]'

setup; put "$t/dist" 1.92.5 ""; put "$t/dist" 1.92.5 -experimental
for e in "" -experimental; do jq '.notes = "- shared\n- only'"$e"'"' "$t/dist/latest$e.json" > "$t/j"; mv "$t/j" "$t/dist/latest$e.json"; done
mkdir "$t/dist/presets"; echo new > "$t/dist/presets/b.txt"; publish 1.92
check "a line in both editions' notes shows once" '[ "$(grep -cx -- "- shared" "$RELEASES/v1.92.5/notes")" = 1 ] && grep -qx -- "- only-experimental" "$RELEASES/v1.92.5/notes"'
check "a new presets folder replaces the old one" '[ "$(git -C "$t/origin" ls-tree --name-only builds presets/)" = presets/b.txt ]'

setup; put "$t/dist" 1.92.5 ""
FAIL_CREATE=1 publish 1.92; rc=$?
check "GitHub refuses the release: the job fails" '[ $rc != 0 ]'
first=$GITHUB_SHA; GITHUB_SHA=0000000000000000000000000000000000000000
cp -r "$t/origin" "$t/failed"
rm -rf "$t/dist"; put "$t/dist" 1.92.6 ""; publish 1.92; rc=$?
check "the next run finishes that release, on the first build's commit" '[ $rc = 0 ] && [ -f "$RELEASES/v1.92.5/App-1.92.5-portable.zip" ] && ! grep -q 0000000000 "$GH_LOG" && grep -q "sha=$first" "$GH_LOG"'

rm -rf "$t/origin" "$RELEASES"; mv "$t/failed" "$t/origin"; mkdir "$RELEASES"; GITHUB_SHA=$first
rm -rf "$t/dist"; put "$t/dist" 1.93.7 ""; publish 1.93; rc=$?
check "a newer version finishes the older one's release first" '[ $rc = 0 ] && [ -f "$RELEASES/v1.92.5/App-1.92.5-portable.zip" ] && [ -f "$RELEASES/v1.93.7/App-1.93.7-portable.zip" ]'
rm -rf "$RELEASES/v1.93.7"; publish 1.93; rc=$?
check "a release that was taken down stays down" '[ $rc = 0 ] && [ ! -d "$RELEASES/v1.93.7" ]'
setup; put "$t/dist" 1.92.5 ""; FAIL_CREATE=1 publish 1.92; mkdir "$RELEASES/v1.92.5"; : > "$GH_LOG"; publish 1.92; rc=$?
check "a release made by hand is left alone" '[ $rc = 0 ] && ! grep -q "release create" "$GH_LOG"'
setup; before=$(tip); put "$t/dist" 1.92.5 ""; FAIL_LOOKUP=1 publish 1.92; rc=$?
check "an unclear answer from GitHub stops it, nothing published" '[ $rc != 0 ] && [ "$(tip)" = "$before" ] && ! grep -q "release create" "$GH_LOG"'
mkdir "$RELEASES/v1.92.5"; publish 1.92; rc=$?
check "a released version never gets other files on the branch" '[ $rc != 0 ] && [ "$(tip)" = "$before" ]'
setup; put "$t/dist" 1.92.5 ""; linux "$t/dist" 1.92.5; publish 1.92; rc=$?
r=$RELEASES/v1.92.5
check "Linux preview: on the branch and the release, with its checksum and marked as a preview" '[ $rc = 0 ] && [ "$(builds)" = "App-1.92.5-linux-preview.tar.gz App-1.92.5-portable.zip latest-linux.json latest.json presets " ] && (cd "$r" && sha256sum -c --quiet SHA256SUMS.txt && [ "$(wc -l < SHA256SUMS.txt)" = 2 ]) && grep -q "linux-preview.tar.gz. is a preview for Linux" "$r/notes"'
rm -rf "$t/dist"; put "$t/dist" 1.93.6 -experimental; publish 1.93; rc=$?
check "Linux preview: an Experimental-only version leaves it on the branch and off its release" '[ $rc = 0 ] && builds | grep -q "App-1.92.5-linux-preview.tar.gz" && ! grep -q linux "$RELEASES/v1.93.6/notes"'
rm -rf "$t/dist"; put "$t/dist" 1.94.7 ""; linux "$t/dist" 1.94.7; publish 1.94; rc=$?
check "Linux preview: the next one replaces it" '[ $rc = 0 ] && [ "$(builds)" = "App-1.94.7-linux-preview.tar.gz App-1.94.7-portable.zip latest-linux.json latest.json presets " ]'
before=$(tip); rm -rf "$t/dist"; put "$t/dist" 1.95.8 ""; linux "$t/dist" 1.95.8; echo changed > "$t/dist/App-1.95.8-linux-preview.tar.gz"; publish 1.95; rc=$?
check "Linux preview: one that does not match its checksum is refused" '[ $rc != 0 ] && [ "$(tip)" = "$before" ]'
# GitHub refuses a tag on a commit whose workflow files differ from main's (seen with 1.93.316).
later() { echo "$2" > "$1"; mkdir -p .github; echo new > .github/ci.yml; g add .; g commit -qm later; git push -q origin HEAD:main; GITHUB_SHA=$(git rev-parse HEAD); }
setup; put "$t/dist" 1.92.5 ""; first=$GITHUB_SHA; FAIL_CREATE=1 publish 1.92
later README.md new; REFUSE=$first publish 1.92; rc=$?
check "tag refused, same app files on main: main's commit is tagged" '[ $rc = 0 ] && [ -f "$RELEASES/v1.92.5/notes" ] && [ "$(git -C "$t/origin" rev-parse v1.92.5)" = "$GITHUB_SHA" ]'
setup; put "$t/dist" 1.92.5 ""; first=$GITHUB_SHA; FAIL_CREATE=1 publish 1.92
later code changed; REFUSE=$first publish 1.92; rc=$?
check "tag refused, app files changed since: the job fails, no release" '[ $rc != 0 ] && [ ! -d "$RELEASES/v1.92.5" ]'
rm -rf "$t/dist"; put "$t/dist" 1.93.7 ""; REFUSE=$first publish 1.93; rc=$?
check "that never holds back the next version" '[ $rc = 0 ] && [ -f "$RELEASES/v1.93.7/App-1.93.7-portable.zip" ]'

setup; put "$t/dist" 1.92.5 ""; FAIL_CREATE=race publish 1.92; rc=$?
check "a release made by hand at the same moment is fine" '[ $rc = 0 ]'
setup; put "$t/dist" 1.92.5 ""; mkdir "$RELEASES/v1.92.5"; touch "$RELEASES/v1.92.5/draft"; publish 1.92; rc=$?
check "a draft doesn't count as released" '[ $rc = 0 ] && [ -f "$RELEASES/v1.92.5/notes" ]'
setup; before=$(tip); put "$t/dist" 1.90.9 ""; publish 1.90; rc=$?
check "a version published by hand is left alone" '[ $rc = 0 ] && [ "$(tip)" = "$before" ] && ! grep -q "release create" "$GH_LOG"'

echo; if [ $fails = 0 ]; then echo "All publish checks passed"; else echo "$fails publish check(s) failed"; cat "$t/out"; exit 1; fi
