// AMD and Intel graphics cards (1.93): what the G-SYNC tab and the report say about them, and the
// decisions behind the two AMD switches of the Experimental build. Pure logic, no Windows headers;
// the driver calls are in core/gpu_apis.h.
#pragma once

#include <string>
#include <vector>

#include "core/gsync.h"

namespace spikebuster::core {

enum class OtherVendor { None, Amd, Intel };

// Intel's names for how hard the driver follows the frame rate (Arc Sync profile). 0: not read.
constexpr int kArcSyncOff = 5;

struct OtherDisplay {
    std::wstring device;        // "\\.\DISPLAY1"; empty where the driver doesn't say (Intel).
    bool supported = false;     // The display and the card can do variable refresh.
    bool on = false;            // It is on now.
    double minHz = 0, maxHz = 0;
    int arcProfile = 0;         // Intel only.
};

struct OtherGpu {
    OtherVendor vendor = OtherVendor::None;
    std::wstring name;
    std::vector<OtherDisplay> displays;
    // Radeon Chill, for the whole card. chillMax 0: not read or not supported.
    bool chillOn = false;
    int chillMin = 0, chillMax = 0;
};

// Tab label: "G-SYNC" means nothing on an AMD or Intel card.
const wchar_t* VrrTabLabel(OtherVendor vendor);

// Where AMD's driver starts and stops showing frames twice. The only published source is AMD's Linux
// driver (amdgpu freesync.c, MIT), so the text calls it an estimate. Zeros: never doubles.
LfcThresholds AmdDoubling(double minHz, double maxHz);

const wchar_t* ArcSyncProfileName(int profile);

std::wstring OtherGpuHint(OtherVendor vendor);
// Card, range, doubling and the steps to change things by hand. `vrrMinHz`: Settings > Display.
std::wstring OtherGpuStatus(const OtherGpu& gpu, int vrrMinHz);
// Lines for the report file.
std::wstring OtherGpuReport(const OtherGpu& gpu);

// Apps that flicker on AMD: FreeSync goes off a moment after a listed app comes to the front and back
// on a little later than it leaves, so quick switches between windows don't blank the screen.
// Milliseconds to wait, 0 when nothing has to change. `offOn`: display FreeSync is off on now (empty:
// none); `wanted`: display it should be off on (empty: none).
constexpr unsigned kFreeSyncOffDelayMs = 700;
constexpr unsigned kFreeSyncOnDelayMs = 3000;
unsigned FreeSyncSwitchDelay(const std::wstring& offOn, const std::wstring& wanted);

}  // namespace spikebuster::core
