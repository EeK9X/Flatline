# Builds FlatlinePacer.dll from this checkout with MinGW, for the tools that run it under Wine. Sourced from the
# repository's folder: source tools/wine-pacer-dll.sh <folder> [32]. Leaves the compiler in `mingw` and its flags in `flags`.
pacer_work=$1
mingw=x86_64-w64-mingw32 hde=hde64
[ "${2:-}" = 32 ] && mingw=i686-w64-mingw32 hde=hde32
version=$(sed -nE 's/^project\(Flatline VERSION ([0-9]+)\.([0-9]+).*/\1 \2/p' CMakeLists.txt)
read -r major minor <<<"$version"
flags=(-std=c++20 -O2 -DUNICODE -D_UNICODE -D_WIN32_WINNT=0x0A00 -DNOMINMAX -Isrc -Ithird_party/minhook/include
       -Ithird_party/vulkan/include -Ithird_party/nvapi -DFLATLINE_VERSION_MAJOR="$major" -DFLATLINE_VERSION_MINOR="$((10#$minor))" -w)
for c in buffer hook trampoline hde/$hde; do
  $mingw-gcc -O2 -w -c "third_party/minhook/src/$c.c" -o "$pacer_work/$(basename $c).o" || return 100
done
# NVAPI needs MSVC, and there is no NVIDIA driver under Wine: in Direct3D the driver is never there.
cat > "$pacer_work/no_nvapi.cpp" <<'CPP'
#include "pacer/nv_sleep_nvapi.h"
namespace flatline::nvsleep::nvapi {
bool Ready() { return false; }
bool SetMode(IUnknown*, bool, uint32_t) { return false; }
bool GameSleeps(IUnknown*) { return false; }
void Sleep(IUnknown*) {}
}
CPP
printf '#include <windows.h>\n#include <intrin.h>\n#define _ReturnAddress() __builtin_return_address(0)\n' > "$pacer_work/mingw.h"
$mingw-g++ "${flags[@]}" -include "$pacer_work/mingw.h" -shared -static -o "$pacer_work/FlatlinePacer.dll" \
  src/pacer/{pacer_dll,motion_loop,motion_dxgi,motion_presenter,steady_drawing,split_marks,motion_vulkan,motion_grab_vulkan,motion_d3d9,gpu_fence,color_space,sdr_hdr,sdr_hdr_vulkan,sdr_hdr_screen,dxgi_join,display_clock,present_mode,whole_frames,nv_sleep,nv_sleep_vulkan}.cpp \
  src/core/{refresh_pacing,steady_motion,strobe_guard,frame_pacer,low_latency,load_cap,tear_hide,driver_pacing,motion,hdr,hdr_fix}.cpp \
  "$pacer_work"/{no_nvapi.cpp,buffer.o,hook.o,trampoline.o,$hde.o} -luser32 -luuid -lgdi32 || return 100
