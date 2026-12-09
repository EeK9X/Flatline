// Flatline core: HDR facts about the game and the display (1.41).
//
// - What a swap chain sends to the display (SDR, scRGB or HDR10), from its
//   pixel format and the color space the game set. A 10-bit buffer is not HDR
//   by itself: many Unreal Engine games draw SDR into 10-bit buffers.
// - HDR tools loaded in the game (RenoDX, Luma, the AutoHDR add-on, Special K),
//   by their file names. Flatline never closes or flags them; it only stays
//   out of their way and warns when two HDR conversions would stack.
// - Windows Auto HDR settings, parsed from their registry text.
// - The RenoDX and Luma mod lists (wiki Markdown tables), and matching a game
//   name against them for the "Find HDR mods" button.
//
// No Windows headers: DXGI values are spelled out as numbers.
#pragma once

#include <cstdint>
#include <optional>
#include <set>
#include <string>
#include <vector>

namespace spikebuster::core {

// DXGI_FORMAT values used here.
constexpr uint32_t kDxgiFormatR16G16B16A16Float = 10;
constexpr uint32_t kDxgiFormatR10G10B10A2Unorm = 24;
// DXGI_COLOR_SPACE_TYPE values used here.
constexpr int32_t kDxgiColorSpaceSrgb = 0;     // RGB_FULL_G22_NONE_P709: SDR.
constexpr int32_t kDxgiColorSpaceScrgb = 1;    // RGB_FULL_G10_NONE_P709: linear, 1.0 = 80 nits.
constexpr int32_t kDxgiColorSpaceHdr10 = 12;   // RGB_FULL_G2084_NONE_P2020: PQ.
constexpr int32_t kColorSpaceUnknown = -1;     // The game set it before Flatline joined, or never.

// What a swap chain sends to the display.
enum class HdrSignal : int32_t {
    Unknown = 0,   // No frame seen yet.
    Sdr = 1,
    Scrgb = 2,     // 16-bit float, linear.
    Hdr10 = 3,     // 10-bit PQ, BT.2020.
};

// The signal for a DXGI swap chain. `colorSpace` is the game's last
// SetColorSpace1 value or kColorSpaceUnknown. A 16-bit float buffer is always
// scRGB (RenoDX can leave the color space at sRGB). A 10-bit buffer is HDR10
// only with the PQ color space; when the color space is unknown it counts as
// HDR10 on an HDR display (Flatline's behavior before 1.41) and the guess is
// reported (HdrSignalGuessed).
HdrSignal DxgiHdrSignal(uint32_t format, int32_t colorSpace, bool hdrDisplay);
bool HdrSignalGuessed(uint32_t format, int32_t colorSpace, bool hdrDisplay);

// Motion clarity's shader encoding for a signal: 0 SDR, 1 scRGB, 2 PQ.
int MotionEncodingFor(HdrSignal signal);

// "SDR", "HDR (scRGB)", "HDR10".
std::wstring HdrSignalLabel(HdrSignal signal);

// HDR tools inside the game.
enum class HdrTool { RenoDx, Luma, AutoHdrAddon, SpecialK };

// A loaded file (lower-case name, no folder) that is one of the tools.
std::optional<HdrTool> HdrToolFromModule(const std::wstring& fileLower);
std::wstring HdrToolName(HdrTool tool);
// True for ReShade add-on files (.addon64, .addon32): a load worth re-reading the module list for.
bool IsReshadeAddonName(const std::wstring& fileLower);

// Windows Auto HDR. `globalSettings` is the DirectXUserGlobalSettings text
// ("SwapEffectUpgradeEnable=1;AutoHDREnable=2097;"); Auto HDR is on when the
// AutoHDREnable value's lowest bit is set. `behaviors` is a per-game
// D3DBehaviors text; "BufferUpgradeOverride=1" forces Auto HDR for that game.
bool AutoHdrGlobalOn(const std::wstring& globalSettings);
bool AutoHdrForcedFor(const std::wstring& behaviors);

// The display Flatline shows the game on.
struct HdrDisplayFacts {
    bool known = false;          // False: no display read yet.
    bool hdrOn = false;          // Windows HDR is on for this display.
    int peakNits = 0;            // From Windows (the calibration when there is one, else the display's own data).
    int fullFrameNits = 0;
    double blackNits = 0;
    int sdrWhiteNits = 0;        // Windows' "SDR content brightness" (0: unknown).
    int calibrated = -1;         // 1: a Windows HDR Calibration profile is set, 0: none, -1: can't tell (Windows 10).
};

// Everything the HDR tab says about the game.
struct HdrGameFacts {
    bool running = false;        // A game is being measured.
    std::wstring name;
    HdrSignal signal = HdrSignal::Unknown;   // From FlatlinePacer.dll, when it runs in the game.
    bool signalGuessed = false;
    std::set<HdrTool> tools;
    bool reshade = false;
    int rtxHdr = -1;             // NVIDIA driver profile: 1 on, 0 off, -1 not an NVIDIA card or can't read.
    bool autoHdrGlobal = false;  // Windows Auto HDR on for all games.
    bool autoHdrForced = false;  // Windows Auto HDR forced on for this game.
};

struct HdrNote {
    std::wstring text;
    bool warning = false;
    bool game = false;   // About the game (shown under Game), else the display.
};

// The notes under the HDR status, warnings first. Nothing is changed by them.
std::vector<HdrNote> HdrNotes(const HdrDisplayFacts& display, const HdrGameFacts& game);

// Summaries for the HDR tab, one fact per line.
std::wstring HdrDisplaySummary(const HdrDisplayFacts& display);
std::wstring HdrGameSummary(const HdrGameFacts& game);

// --- HDR mod lists ------------------------------------------------------------

enum class HdrModSource { RenoDx, Luma };

struct HdrMod {
    HdrModSource source = HdrModSource::RenoDx;
    std::wstring name;       // As listed.
    std::wstring group;      // Section: "" for game mods, "Unreal Engine Extended", "Unity Engine"...
    std::wstring link;       // 1.50: the mod's page (Nexus Mods, the wiki entry), never a direct download; else the list's page.
    bool inProgress = false; // Listed as work in progress.
    std::wstring warning;    // 1.50: the list's note when it warns of online bans or anti-cheat (plain text), else empty.
};

// 1.50: a link from a mod list that Flatline may open: https on GitHub,
// raw.githubusercontent.com, *.github.io or Nexus Mods, no user name or port.
bool IsAllowedModLink(const std::wstring& url);
// A direct file download (a zip, an add-on, a release asset), not a page.
bool IsDownloadLink(const std::wstring& url);

// Rows of the wiki's Markdown tables. Planned and deprecated mods are left out.
// `pageUrl` is used as the link for rows without one.
std::vector<HdrMod> ParseHdrModList(const std::string& markdownUtf8, HdrModSource source, const std::wstring& pageUrl);

// "Final Fantasy VII Remake: Intergrade" -> "finalfantasyviiremakeintergrade":
// lower case, letters and digits only, a leading "the" dropped.
std::wstring HdrModKey(const std::wstring& name);

// Mods whose name matches the game: the same key, or one key starting with the
// other when the shorter has 6 or more characters. Best matches first, at most 6.
std::vector<HdrMod> MatchHdrMods(const std::vector<HdrMod>& mods, const std::vector<std::wstring>& gameNames);

} // namespace spikebuster::core
