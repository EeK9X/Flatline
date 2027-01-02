#!/usr/bin/env bash
# NVIDIA pacing in Vulkan games (2.22) under Wine: the real FlatlinePacer.dll in a small Vulkan program, with a Vulkan
# layer as the NVIDIA driver (tests/vulkan_pacing). Checks the calls Flatline makes and what it does when the driver lets
# it down. What only a real card shows is the lag it saves.
#
#   tools/wine-vulkan-pacing.sh
#
# Needs: x86_64-w64-mingw32-g++, wine, Xvfb, mesa-vulkan-drivers, libvulkan-dev. Takes about 2 minutes.
# Exit code 0: every case passed, none was skipped.
set -uo pipefail
cd "$(dirname "$0")/.."
work=$PWD/build-wine/vulkan-pacing
mkdir -p "$work"
source tools/wine-pacer-dll.sh "$work" || exit 100
x86_64-w64-mingw32-g++ "${flags[@]}" -static -o "$work/pacing_test.exe" tests/vulkan_pacing/pacing_test.cpp \
  src/app/motion_test_render.cpp src/core/motion.cpp -luser32 -lgdi32 -luuid || exit 100
g++ -std=c++20 -O1 -fPIC -shared -fvisibility=hidden -o "$work/libstandin_driver.so" tests/vulkan_pacing/standin_driver.cpp -pthread || exit 100
cp tests/vulkan_pacing/layer.json "$work/"

# Wine runs without this shell's environment, so the layer goes where the Vulkan loader always looks, for this run only.
layers=$HOME/.local/share/vulkan/implicit_layer.d
manifest=$layers/flatline_test_standin.json
log=/tmp/flatline-standin.log
mkdir -p "$layers"
trap 'rm -f "$manifest"' EXIT
sed "s|\./libstandin_driver.so|$work/libstandin_driver.so|" "$work/layer.json" > "$manifest"

export DISPLAY=${DISPLAY:-:96}
pgrep -f "Xvfb $DISPLAY" >/dev/null || { Xvfb "$DISPLAY" -screen 0 1280x800x24 >/dev/null 2>&1 & sleep 2; }
failures=0
for test in paces starting silent loose refuses asked-later late features; do
  rm -f "$log"
  echo "[$test]"
  timeout 120 wine "$work/pacing_test.exe" "$test" 2>/dev/null
  code=$?
  [ -f "$log" ] && sed 's/^/  driver saw: /' "$log"
  case $test in
    asked-later|late) pacing=0;;
    *) pacing=1;;
  esac
  # The game's device made with or without the extension, as it should be (Wine has one of its own, which never presents);
  # one sleep per present at most; nothing wrong asked; the mode off at the end.
  game=$(grep -v "^pacing=0 .* presents=0 " "$log" 2>/dev/null)
  if [ $code != 0 ] || [ -z "$game" ] || grep -vq "^pacing=$pacing .* twice=0 bad=0 stillOn=0$" <<<"$game"; then
    echo "  FAILED (exit $code)"; failures=$((failures + 1))
  fi
done
echo "failures=$failures"
[ $failures = 0 ]
