#!/usr/bin/env bash
# Publishes a new version: puts the files in <dist> on the `builds` branch (Check for updates reads it), then creates the
# GitHub release v<version> from what is on that branch. CI runs it after every merge into main; it does nothing when
# there is no new version, and running it again finishes what an earlier run left half done.
# <dist> holds latest.json and its zip (Stable), latest-experimental.json and its zip (Experimental), or both:
# - both, or Stable alone (no experimental features: the Experimental files leave the branch): a normal release;
# - Experimental alone: a pre-release, so "Latest" and the branch's Stable files stay as they are.
# latest-linux.json and its tar.gz, a preview for Linux, may come with Stable and are on the same release.
# <dist>/presets, when there is one, replaces the branch's presets folder.
# A release someone already made is left alone. Tests: tests/publish_test.sh.
# Usage: tools/publish.sh <app> <line> <dist>   (needs gh, GH_TOKEN, GITHUB_REPOSITORY and GITHUB_SHA)
#   <line>: the version as written in the source. A build on the same line as a published one is not a new version
#   (Flatline 1.92: 1.92.301 and 1.92.305 are both on it).
set -euo pipefail
app=$1 line=$2 dist=$(cd "$3" && pwd)
root=$(git rev-parse --show-toplevel)
work=$(mktemp -d); trap 'cd "$root"; rm -rf "$work"; git -C "$root" worktree prune' EXIT
fail() { echo "::error::$*"; exit 1; }
notes() { jq -r '.notes | rtrimstr("\n")' "$1"; }
warn() { echo "::warning::$*"; }
version() { if [ -f "$1" ]; then jq -r .version "$1"; fi; }

# Only "not found" means there is no release (drafts count as none). Any other error stops the job.
released() {
  local answer
  if answer=$(gh api "repos/$GITHUB_REPOSITORY/releases/tags/v$1" 2>&1); then return 0; fi
  case "$answer" in *"HTTP 404"*) return 1;; *) fail "Couldn't tell whether v$1 has a release: $answer";; esac
}

tag_commit() { gh api "repos/$GITHUB_REPOSITORY/git/refs" -f "ref=refs/tags/v$v" -f "sha=$1" >/dev/null; }

# The files must match each other: a zip named after its version, with the checksum the app will check.
check_files() {
  local dir=$1 json zip v name
  for json in latest latest-experimental latest-linux; do
    [ -f "$dir/$json.json" ] || continue
    v=$(version "$dir/$json.json"); zip=$(jq -r .zip "$dir/$json.json")
    name=$app-$v${json#latest}-portable.zip
    if [ $json = latest-linux ]; then name=$app-$v-linux-preview.tar.gz; fi
    [ "$zip" = "$name" ] || fail "$json.json: unexpected file name $zip for version $v"
    [ -n "$(jq -r '.notes // ""' "$dir/$json.json")" ] || fail "$json.json has no notes"
    [ "$(sha256sum "$dir/$zip" | cut -d' ' -f1)" = "$(jq -r .sha256 "$dir/$json.json")" ] || fail "$zip doesn't match the checksum in $json.json"
  done
}

cd "$root"
git fetch -q --depth=1 origin builds
git worktree add -q --detach "$work/builds" FETCH_HEAD
cd "$work/builds"

# Creates the GitHub release for the version now on the builds branch, from the branch's files, unless it has one. The
# branch's last commit says what they were built from; files put there by hand don't.
# <what to do when GitHub refuses the tag>: fail or warn
make_release() {
  local commit v zips kind tag files linux refused=$1
  commit=$(git log -1 --format=%B | sed -n 's/^Built from \([0-9a-f]\{40\}\)$/\1/p')
  [ -n "$commit" ] || { echo "The builds branch was last changed by hand: no release made"; return; }
  check_files .
  v=$(printf '%s\n' "$(version latest.json)" "$(version latest-experimental.json)" | sort -V | tail -1)
  if released "$v"; then echo "Release v$v exists"; return; fi
  # A release that was taken down leaves its tag: don't bring it back.
  tag=$(git ls-remote origin "refs/tags/v$v") || fail "Couldn't read the tags"
  if [ -n "$tag" ]; then warn "v$v has a tag but no release, so it stays without one. To release it, delete the tag and run this again."; return; fi

  zips=() kind=--prerelease
  if [ "$(version latest.json)" = "$v" ]; then zips+=("$app-$v-portable.zip"); kind=--latest; fi
  if [ "$(version latest-experimental.json)" = "$v" ]; then zips+=("$app-$v-experimental-portable.zip"); fi
  files=("${zips[@]}") linux=
  if [ $kind = --latest ] && [ "$(version latest-linux.json)" = "$v" ]; then linux=$app-$v-linux-preview.tar.gz; files+=("$linux"); fi
  sha256sum "${files[@]}" > "$work/SHA256SUMS.txt"
  {
    if [ $kind = --latest ]; then
      printf "## What's new\n\n"; notes latest.json
      if [ ${#zips[@]} = 2 ]; then
        printf '\n## In the Experimental zip\n\n'
        notes latest-experimental.json | grep -vxF -f <(notes latest.json) || echo "- The same changes"
      fi
    else
      printf "This is a test version. For everyday use, get the [latest release](https://github.com/%s/releases/latest).\n\n## What's new\n\n" "$GITHUB_REPOSITORY"
      notes latest-experimental.json
    fi
    printf '\n## Download\n\n'
    if [ ${#zips[@]} = 2 ]; then
      printf -- '- `%s` is the one most people want.\n' "${zips[0]}"
      printf -- '- `%s` adds the test features, all off by default: [EXPERIMENTAL.md](https://github.com/%s/blob/main/EXPERIMENTAL.md).\n' "${zips[1]}" "$GITHUB_REPOSITORY"
    else printf -- '`%s`\n' "${zips[0]}"; fi
    printf '\nUnzip it anywhere and run `%s.exe`. Windows may warn you the first time: [First run on Windows](https://github.com/%s#first-run-on-windows).\n' "$app" "$GITHUB_REPOSITORY"
    if [ -n "$linux" ]; then
      printf '\n`%s` is a preview for Linux. It has not been tried with real games yet, so reports are welcome: [how to use it](https://github.com/%s/blob/main/docs/LINUX.md).\n' "$linux" "$GITHUB_REPOSITORY"
    fi
    printf '\n## SHA-256\n\n```\n'; cat "$work/SHA256SUMS.txt"; printf '```\n'
  } > "$work/notes.md"

  # The tag goes first. GitHub refuses one on an older commit whose workflow files differ from main's (it wants the
  # "workflows" permission, which a job can't have). Then main's commit gets it, if the app's own files are the same there.
  if ! tag_commit "$commit"; then
    git fetch -q --depth=1 origin "$commit" "$GITHUB_SHA"
    if ! git diff --quiet "$commit" "$GITHUB_SHA" -- . ':!.github' ':!tests' ':!tools' ':!*.md' || ! tag_commit "$GITHUB_SHA"; then
      $refused "GitHub refused the tag v$v on $commit. Make this release by hand, with the files on the builds branch."
      return
    fi
  fi
  if ! gh release create "v$v" "${files[@]}" "$work/SHA256SUMS.txt" -R "$GITHUB_REPOSITORY" --verify-tag \
       --title "$app $v" --notes-file "$work/notes.md" $kind; then
    if released "$v"; then echo "Someone else published v$v first"; return; fi
    gh api -X DELETE "repos/$GITHUB_REPOSITORY/git/refs/tags/v$v" >/dev/null || true   # so that the next run tries again
    fail "Release v$v wasn't created. Run this job again."
  fi
  echo "Release v$v is up"
}

new=$(version "$dist/latest.json"); [ -n "$new" ] || new=$(version "$dist/latest-experimental.json")
[ -n "$new" ] || fail "$dist holds no version"
published=no
for v in $(version latest.json) $(version latest-experimental.json); do
  case "$v." in "$line".*) published=yes; echo "$app $line is already on the builds branch ($v)";; esac
done
if [ $published = no ]; then
  check_files "$dist"
  if released "$new"; then fail "v$new has a release but isn't on the builds branch: raise the version"; fi
  for v in $(version latest.json) $(version latest-experimental.json); do
    [ "$(printf '%s\n' "$v" "$new" | sort -V | tail -1)" = "$new" ] || fail "$new is older than the published $v"
  done
  make_release warn   # an earlier version whose release failed gets it before its files leave the branch
  if [ -f "$dist/latest.json" ]; then rm -f latest*.json "$app"-*-portable.zip "$app"-*-linux-preview.tar.gz
  else rm -f latest-experimental.json "$app"-*-experimental-portable.zip; fi
  cp "$dist"/latest*.json "$dist/$app"-*-portable.zip .
  if [ -f latest-linux.json ] && [ -f "$dist/latest-linux.json" ]; then cp "$dist/$(jq -r .zip latest-linux.json)" .; fi
  if [ -d "$dist/presets" ]; then rm -rf presets; cp -r "$dist/presets" .; fi
  git add -A
  git -c user.name="github-actions[bot]" -c user.email="41898282+github-actions[bot]@users.noreply.github.com" \
    commit -q -m "$app $new" -m "Built from $GITHUB_SHA"
  git push -q origin HEAD:refs/heads/builds
  echo "$app $new is on the builds branch"
fi

make_release fail
