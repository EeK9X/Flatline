#!/usr/bin/env bash
# Runs the real `flatline` command, the Vulkan loader, Flatline's layer and a small Vulkan game, as Steam would.
# Usage: layer_test.sh <folder with flatline and share/> <test game> [<the test game as a Windows program>]
# Needs a Vulkan driver; Mesa's software one will do. The Windows program needs Wine and a display.
set -uo pipefail
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
app="$work/My Flatline"   # A space, as in many real folders.
mkdir -p "$app" "$work/home" "$work/games/common/Test Game" "$work/games/common/Other Game/EasyAntiCheat"
cp -r "$1/flatline" "$1/share" "$app"
game="$work/games/common/Test Game/test_game"
cp "$2" "$game"
cp "$2" "$work/games/common/Other Game/other_game"
real_home=$HOME
export HOME="$work/home" XDG_DATA_HOME="$work/home/data" XDG_CONFIG_HOME="$work/home/config"
unset XDG_DATA_DIRS FLATLINE_LAYER FLATLINE_PROFILE FLATLINE_FRAMES
fail=0
check() { if eval "$2"; then echo "ok: $1"; else echo "FAIL: $1 ($2)"; fail=1; fi; }
is() { awk "BEGIN { exit !($1) }"; }
run() { "$@" >"$work/out" 2>/dev/null; read -r fps p1 p99 < "$work/out"; }   # Waits for Flatline, not only for the game.
# A busy PC can spoil one timing run, so it gets three.
timed() {
  local want=$1 try; shift
  for try in 1 2 3; do run "$@"; if eval "$want"; then return; fi; done
}
report() { ls -t "$app/Data/Reports/"*.txt 2>/dev/null | head -1; }

"$game" 80 1 2 >/dev/null || { echo "No Vulkan driver here."; exit 1; }

# Steam's command line, a cap of 100 and frames of 1 to 6 ms: every frame takes 10 ms.
timed 'is "$fps > 99 && $fps < 101 && $p1 > 9 && $p99 < 11"' "$app/flatline" --cap 100 env AppId=1 "$game" 400 1 6
echo "cap 100: $fps fps, 1% of frames under $p1 ms, 1% over $p99 ms"
check "a cap of 100 gives 100 fps" 'is "$fps > 99 && $fps < 101"'
check "frames are even" 'is "$p1 > 9 && $p99 < 11"'
check "the report has the cap" 'grep -q "^Cap  *100 fps" "$(report)"'
check "the report counts every frame" 'grep -q "^Frames  *399 in\|^Frames  *400 in" "$(report)"'
check "the start is noted" 'grep -q "started test_game with a cap of 100 fps" "$app/Data/last-start.txt"'
check "no frame log stays behind" '[ -z "$(ls "$app/Data/Frames")" ]'

# The cap is kept for the next start.
timed 'is "$fps > 99 && $fps < 101"' "$app/flatline" "$game" 200 1 6
check "the cap is saved for the game" 'is "$fps > 99 && $fps < 101"'

# Changed while the game runs: 6 s at 100 fps would be 600 frames.
"$app/flatline" "$game" 400 1 6 >"$work/live" 2>/dev/null &
sleep 1
"$app/flatline" --game test_game --cap 50 >/dev/null
wait $!
read -r fps _ _ < "$work/live"
check "a new cap reaches a running game" 'is "$fps > 45 && $fps < 80"'

run "$app/flatline" --cap off "$game" 200 1 2
check "off takes the cap away" 'is "$fps > 150"'

# A game that is killed still leaves its report.
rm -f "$app/Data/Reports/"*
"$app/flatline" --cap 100 "$game" 100000 1 2 >/dev/null 2>&1 &
sleep 2
pkill -KILL -P $!
wait $! 2>/dev/null
check "a killed game still gets its report" '[ -n "$(report)" ]'

# Anti-cheat next to the game: it starts without Flatline in it.
rm -f "$app/Data/Reports/"*
run "$app/flatline" --cap 60 "$work/games/common/Other Game/other_game" 200 1 2
check "a game with anti-cheat is left alone" 'is "$fps > 150" && [ -z "$(report)" ]'
check "and the reason is noted" 'grep -q "Easy Anti-Cheat" "$app/Data/last-start.txt"'

run "$app/flatline" --cap 60 sh -c "\"$app/flatline\" \"$work/games/common/Other Game/other_game\" 200 1 2"
check "also when a launcher that has Flatline starts it" 'is "$fps > 150"'

if [ -n "${3:-}" ]; then
  # A Windows game, as Proton runs it: Wine passes its Vulkan calls to the same layer.
  cp "$3" "$work/games/common/Test Game/Windows Game.exe"
  export WINEDEBUG=-all WINEPREFIX="${WINEPREFIX:-$real_home/.wine}"
  timed 'is "$fps > 99 && $fps < 101"' "$app/flatline" --cap 100 "${WINE:-wine}" "$work/games/common/Test Game/Windows Game.exe" 300 1 6
  check "a Windows game holds its cap" 'is "$fps > 99 && $fps < 101"'
  check "and gets a report under its own name" 'ls "$app/Data/Reports/"*"Windows Game.exe.txt" >/dev/null'
fi

# Reports in the way of nothing: two of the same second both stay, and one that can't be written is tried again.
mv "$app/Data/Reports" "$work/kept"; touch "$app/Data/Reports"
"$app/flatline" "$game" 200 1 2 >/dev/null 2>&1
rm "$app/Data/Reports"
cp -rp "$(dirname "$(ls "$app/Data/Frames/"*/frames-* | head -1)")" "$app/Data/Frames/again"
"$app/flatline" true 2>/dev/null
check "a report that couldn't be written comes at the next start, and none replaces another" '[ "$(ls "$app/Data/Reports" | wc -l)" = 2 ]'

"$app/flatline" sh -c 'exit 7' 2>/dev/null
check "the game's exit code comes back" "[ $? = 7 ]"
"$app/flatline" "$work/no-such-game" 2>/dev/null
check "a game that isn't there says so" "[ $? = 127 ]"
check "nothing is written outside Flatline's folder" '[ -z "$(find "$HOME" -type f -not -path "*/mesa_shader_cache*")" ]'
exit $fail
