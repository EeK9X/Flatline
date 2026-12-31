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

// 1.58: who made the HDR picture a DXGI swap chain sends (PacerBlock::hdrMadeBy).
// Flatline's own SDR to HDR and Phosphor's HDR output turn an SDR game's swap
// chain into scRGB; Phosphor shows the game its old 8-bit format, so its
// conversion is found by the key it puts on the swap chain.
enum class HdrMadeBy : int32_t {
    Game = 0,       // The game itself, a mod inside it (RenoDX, Luma), or SDR.
    Flatline = 1,   // Flatline's Make this game HDR.
    Phosphor = 2,   // Phosphor's HDR switch.
};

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
    bool hdrSupported = false;   // Windows can turn HDR on for it.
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
    HdrMadeBy madeBy = HdrMadeBy::Game;      // 1.58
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

// 1.58: what "Fix this game's HDR" says when it has nothing of the game's own
// to fix: HDR that Flatline's Make this game HDR or Phosphor made (already
// fitted to the display), SDR that Windows Auto HDR or RTX HDR converts after
// the game (out of any app's reach), or plain SDR.
std::wstring HdrFixIdleText(const HdrGameFacts& game);

// 2.19: whether "Fix this game's HDR" can be turned on: for HDR of the game's own or from a mod. Where that isn't known
// yet it can, as only Flatline's part in the game can tell. `note`: why not.
struct HdrFixOffer {
    bool enabled = false;
    std::wstring note;
};
HdrFixOffer HdrFixOfferFor(const HdrDisplayFacts& display, const HdrGameFacts& game, bool madeHdr);   // madeHdr: Make this game HDR is on.

// Summaries for the HDR tab, one fact per line.
std::wstring HdrDisplaySummary(const HdrDisplayFacts& display);

// The Windows HDR switch on the HDR tab (2.11). Flatline changes Windows HDR only on a click here.
struct HdrSwitch {
    bool on = false;
    bool enabled = false;        // Gray where there is nothing to switch, and while Phosphor needs HDR on.
    std::wstring note;           // Why it's gray, or empty.
};
HdrSwitch HdrSwitchFor(const HdrDisplayFacts& display, bool phosphorHdr);
// Its output and HDR tools; empty with no game.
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
// other when the shorter has 6 or more characters and is not a single short word
// (1.58: "Content" matched "Content Warning"). Best matches first, at most 6.
std::vector<HdrMod> MatchHdrMods(const std::vector<HdrMod>& mods, const std::vector<std::wstring>& gameNames);

// 1.58: names to look a game up by from its exe's full path (backslashes or
// slashes): the folder under a games library (steamapps\common, XboxGames,
// Epic Games, GOG Games...) and the exe's own folder, unless it's a generic one
// (Binaries, Win64, Content...). Not the exe's file name (the caller adds it).
std::vector<std::wstring> HdrGameNamesFromPath(const std::wstring& exePath);

// 1.58: the engine a game is made with, from its exe name and the names
// (any case) of the files and folders next to the exe.
enum class GameEngine { Unknown, Unity, Unreal };
GameEngine DetectGameEngine(const std::wstring& exeName, const std::vector<std::wstring>& siblings);

// 1.58: RenoDX's mod for every game of an engine (Unity, Unreal), for games no
// list names. Empty for Unknown. Links go to the list's section.
std::vector<HdrMod> EngineHdrMods(GameEngine engine);

// 2.21: a graphics card's Vulkan or OpenGL driver, by file name. NVIDIA's shows games through a DXGI swap chain of its own,
// which holds a finished picture, no game's Direct3D: SDR to HDR leaves it alone.
bool IsVulkanOrOpenGlDriver(std::wstring_view fileName);

} // namespace spikebuster::core
