// SpikeBuster core: the in-game overlay's items and its frame-time graph data.
//
// Every overlay item can be shown or hidden on its own (Overlay tab). The set
// is stored as a bit mask in settings.ini. No Windows headers.
#pragma once

#include <array>
#include <cstdint>
#include <string>
#include <vector>

namespace spikebuster::core {

enum class OsdItem : int {
    Fps = 0, Low1, FrameTime, Graph, Cap, Flatness, Flicker, Path,
    Display, Present, Render, Output, Upscaler, Client, Game, Warnings, Notices,
    // 1.4: GPU and CPU statistics (new bits, so saved masks keep their meaning).
    GpuUsage, GpuTemp, GpuClock, GpuFan, GpuPower, GpuVoltage, Vram, MemClock,
    CpuUsage, CpuClock, Ram,
    // 1.7: system clock.
    Clock,
    // 1.8: the busiest CPU core, split out of the CPU usage row.
    CpuMaxCore,
    // 1.10: CPU temperature from the ACPI thermal zone.
    CpuTemp,
    // 1.19: latency (PC latency, input to photon or render latency, whichever is measured).
    Latency,
    // 1.22: the mask is 64 bits. The game's graphics API (DX12, Vulkan, ...) and its own RAM.
    Api, GameRam,
    // 1.63: the game's motion clarity mode, its frame rate and whether it shows. Only there while a mode is picked for the game.
    Motion,
    // 2.02: the frames the game drew itself and the ones frame generation added, as two rows.
    // Only there in games where something can generate frames (core/frame_gen.h).
    RealFps,
    // What paces the game under Flatline's limiter (Smooth, Low latency, NVIDIA), and whether Auto picked it.
    Pacing,
    Count
};

constexpr int kOsdItemCount = static_cast<int>(OsdItem::Count);

// 1.84: whether the overlay window is put back on top of the game. Once a second it
// was raised even when nothing covered it: EeK's report with the overlay on had about
// one slip a second in motion clarity's window under it (1,304 in 545 s, 3 with the
// overlay off), as each raise reorders the windows over a picture going straight to
// the display. Now only when moved, just shown, or when another window covers it.
constexpr bool OsdNeedsRaise(bool moved, bool visible, bool onTop, uint64_t sinceRaiseMs) {
    return moved || !visible || (!onTop && sinceRaiseMs >= 1000);
}

// Checkbox labels on the Overlay tab, in overlay order.
const wchar_t* OsdItemName(OsdItem item);
// 2.24, Experimental: the temperature comes from a monitoring tool (core/cpu_temp.h) instead of Windows' ACPI zone.
inline constexpr wchar_t kOsdCpuTempToolName[] = L"CPU temperature", kOsdCpuTempToolLabel[] = L"TEMP";
// Short label drawn in the overlay ("FPS", "1% LOW", ...); empty for the graph.
const wchar_t* OsdItemLabel(OsdItem item);

// The item set as a bit mask: 32 bits up to 1.21, 64 bits since 1.22 (old masks keep their meaning).
using OsdMask = uint64_t;
constexpr OsdMask OsdBit(OsdItem item) { return OsdMask{1} << static_cast<int>(item); }
static_assert(kOsdItemCount <= 64, "the item mask is 64 bits");
constexpr OsdMask kOsdAllItems = kOsdItemCount == 64 ? ~OsdMask{0} : (OsdMask{1} << kOsdItemCount) - 1;
// Presets on the Overlay tab. A preset is selected when the items match it exactly.
enum class OsdPreset { FpsOnly, Standard, Detailed };
constexpr int kOsdPresetCount = 3;
const wchar_t* OsdPresetName(OsdPreset preset);
// FPS only: the FPS counter.
constexpr OsdMask kOsdPresetFpsOnly = OsdBit(OsdItem::Fps);
// Standard (the default): FPS, 1% low, frame time, graph, warnings and report notices. Never the cap.
constexpr OsdMask kOsdPresetStandard = OsdBit(OsdItem::Fps) | OsdBit(OsdItem::Low1) | OsdBit(OsdItem::FrameTime) |
    OsdBit(OsdItem::Graph) | OsdBit(OsdItem::Warnings) | OsdBit(OsdItem::Notices) | OsdBit(OsdItem::Motion);
// Detailed: Standard plus latency, GPU, CPU, RAM and the clock (never the power and voltage readings).
constexpr OsdMask kOsdPresetDetailed = kOsdPresetStandard | OsdBit(OsdItem::GpuUsage) | OsdBit(OsdItem::GpuTemp) |
    OsdBit(OsdItem::GpuClock) | OsdBit(OsdItem::Vram) | OsdBit(OsdItem::CpuUsage) | OsdBit(OsdItem::CpuClock) |
    OsdBit(OsdItem::Ram) | OsdBit(OsdItem::Clock) | OsdBit(OsdItem::CpuMaxCore) | OsdBit(OsdItem::Latency);
OsdMask OsdPresetMask(OsdPreset preset);
// Overlay style slot for an item set: 0 FPS only, 1 Standard, 2 Detailed, 3 Custom
// (any other set). Each slot keeps its own text size, background and layout.
constexpr int kOsdStyleSlotCount = 4;
int OsdStyleSlot(OsdMask mask);
constexpr OsdMask kOsdDefaultItems = kOsdPresetStandard;

inline bool OsdShows(OsdMask mask, OsdItem item) { return (mask & OsdBit(item)) != 0; }

// GPU readings that come from the NVIDIA driver, and the subset that can make the
// driver stall on some systems (power and voltage, the MSI Afterburner "power" issue).
constexpr OsdMask kOsdGpuItems = OsdBit(OsdItem::GpuUsage) | OsdBit(OsdItem::GpuTemp) | OsdBit(OsdItem::GpuClock) |
    OsdBit(OsdItem::GpuFan) | OsdBit(OsdItem::GpuPower) | OsdBit(OsdItem::GpuVoltage) | OsdBit(OsdItem::Vram) | OsdBit(OsdItem::MemClock);
constexpr OsdMask kOsdRiskyItems = OsdBit(OsdItem::GpuPower) | OsdBit(OsdItem::GpuVoltage);
constexpr OsdMask kOsdCpuItems = OsdBit(OsdItem::CpuUsage) | OsdBit(OsdItem::CpuMaxCore) | OsdBit(OsdItem::CpuTemp) | OsdBit(OsdItem::CpuClock) | OsdBit(OsdItem::Ram) |
    OsdBit(OsdItem::GameRam);

// settings.ini stores the mask with a version. 1 (1.7 and older): CPU usage also
// showed the busiest core, so a version-1 mask with CPU usage gains Busiest core.
// 2 (1.21 and older): Detailed had no latency, so the old Detailed set stays Detailed.
// 3 (1.61 and older): no Motion clarity row. Every saved set but FPS only gains it
// (the row is only there while a mode is picked for the game), so Standard and
// Detailed stay on their preset and the row shows without a visit to the Overlay tab.
constexpr int kOsdMaskVersion = 4;
OsdMask MigrateOsdMask(OsdMask mask, int version);
// The Motion clarity item follows the rest of the set: on with anything but FPS
// only or nothing. For sets saved before the item existed, and for a build whose
// Overlay tab doesn't offer the item (Stable), so the presets match in both builds.
OsdMask OsdTieMotion(OsdMask mask);

// Groups on the Overlay tab, each in display order. The overlay draws the same
// groups (GAME, GPU, CPU, FRAMES with titles; time and notices without).
enum class OsdGroup { Frames, Gpu, Cpu, Game, Status };
constexpr int kOsdGroupCount = 5;

// Group order, top to bottom, on the overlay and the Overlay tab (the user can drag
// groups). Default: status and time, game, GPU, CPU, frames.
inline constexpr std::array<OsdGroup, kOsdGroupCount> kOsdDefaultGroupOrder{OsdGroup::Status, OsdGroup::Game, OsdGroup::Gpu, OsdGroup::Cpu, OsdGroup::Frames};
std::array<OsdGroup, kOsdGroupCount> ParseOsdGroupOrder(const std::wstring& text);
std::wstring FormatOsdGroupOrder(const std::array<OsdGroup, kOsdGroupCount>& order);
const wchar_t* OsdGroupName(OsdGroup group);
// `motion` false: without the Motion clarity item (a build that doesn't offer it).
std::vector<OsdItem> OsdGroupItems(OsdGroup group, bool motion = true);
// The items a group's "All" check box turns on (GPU: all but power and voltage).
OsdMask OsdGroupAllMask(OsdGroup group, bool motion = true);

// One graph column: the longest frame time that fell into it (so a spike is never
// averaged away), or a negative value when no frame did.
struct GraphSample {
    double ageSeconds = 0;   // 0 = newest.
    double ms = 0;
};
std::vector<double> MaxPerColumn(const std::vector<GraphSample>& samples, double spanSeconds, int columns);

// The samples (oldest first) that are stutters: the Analyzer's spike rule, against the frames just before each one.
// So a game running steadily below its cap has none.
std::vector<GraphSample> StutterSamples(const std::vector<GraphSample>& samples);

// The graph's target: the cap's frame time, or the median frame time without a cap.
double GraphTargetMs(int capFps, double medianMs);
// Top of the graph: twice the target, or twice the median when the game runs below its cap.
// Over 400 fps, higher: a frame counts as a stutter from 2 ms late, and that has to fit.
double GraphTopMs(int capFps, double medianMs);

// Short device names for the two-column overlay's titles:
// "NVIDIA GeForce RTX 4090" -> "RTX 4090", "AMD Ryzen 7 9800X3D 8-Core Processor" -> "R7 9800X3D",
// "Intel(R) Core(TM) i9-14900K" -> "i9-14900K". Empty in, empty out.
std::wstring ShortGpuName(const std::wstring& name);
std::wstring ShortCpuName(const std::wstring& name);

// 1.22: GPU and CPU group titles. Automatic is the style's own choice (Classic one
// column: "GPU"; two columns: the model; Tiles: both).
enum class OsdHwTitle { Automatic = 0, Type, TypeAndModel, Model };
constexpr int kOsdHwTitleCount = 4;
const wchar_t* OsdHwTitleName(OsdHwTitle title);
// The title for `type` ("GPU" or "CPU") and the short model name (may be empty).
std::wstring OsdHwTitleText(OsdHwTitle title, const std::wstring& type, const std::wstring& model, bool automaticShowsModel, bool automaticShowsType);
// Vendor of a GPU or CPU name, for the brand-colored titles: NVIDIA green, AMD red, Intel blue.
enum class HwVendor { Unknown, Nvidia, Amd, Intel };
HwVendor HwVendorOf(const std::wstring& name);
uint32_t HwVendorColor(HwVendor vendor);   // 0xRRGGBB, readable on the overlay's dark cards; 0 for Unknown.

// 1.22: each group's text size, as a percentage of the overlay's text size.
constexpr int kOsdGroupScaleMin = 60, kOsdGroupScaleMax = 200, kOsdGroupScaleStep = 10, kOsdGroupScaleDefault = 100;

// --- 1.15: ideas from CapFrameX 1.9.2 (MIT, https://github.com/CXWorld/CapFrameX) ---

// Overlay style. Classic is the 1.14 overlay, unchanged (one or two columns of rows).
// Tiles puts each reading on a tile of its own, with an accent color per theme.
enum class OsdDesign { Classic = 0, Tiles = 1 };
constexpr int kOsdDesignCount = 2;

// Tile color themes. Accent colors as 0xRRGGBB.
// 1.22: OLED black: pure black tiles and cards (no gray), so an OLED panel's pixels
// behind them stay off.
enum class OsdTheme { Flatline = 0, GeForce, Radeon, Ice, Mono, OledBlack };
constexpr int kOsdThemeCount = 6;
const wchar_t* OsdThemeName(OsdTheme theme);
uint32_t OsdThemeAccent(OsdTheme theme);
// Whether the theme's tiles and cards are pure black.
constexpr bool OsdThemeIsBlack(OsdTheme theme) { return theme == OsdTheme::OledBlack; }
// `base` blended toward `accent` by `percent` (0..100), both 0xRRGGBB.
uint32_t BlendRgb(uint32_t base, uint32_t accent, int percent);

// How often the overlay redraws while a game runs. Each redraw is a present that
// the compositor adds to the game's GPU work: CapFrameX measured about 0.3 to 0.8 ms
// per overlay present on a GPU-bound game. Fewer redraws, flatter frame times.
// Index 0..3: 10, 5, 2 or 1 redraws a second; the value is the analyzer ticks
// (100 ms) between redraws.
constexpr int kOsdRateCount = 4;
int OsdRateTicks(int rateIndex);
const wchar_t* OsdRateName(int rateIndex);

// OLED pixel orbit (CapFrameX OsdPixelOrbit, MIT): the overlay moves one pixel per
// interval along a serpentine walk over a (radius + 1)^2 square, so static text never
// stays on the same subpixels. Offsets are never negative and point away from the
// anchored edge, so the margin stays the minimum distance to the screen edge.
struct PixelOffset { int x = 0, y = 0; };
constexpr int kOrbitDefaultSeconds = 180, kOrbitDefaultRadius = 6;
PixelOffset PixelOrbitOffset(int intervalSeconds, int radius, uint64_t timeMs);

} // namespace spikebuster::core
