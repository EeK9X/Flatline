// G-SYNC / VRR driver tweaks: the model behind the G-SYNC tab.
//
// The NVIDIA display driver reads a set of undocumented DWORD values from the
// graphics adapter's driver registry key when the driver starts. A few of them
// decide when G-SYNC starts frame doubling (LFC) and how the driver evens out
// uneven frame times. Their names, defaults and meaning come from the public
// research by Orbmu2k (NvidiaGsyncTweaks, docs/DRIVER-ANALYSIS.md, driver
// 621.12) and u/PykeFeed (r/OLED_Gaming). This file is Flatline's own
// implementation; no code from that project is used.
//
// Pure logic only (no Windows headers): the catalog of values Flatline offers,
// and a model of the driver's LFC multiplier choice, so Flatline can say what
// the panel does at a given frame rate and count real LFC switches.
#pragma once

#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace spikebuster::core {

// vrrFrameSplitBehavior: bits 0-7 stickiness (% of the distance of the multiplier
// already in use; 85 = 15% bonus), bit 16 lowest-fit, bit 17 no stickiness.
constexpr uint32_t kFrameSplitDefault = 0x80000055;
constexpr uint32_t kFrameSplitLowest = 0x80010055;   // The community fix: stay at 1x down to the VRR minimum.
constexpr uint32_t kFrameSplitLowestBit = 0x10000;
constexpr uint32_t kFrameSplitNoStickyBit = 0x20000;

// One choice in a tweak's list. No value: the driver's own default (the
// registry value is removed).
struct GsyncChoice {
    const wchar_t* label;
    std::optional<uint32_t> value;
};

enum class GsyncTweakId { FrameDoubling, Smoothing, SmoothingMax, SmoothingStrength, CursorRate };
constexpr int kGsyncTweakCount = 5;

struct GsyncTweak {
    GsyncTweakId id;
    const wchar_t* valueName;     // Registry value in the adapter's driver key.
    uint32_t driverDefault;       // What the driver uses when the value is absent.
    const wchar_t* label;         // Settings label.
    const wchar_t* tip;           // Tooltip: what it does, in plain words.
    std::vector<GsyncChoice> choices;   // [0] is always the driver default.
};

const std::array<GsyncTweak, kGsyncTweakCount>& GsyncTweaks();
const GsyncTweak& GsyncTweakFor(GsyncTweakId id);
// One of the values above: undo changes no other, whatever its backup file says.
bool IsGsyncTweakValue(const std::wstring& valueName);

// Values another tool may have changed. Flatline never writes them; the report
// lists them when they are set, because some cause flicker (VRRAlwaysOn).
struct GsyncWatched {
    const wchar_t* valueName;
    uint32_t driverDefault;
    const wchar_t* meaning;
};
const std::vector<GsyncWatched>& GsyncWatchedValues();

// Version of the choice lists above. Raise it when a choice is inserted, and
// teach GsyncUpgradeSavedChoice to move older saved indexes along.
constexpr int kGsyncListVersion = 2;
// A choice index saved under list version `listVersion` (1 = before the key existed),
// as an index into today's list.
int GsyncUpgradeSavedChoice(GsyncTweakId id, int saved, int listVersion);

// The choice index whose value equals `registry` (no value = absent). -1 when
// the registry holds a value that is not in the list (set by another tool).
int GsyncChoiceFor(const GsyncTweak& tweak, const std::optional<uint32_t>& registry);
// The value the driver ends up using.
uint32_t GsyncEffective(const GsyncTweak& tweak, const std::optional<uint32_t>& registry);

// --- LFC model -------------------------------------------------------------
// The driver splits a frame time T into n equal parts (n = 1, 2, 3 ...). Only
// n with T/n inside [1/maxHz, 1/vrrMinHz] can be used. Default policy: the n
// whose T/n is closest to the middle of that window, the multiplier already in
// use getting a bonus (stickiness). Lowest-fit: the smallest n that fits.

// Multiplier for frame time `frameMs`, `current` being the one in use.
int LfcChoose(double frameMs, int current, double minFrameMs, double maxFrameMs, uint32_t frameSplit);

struct LfcThresholds {
    double onFps = 0;    // Below this (coming from 1x) the driver starts doubling.
    double offFps = 0;   // Above this (coming from 2x) it stops again.
};
// Where doubling starts and stops on a display running at `maxHz` with VRR
// down to `vrrMinHz`. Zeros when the range is unusable.
LfcThresholds LfcDoubling(double maxHz, double vrrMinHz, uint32_t frameSplit);

// Multiplier for a steady frame rate, starting from 1x.
int LfcMultiplierAt(double fps, double maxHz, double vrrMinHz, uint32_t frameSplit);

// A cap that makes the driver double frames, or sits where it can switch
// between 1x and 2x, under the default policy but not with lowest-fit.
// Returns an empty string when the cap is fine.
std::wstring LfcCapAdvice(double capFps, double maxHz, double vrrMinHz, uint32_t frameSplit);

// --- Vulkan/OpenGL present method (1.53) ------------------------------------
// The NVIDIA Control Panel's global "Vulkan/OpenGL present method"
// (OGL_CPL_PREFER_DXPRESENT). Layered presents Vulkan and OpenGL games through a
// DXGI swap chain, as DirectX games present.
enum class PresentMethod { Native = 0, Layered = 1, Auto = 2 };

// The Control Panel's name for a driver value; "Unknown" for others.
const wchar_t* PresentMethodName(int value);
// Status line for the G-SYNC tab: the value now, and the suggestion unless it is
// already Prefer layered. value < 0: not read (no NVIDIA driver or no answer).
// Frame doubling's tooltip: where it starts on this display. `split`: the driver's value now.
std::wstring FrameDoublingTip(double hz, double minHz, uint32_t split);
std::wstring PresentMethodStatus(int value);   // Empty where the switch says it all.
// Why Prefer layered is the better choice, for the tooltip.
const wchar_t* PresentMethodTip();

// Formats 52.5 -> L"52.5", 48.0 -> L"48".
std::wstring FormatFps(double fps);

} // namespace spikebuster::core
