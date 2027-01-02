#!/usr/bin/env bash
# The self-tests of the GPU lag cut, the load-based cap and Hide tearing (src/app/motion_test.cpp) under Wine, for the APIs
# GitHub's Windows runner has no driver for: Vulkan and OpenGL with sync objects, on Mesa's software drivers.
# Builds the limiter DLL and a small program around the self-test from this checkout with MinGW.
#
#   tools/wine-loadcap.sh [apis] [folder] [tearhide] [32]    default: vulkan,opengl  build-wine/loadcap
#   With "tearhide" only Hide tearing's (about 30 seconds each; also d3d11,d3d10,d3d9,d3d9ex); without it, the other two.
#   With 32 as a 32-bit game. Needs g++-mingw-w64-i686, g++-multilib and the :i386 packages of wine32 and the two Mesa drivers.
#
# Needs: x86_64-w64-mingw32-g++, wine, Xvfb, mesa-vulkan-drivers, libgl1-mesa-dri. Takes about 5 minutes.
# Exit code 0: every run passed, none was skipped.
set -uo pipefail
cd "$(dirname "$0")/.."
apis=${1:-vulkan,opengl}
work=$PWD/build-wine/loadcap-bin
out=${2:-$PWD/build-wine/loadcap}
mkdir -p "$work" "$out" && rm -f "$out"/results.txt
source tools/wine-pacer-dll.sh "$work" "${4:-}" || exit 100
cat > "$work/main.cpp" <<'CPP'
#include <windows.h>
#include <string>
#include "app/motion_test.h"
int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR, int) {
    const std::wstring line = GetCommandLineW();
    if (line.find(L"--tearhide-selftest-run") != std::wstring::npos) return flatline::motiontest::RunTearHideSelfTestChild(instance, line);
    if (line.find(L"--loadcap-selftest-run") != std::wstring::npos) return flatline::motiontest::RunLoadCapSelfTestChild(instance, line);
    if (line.find(L"--latency-selftest-run") != std::wstring::npos) return flatline::motiontest::RunLatencySelfTestChild(instance, line);
    return flatline::motiontest::RunLatencySelfTest(line);
}
CPP
# -fpermissive: the themed dialogs are only ever built for 64-bit otherwise, and MinGW objects to a callback in them. No test opens one.
$mingw-g++ "${flags[@]}" ${4:+-fpermissive} -municode -mwindows -static -o "$work/loadcap_test.exe" \
  "$work/main.cpp" src/app/{motion_test,motion_test_render,themed_dialog}.cpp \
  src/core/{refresh_pacing,strobe_guard,display_strobe,motion,motion_capture_check,osd,hdr,hdr_fix,load_cap,text}.cpp \
  -luser32 -lgdi32 -lshell32 -lole32 -luuid -lcomctl32 -ldwmapi -luxtheme || exit 100

driver=
if [ "${3:-}" = tearhide ] && [[ ,$apis, == *,vulkan,* ]]; then   # To see how the frames go up.
  source tools/wine-standin-driver.sh "$work" "${4:-}" || exit 100
  rm -f "$log"
  driver=1
fi
export DISPLAY=${DISPLAY:-:96}
pgrep -f "Xvfb $DISPLAY" >/dev/null || { Xvfb "$DISPLAY" -screen 0 1280x800x24 >/dev/null 2>&1 & sleep 2; }
mkdir -p -m700 /tmp/xdg-wine
timeout 900 env -i PATH=/usr/local/bin:/usr/bin:/bin HOME="$HOME" DISPLAY="$DISPLAY" XDG_RUNTIME_DIR=/tmp/xdg-wine WINEDEBUG=-all \
  ${WINEPREFIX:+WINEPREFIX=$WINEPREFIX} ${VK_INSTANCE_LAYERS:+VK_INSTANCE_LAYERS=$VK_INSTANCE_LAYERS} \
  "$(command -v wine)" "$work/loadcap_test.exe" --latency-selftest "Z:$out" "$apis" ${3:-} >"$out.console.txt" 2>&1
code=$?
cat "$out/results.txt"
# Each game's frames: with the refresh while Hide tearing wants whole ones, then as the game asked.
if [ "$driver" ] && { ! [ -s "$log" ] || grep -v " presents=0 " "$log" | grep -vE " shown=(0\.)?2\.0 " || [ "$(grep -cv " presents=0 " "$log")" -lt 3 ]; }; then echo "FAIL: whole frames in Vulkan"; exit 1; fi
grep -q "skipped=" "$out/results.txt" && { echo "FAIL: an API was skipped"; exit 1; }
exit $code
