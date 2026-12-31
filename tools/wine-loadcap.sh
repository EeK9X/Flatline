#!/usr/bin/env bash
# The self-tests of the GPU lag cut and the load-based cap (src/app/motion_test.cpp) under Wine, for the APIs
# GitHub's Windows runner has no driver for: Vulkan and OpenGL with sync objects, on Mesa's software drivers.
# Builds the limiter DLL and a small program around the self-test from this checkout with MinGW.
#
#   tools/wine-loadcap.sh [apis] [folder]    default: vulkan,opengl  build-wine/loadcap
#
# Needs: x86_64-w64-mingw32-g++, wine, Xvfb, mesa-vulkan-drivers, libgl1-mesa-dri. Takes about 5 minutes.
# Exit code 0: every run passed, none was skipped.
set -uo pipefail
cd "$(dirname "$0")/.."
apis=${1:-vulkan,opengl}
work=$PWD/build-wine/loadcap-bin
out=${2:-$PWD/build-wine/loadcap}
mkdir -p "$work" "$out" && rm -f "$out"/results.txt
version=$(sed -nE 's/^project\(Flatline VERSION ([0-9]+)\.([0-9]+).*/\1 \2/p' CMakeLists.txt)
read -r major minor <<<"$version"
flags=(-std=c++20 -O2 -DUNICODE -D_UNICODE -D_WIN32_WINNT=0x0A00 -DNOMINMAX -Isrc -Ithird_party/minhook/include
       -Ithird_party/vulkan/include -Ithird_party/nvapi -DFLATLINE_VERSION_MAJOR="$major" -DFLATLINE_VERSION_MINOR="$((10#$minor))" -w)
for c in buffer hook trampoline hde/hde64; do
  x86_64-w64-mingw32-gcc -O2 -w -c "third_party/minhook/src/$c.c" -o "$work/$(basename $c).o" || exit 100
done
# No NVIDIA driver under Wine: the driver pacing calls are left out.
cat > "$work/no_nvapi.cpp" <<'CPP'
#include "pacer/nv_sleep.h"
namespace flatline::nvsleep {
void NoteSwapChain(IDXGISwapChain*) {}
void NoteDeviceD3D9(IDirect3DDevice9*) {}
void ForgetD3D9(IUnknown*) {}
void Forget() {}
bool AfterPresent(spikebuster::core::DriverPacingRequest, uint32_t, double, spikebuster::core::DriverPacingState&) { return false; }
bool Active() { return false; }
}
CPP
printf '#include <windows.h>\n#include <intrin.h>\n#define _ReturnAddress() __builtin_return_address(0)\n' > "$work/mingw.h"
x86_64-w64-mingw32-g++ "${flags[@]}" -include "$work/mingw.h" -shared -static -o "$work/FlatlinePacer.dll" \
  src/pacer/{pacer_dll,motion_loop,motion_dxgi,motion_presenter,steady_drawing,motion_vulkan,motion_d3d9,gpu_fence,color_space,sdr_hdr,sdr_hdr_vulkan,dxgi_join}.cpp \
  src/core/{refresh_pacing,steady_motion,strobe_guard,frame_pacer,low_latency,load_cap,driver_pacing,motion,hdr,hdr_fix}.cpp \
  "$work"/{no_nvapi.cpp,buffer.o,hook.o,trampoline.o,hde64.o} -luser32 -luuid -lgdi32 || exit 100
cat > "$work/main.cpp" <<'CPP'
#include <windows.h>
#include <string>
#include "app/motion_test.h"
int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR, int) {
    const std::wstring line = GetCommandLineW();
    if (line.find(L"--loadcap-selftest-run") != std::wstring::npos) return flatline::motiontest::RunLoadCapSelfTestChild(instance, line);
    if (line.find(L"--latency-selftest-run") != std::wstring::npos) return flatline::motiontest::RunLatencySelfTestChild(instance, line);
    return flatline::motiontest::RunLatencySelfTest(line);
}
CPP
x86_64-w64-mingw32-g++ "${flags[@]}" -municode -mwindows -static -o "$work/loadcap_test.exe" \
  "$work/main.cpp" src/app/{motion_test,motion_test_render,themed_dialog}.cpp \
  src/core/{refresh_pacing,strobe_guard,display_strobe,motion,motion_capture_check,osd,hdr,hdr_fix,load_cap,text}.cpp \
  -luser32 -lgdi32 -lshell32 -lole32 -luuid -lcomctl32 -ldwmapi -luxtheme || exit 100

export DISPLAY=${DISPLAY:-:96}
pgrep -f "Xvfb $DISPLAY" >/dev/null || { Xvfb "$DISPLAY" -screen 0 1280x800x24 >/dev/null 2>&1 & sleep 2; }
mkdir -p -m700 /tmp/xdg-wine
timeout 900 env -i PATH=/usr/local/bin:/usr/bin:/bin HOME="$HOME" DISPLAY="$DISPLAY" XDG_RUNTIME_DIR=/tmp/xdg-wine WINEDEBUG=-all \
  ${WINEPREFIX:+WINEPREFIX=$WINEPREFIX} ${VK_INSTANCE_LAYERS:+VK_INSTANCE_LAYERS=$VK_INSTANCE_LAYERS} \
  "$(command -v wine)" "$work/loadcap_test.exe" --latency-selftest "Z:$out" "$apis" >"$out.console.txt" 2>&1
code=$?
cat "$out/results.txt"
grep -q "skipped=" "$out/results.txt" && { echo "FAIL: an API was skipped"; exit 1; }
exit $code
