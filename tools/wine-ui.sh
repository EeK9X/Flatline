#!/usr/bin/env bash
# Runs the UI tests (tests/ui/flatline_ui_test.cpp) under Wine on a virtual screen, against a Windows build
# from CI. Used by the verify skill (.claude/skills/verify/SKILL.md) in cloud sessions; CI runs the same
# tests on a real Windows runner.
#
#   tools/wine-ui.sh                  the CI build of this checkout's commit (fails if there is none yet)
#   tools/wine-ui.sh --main           the newest CI build of main
#   tools/wine-ui.sh --run <id>       the build from that Actions run
#   tools/wine-ui.sh --folder <dir>   an unzipped portable folder
#   ... --out <dir>                   where results.txt and the pictures go (default: build-wine/ui)
#   ... --other-gpu                   the AMD and Intel run instead, against the stand-in driver
#   ... -- <args>                     passed to the UI test after its usual three (for example a random-click run)
#
# Needs: gh, x86_64-w64-mingw32-g++, wine, Xvfb (apt: g++-mingw-w64-x86-64-posix wine64 xvfb).
# Exit code: the number of failed checks that are not known Wine differences (0 = all passed).
set -uo pipefail
cd "$(dirname "$0")/.."
root=$PWD
work=$root/build-wine
out=$work/ui
mode=head run= runs= folder= other=
extra=()
while [ $# -gt 0 ]; do
  case "$1" in
    --main) mode=main ;;
    --run) mode=run; run=$2; shift ;;
    --folder) mode=folder; folder=$(cd "$2" && pwd); shift ;;
    --out) mkdir -p "$2"; out=$(cd "$2" && pwd); shift ;;
    --other-gpu) other=1 ;;
    --) shift; extra=("$@"); break ;;
    *) echo "unknown option: $1" >&2; exit 100 ;;
  esac
  shift
done
mkdir -p "$work"
for tool in gh x86_64-w64-mingw32-g++ wine Xvfb; do
  command -v "$tool" >/dev/null || { echo "missing: $tool (see the comment at the top of this script)" >&2; exit 100; }
done

# Known Wine differences: these checks fail under Wine but pass on Windows CI. Each needs a reason.
known=(
  "the overlay shortcut is Alt+F by default"  # Wine's hotkey control returns no text
  "and ignores them"                          # Wine loads DLLs from the app folder whatever the exe asks
  "the task starts this copy"                 # Wine's Task Scheduler doesn't keep the task's program
  "the task starts the copy in Program Files"
  "leaves the task with the one in Program Files"
)

# --- The Windows build -----------------------------------------------------------------------------------------
repo=$(gh repo view --json nameWithOwner -q .nameWithOwner 2>/dev/null || git remote get-url origin | sed -E 's#.*github.com[:/]##; s#\.git$##')
if [ "$mode" != folder ]; then
  case "$mode" in
    head) runs=$(gh api "repos/$repo/actions/runs?head_sha=$(git rev-parse HEAD)&status=success&per_page=20" \
                   --jq '.workflow_runs[] | select(.name=="Build and test") | .id') ;;
    main) runs=$(gh api "repos/$repo/actions/runs?branch=main&event=push&status=success&per_page=10" \
                   --jq '.workflow_runs[] | select(.name=="Build and test") | .id') ;;
    run)  runs=$run ;;
  esac
  artifact=
  for run in $runs; do   # draft pull request runs build no Windows exe: take the newest run that has one
    artifact=$(gh api "repos/$repo/actions/runs/$run/artifacts" \
                 --jq '[.artifacts[] | select(.name | test("^Flatline-[0-9.]+-portable$"))][0] | "\(.id) \(.name)"' 2>/dev/null)
    [ -n "$artifact" ] && [ "$artifact" != "null null" ] && break
    artifact=
  done
  if [ -z "$artifact" ]; then
    echo "No Windows build of this commit yet. Mark the pull request ready, or start Actions > Build and test > Run workflow" >&2
    echo "on this branch, then run this again (or use --main for the newest build of main)." >&2
    exit 100
  fi
  read -r id name <<<"$artifact"
  folder=$work/$name
  if [ ! -f "$folder/Flatline.exe" ]; then
    rm -rf "$folder"; mkdir -p "$folder"
    gh api "repos/$repo/actions/artifacts/$id/zip" > "$work/$name.zip" && (cd "$folder" && unzip -q "$work/$name.zip")
  fi
  echo "Windows build: $name (Actions run $run)"
fi
[ -f "$folder/Flatline.exe" ] || { echo "no Flatline.exe in $folder" >&2; exit 100; }
version=${folder##*/Flatline-}; version=${version%-portable}
[[ "$version" =~ ^[0-9]+\.[0-9]+\.[0-9]+$ ]] || version=$(strings -el "$folder/Flatline.exe" | grep -m1 -oE '^Flatline [0-9]+\.[0-9]+\.[0-9]+( Experimental)?$' | cut -d' ' -f2-)

# --- The UI test, built from this checkout -----------------------------------------------------------------------
x86_64-w64-mingw32-g++ -std=c++20 -O1 -municode -DUNICODE -D_UNICODE -D_WIN32_WINNT=0x0A00 -static -Ithird_party/vulkan/include \
  -o "$work/flatline_ui_test.exe" tests/ui/flatline_ui_test.cpp \
  -ldwmapi -lshell32 -lole32 -loleaut32 -loleacc -luuid -luser32 -lgdi32 -lcomctl32 || exit 100
if [ -n "$other" ]; then
  x86_64-w64-mingw32-g++ -std=c++20 -O1 -shared -static -DUNICODE -D_UNICODE -Isrc -o "$work/fake_gpu_driver.dll" tests/ui/fake_gpu_driver.cpp || exit 100
  extra=(--other-gpu "Z:$work/fake_gpu_driver.dll")
  # The test stops when the driver files are there already: only ones it left itself may go.
  system=${WINEPREFIX:-$HOME/.wine}/drive_c/windows/system32
  for dll in atiadlxx.dll ControlLib.dll; do
    grep -aqs FLATLINE_FAKE_GPU <(tr -d '\0' < "$system/$dll" 2>/dev/null) && rm -f "$system/$dll"
  done
fi

# --- Run under Wine ------------------------------------------------------------------------------------------------
if [ -z "${DISPLAY:-}" ]; then
  export DISPLAY=:97
  pgrep -f "Xvfb $DISPLAY" >/dev/null || { Xvfb "$DISPLAY" -screen 0 1920x1080x24 >/dev/null 2>&1 & sleep 2; }
fi
log=$out.console.txt   # beside the folder: the UI test empties its output folder first
mkdir -p -m700 /tmp/xdg-wine
# Wine aborts with the session's full environment ("free(): invalid pointer"): pass only what it needs.
timeout 900 env -i PATH=/usr/local/bin:/usr/bin:/bin HOME="$HOME" DISPLAY="$DISPLAY" XDG_RUNTIME_DIR=/tmp/xdg-wine \
  WINEDEBUG=-all ${WINEPREFIX:+WINEPREFIX=$WINEPREFIX} FLATLINE_TEST_NO_AUTO_CHECK=1 \
  "$(command -v wine)" "$work/flatline_ui_test.exe" "Z:$folder" "$version" "Z:$out" "${extra[@]}" > "$log" 2>&1
code=$?
[ "$code" = 124 ] && echo "FAIL the UI test timed out (15 minutes)" >> "$log"
grep -aqE '^[0-9]+ passed, [0-9]+ failed' "$log" || echo "FAIL the UI test did not finish (exit $code)" >> "$log"

# --- Results ---------------------------------------------------------------------------------------------------------
unexpected=0
while IFS= read -r line; do
  skip=0
  for k in "${known[@]}"; do [[ "$line" == *"$k"* ]] && skip=1; done
  if [ $skip = 1 ]; then echo "wine-only: $line"; else echo "$line"; unexpected=$((unexpected + 1)); fi
done < <(grep -aE '^FAIL ' "$log")
grep -aE '^[0-9]+ passed, [0-9]+ failed' "$log" | tail -1
echo "Unexpected failures: $unexpected. Log: $log; pictures: $out"
exit $unexpected
