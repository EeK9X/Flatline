#include <windows.h>
#include <windowsx.h>
#include <dwmapi.h>
#include <shellscalingapi.h>
#include <commctrl.h>
#include <shellapi.h>
#include <commdlg.h>
#include <uxtheme.h>
#include <shlobj.h>
#include <shobjidl.h>
#include <taskschd.h>
#include <tlhelp32.h>
#include <psapi.h>
#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cwchar>
#include <cwctype>
#include <deque>
#include <filesystem>
#include <functional>
#include <fstream>
#include <map>
#include <ctime>
#include <memory>
#include <set>
#include <sstream>
#include <string>
#include <thread>
#include <tuple>
#include <vector>
#include "ui_face.h"
#include "integrations.h"
#include "version.h"
#include "presentation_etw.h"
#include "reflex_scan.h"
#include "phosphor_status.h"
#include "themed_dialog.h"
#include "nvidia_drs.h"
#include "nvidia_vrr.h"
#include "other_gpu_driver.h"
#include "display_mode.h"
#include "game_start_watch.h"
#include "hdr_display.h"
#include "motion_test.h"
#include "pacer_host.h"
#include "resource.h"
#include "sensors.h"
#include "updater.h"
#include "overlay_block.h"
#include "background_apps.h"
#include "../core/frame_analysis.h"
#include "../core/frame_gen.h"
#include "../core/game_filter.h"
#include "../core/game_join.h"
#include "../core/ingame_keys.h"
#include "../core/gsync.h"
#include "../core/guide.h"
#include "../core/hdr.h"
#include "../core/text_size.h"
#include "../core/own_files.h"
#include "../core/safe_paths.h"
#include "../core/settings_file.h"
#include "../core/test_switches.h"
#include "../core/feedback.h"
#include "../core/hdr_fix.h"
#include "../core/sdr_hdr.h"
#include "../core/reshade_preset.h"
#include "../core/latency.h"
#include "../core/limiter_store.h"
#include "../core/anticheat.h"
#include "../core/display_strobe.h"
#include "../core/dashes.h"
#include "../core/motion.h"
#include "../core/moved_settings.h"
#include "../core/osd.h"
#include "../core/shortcut_defaults.h"
#include "../core/overlays.h"
#include "../core/presentation.h"
#include "../core/reflex.h"
#include "../core/text.h"
#include "../core/session_compare.h"
#include "../core/upscaler.h"

#pragma comment(linker, "\"/manifestdependency:type='win32' name='Microsoft.Windows.Common-Controls' version='6.0.0.0' processorArchitecture='*' publicKeyToken='6595b64144ccf1df' language='*'\"")

namespace {

namespace core = spikebuster::core;
using core::Lower;
using core::OsdItem;
using core::PresentationGrade;
using core::PresentationGradeName;
using core::ShortPresentationModel;
using core::SplitList;
using core::Trim;

constexpr wchar_t kAppName[] = L"Flatline";
// 1.48: the Experimental build (EXPERIMENTAL.md). Experimental features show only when this
// is true; their undo code is in both builds, so Stable can always turn them back.
constexpr bool kExperimentalBuild = FLATLINE_EXPERIMENTAL_BUILD != 0;
constexpr UINT_PTR kSampleTimer = 1;
constexpr int kIdCheckOverlays = 1190;   // Overview: Check overlays button.
constexpr UINT_PTR kAnalyzerTimer = 2;
constexpr UINT_PTR kReportMessageTimer = 3;
constexpr UINT_PTR kCapCommitTimer = 4;    // Manual cap slider: write to the driver once the value settles.
constexpr UINT_PTR kSaveTimer = 5;         // settings.ini: one write after a burst of slider changes.
constexpr UINT_PTR kToastTimer = 6;        // 1.21: the overlay's short message ends.
constexpr UINT_PTR kAutoCheckTimer = 8;    // 1.79: one shot after start: the once-a-day update check (7 is kOverlayBlockTimer).
constexpr UINT_PTR kUpdateLineTimer = 10;  // 2.11: the update line on the Overview shows the version again.
constexpr UINT_PTR kFreeSyncTimer = 9;     // 1.93: one shot after an app that flickers comes to the front or leaves it (AMD).
constexpr UINT kAnalyzerTickMs = 100;     // Frames arrive every tick (the ETW buffers are flushed each time).
constexpr int kTicksPerValueUpdate = 2;    // FPS and frame time: 5 updates a second, over the last 0.5 s.
constexpr int kTicksPerSecond = 10;
constexpr double kFastWindowSeconds = 0.5;
constexpr UINT kActiveSampleMs = 500;
constexpr UINT kIdleSampleMs = 2000;
constexpr double kLiveWindowSeconds = 10.0;
constexpr int kUiFontTenths = 105;         // App text: 10.5 pt = 14 px at 100% (Windows 11 body text); captions 12 px, headings 16-20 px.
constexpr int kOverviewTab = 0, kOverlayTab = 1, kAnalyzerTab = 2, kGsyncTab = 3, kMotionTab = 4, kHdrTab = 5, kSettingsTab = 6, kTabCount = 7;
constexpr int kHotkeyId = 0x5249;            // Alt+F (1.63; before: Ctrl+Alt+R): the overlay, held only while a game is in front.
constexpr int kDiagnosticsHotkeyId = 0x5250; // Ctrl+Alt+D
constexpr int kNotGameHotkeyId = 0x5251;     // Ctrl+Alt+N (1.21)
constexpr int kInGameKeyIdFirst = 0x5253;    // 1.81: cap up, cap down, cap on and off, pacing (0x5253-0x5256), held only while a game is in front.
constexpr int kMotionHotkeyId = 0x5252;      // Alt+M (1.63; before: Ctrl+Alt+M): motion clarity on and off in the game, held only while a game is in front.
constexpr UINT kTrayMessage = WM_APP + 1;
constexpr UINT kForegroundChangedMessage = WM_APP + 2;
constexpr UINT kDrsResultMessage = WM_APP + 4;  // NVIDIA driver worker finished a request.
constexpr UINT kGameStartMessage = WM_APP + 9;  // A program started (game_start_watch.h); wParam: process id.
constexpr UINT kStartupPlaceMessage = WM_APP + 14;  // The window opened: OfferStartupMove (1.94).
constexpr UINT kReflexScanMessage = WM_APP + 10;  // The game's files have been read for Reflex (reflex_scan.h); wParam: process id.
constexpr UINT kTrayId = 1;

// Control ids, by page.
enum : int {
    kIdTabFirst = 1001,                  // 1001..1007
    kIdPageFirst = 1011,                 // 1011..1017
    // Overview
    kIdGameName = 1100, kIdLiveBadge, kIdPause, kIdTiles, kIdSparkline, kIdShowOverlay, kIdExport,
    kIdLimiterLabel, kIdCapLabel, kIdCapSlider, kIdCapReadout, kIdLimiterStatus, kIdCapEdit,
    kIdModeFirst = 1120,                 // Off, NVIDIA, Manual
    kIdEngineLabel = 1124,
    kIdEngineFirst = 1125,               // Flatline (live), Driver, Game (1125-1127)
    kIdNotGame = 1128,                   // 1.21: "Not a game" beside the game name.
    // Overlay
    kIdCornerLabel = 1200, kIdMarginLabel, kIdMarginSlider, kIdMarginReadout, kIdTextLabel, kIdTextSlider, kIdTextReadout,
    kIdBgLabel, kIdBgSlider, kIdBgReadout, kIdSpanLabel, kIdItemsHeader, kIdResetItems,
    kIdCornerFirst = 1220,               // TL, TR, BL, BR
    kIdLayoutLabel = 1225, kIdLayoutFirst = 1226,   // One column, Two columns
    kIdSpanFirst = 1230,                 // 5 s, 10 s, 20 s
    kIdStyleHeader = 1233, kIdFpsSizeLabel = 1234, kIdFpsSizeFirst = 1235,   // Regular, Large
    kIdCompactRows = 1237, kIdTooTall = 1238,
    // 1.15: style, tile colors, update rate, OLED pixel shift.
    kIdDesignLabel = 1600, kIdDesignFirst = 1601,   // Classic, Tiles
    kIdTileThemeLabel = 1603, kIdTileTheme = 1604,
    kIdRateLabel = 1605, kIdRateFirst = 1606,       // 10/s, 5/s, 2/s, 1/s
    kIdRateHint = 1610, kIdOledShift = 1611,
    kIdStorageInfo = 1612, kIdRestoreSettings = 1613, kIdUninstall = 1614, kIdSettingsCopyLabel = 1615, kIdSettingsCopy = 1616,
    kIdItemFirst = 1240,                 // One per OsdItem (up to 40: 1240-1279)
    kIdGroupFirst = 1280,                // Frames, GPU, CPU, Game and display, Notices and time
    kIdPresetFirst = 1285,               // FPS only, Standard, Detailed
    kIdGroupAllFirst = 1290,             // "All" per group
    kIdGroupLineFirst = 1295,            // Divider above each group
    kIdGroupGripFirst = 1500,            // Drag handle of each group
    // Analyzer
    kIdAnalyzerStatus = 1300, kIdAnalyzerGraph, kIdAnalyzerStats, kIdVerify, kIdExportCsv, kIdSessionLog, kIdNewSession,
    kIdPresentationHeader, kIdPresentationGrade, kIdPresentationSummary,
    kIdPresentationLabelFirst = 1320, kIdPresentationValueFirst = 1330,
    // Analyzer > Latency (1.19).
    kIdLatencyHeader = 1340, kIdLatencyInput, kIdLatencyTable, kIdLatencyHint, kIdLatencyBefore, kIdLatencyAfter, kIdLatencyClear,
    // Settings
    kIdThemeLabel = 1400, kIdCloseToTray, kIdHotkeyLabel, kIdHotkey, kIdReportHotkeyLabel, kIdReportHotkey,
    kIdReportActionLabel, kIdReportAction, kIdVrrLabel, kIdVrrSlider, kIdVrrReadout, kIdVrrHint,
    kIdRenderScaleLabel, kIdRenderScale, kIdExclusionsLabel, kIdExclusions, kIdBrowseExe,
    kIdReportFolderLabel, kIdReportFolder, kIdReportBrowse, kIdReportOpen, kIdReportDelete,
    kIdDriverHint, kIdRemoveCaps, kIdOpenProfiles, kIdCapNewGames, kIdGpuCut, kIdStartWithWindows,
    kIdPowerYellowLabel, kIdPowerYellow, kIdPowerRedLabel, kIdPowerRed, kIdPowerAlertLabel, kIdPowerAlert, kIdPowerSound, kIdPowerCapGuard, kIdPowerCapFps, kIdPowerClose, kIdPowerHint, kIdPowerCapAfter, kIdPowerOverlayAlert, kIdPowerAlertAfter, kIdPowerAlertDelay, kIdPowerCapDelay, kIdPowerCloseAfter, kIdPowerCloseDelay, kIdPowerCountdownLabel, kIdPowerCountdown,
    kIdSectionFirst = 1450,              // General .. Driver
    kIdThemeFirst = 1460,                // Dark, Light, Match Windows
    kIdPacingLabel = 1470,
    kIdPacingFirst = 1475,               // Smooth, Low latency, NVIDIA (2.11, NVIDIA PCs only)
    // G-SYNC tab
    kIdGsyncHint = 1620, kIdGsyncStatus, kIdGsyncRestart, kIdGsyncApplyAgain, kIdGsyncDefaults,
    kIdGsyncLabelFirst = 1630,           // One label and one list per core::GsyncTweaks entry.
    kIdGsyncComboFirst = 1640,
    // Settings > About. The update link and its line are at the bottom of the Overview since 2.11.
    kIdAboutText = 1650, kIdUpdateLink, kIdAboutLicense, kIdUpdateLine, kIdAboutRetired1, kIdAboutRetired2,
    kIdAboutRetired3, kIdAboutRetired4, kIdAboutRetired5, kIdAboutCredits,   // Retired: kept so later ids don't move.
    kIdAboutSupport,                     // 1.45: Ko-fi link under the license line.
    kIdAboutChannelLabel, kIdAboutChannel,   // 1.48: update channel, Stable or Experimental.
    kIdAboutAdmin,                       // 1.56: why Flatline asks for administrator rights.
    kIdAboutAuto,                        // 1.79: Check at startup.
    kIdAboutFeedback,                    // 1.86: Send feedback (a GitHub issue filled in with the versions).
    // Settings > Detection (1.20)
    kIdExclusionsHint = 1670, kIdShowBuiltIn, kIdAllowLabel, kIdAllow, kIdBrowseAllow, kIdAllowHint,
    // 1.21: "Not a game" shortcut; what anti-cheat games use.
    kIdNotGameHotkeyLabel = 1680, kIdNotGameHotkey, kIdAntiCheatLabel, kIdAntiCheatEngine,
    // 1.22 Overlay: cards only, GPU and CPU titles, vendor colors, latency source, input lag.
    kIdCardsOnly = 1700, kIdHwTitleLabel, kIdHwTitle, kIdBrandColors, kIdLatencySourceLabel, kIdLatencySourceUnused, kIdOverlayLatencyInput,
    kIdGroupScaleLabelFirst = 1710,      // Text size per group (core::OsdGroup order): label, slider, readout.
    kIdGroupScaleFirst = 1715,
    kIdGroupScaleReadoutFirst = 1720,
    // Motion tab (1.24).
    kIdMotionHint = 1730, kIdMotionWarning, kIdMotionGame, kIdMotionModeLabel, kIdMotionMode, kIdMotionModeInfo,
    kIdMotionRateLabel, kIdMotionRate, kIdMotionGainLabel, kIdMotionGain, kIdMotionGainReadout, kIdMotionGammaLabel, kIdMotionGamma,
    kIdMotionCompare, kIdMotionStatus, kIdMotionTipsHeader, kIdMotionTips, kIdMotionHotkeyLabel, kIdMotionHotkey, kIdMotionTest,
    kIdMotionRateInfo, kIdMotionGainInfo,   // 1.31
    kIdMotionPanelLabel, kIdMotionPanel,    // 1.34
    kIdMotionScanLabel, kIdMotionScan, kIdMotionScanInfo,   // 1.49
    kIdMotionDriver, kIdMotionGames, kIdMotionGamesOff,     // 1.84
    kIdMotionStrobeLine, kIdMotionStrobeSetup,              // 1.99
    // Overlay > Frames: which latencies show (1.30): Automatic, then one per core::LatencyMetric.
    kIdLatencyShowFirst = 1790,
    // Settings > General: text size (1.36): label. 1.73: a slider with 5 stops (70% to 150%) and its readout.
    kIdTextSizeLabel = 1850, kIdTextSizeSlider = 1851, kIdTextSizeReadout = 1852,
    // 1.37: Settings > General: back to the default window size for the text size.
    kIdResetWindowSize = 1860,
    // 1.38: G-SYNC tab: fixed refresh for apps that flicker on OLED VRR screens.
    kIdFlickerHeader = 1870, kIdFlickerHint, kIdFlickerAdd, kIdFlickerStatus, kIdFlickerRemove,
    kIdFlickerAppFirst = 1880,           // One check box per app, up to kMaxFlickerApps.
    // HDR tab (1.41).
    kIdHdrHint = 1950, kIdHdrDisplayHeader, kIdHdrDisplay, kIdHdrCalibrate, kIdHdrWindowsSettings, kIdHdrGameHeader, kIdHdrGame,
    kIdHdrWarnings, kIdHdrNotes, kIdHdrModsHeader, kIdHdrModsHint, kIdHdrFind, kIdHdrModsStatus, kIdHdrGameNotes,
    kIdHdrModLinkFirst = 1970,           // Up to kHdrModLinks result buttons.
    // HDR tab: fixes for HDR games (1.42).
    kIdHdrFixHeader = 1980, kIdHdrFixHint, kIdHdrFixOn, kIdHdrFixBlack, kIdHdrFixTonemap, kIdHdrFixPeakLabel, kIdHdrFixPeak,
    kIdHdrFixPeakReadout, kIdHdrFixPeakInfo, kIdHdrFixGainLabel, kIdHdrFixGain, kIdHdrFixGainReadout, kIdHdrFixCompare, kIdHdrFixStatus,
    kIdHdrFixGamePeakLabel, kIdHdrFixGamePeak, kIdHdrModsWarnings,   // 1.50
    // HDR tab: SDR to HDR (1.43).
    kIdSdrHdrHeader = 2100, kIdSdrHdrHint, kIdSdrHdrOn, kIdSdrHdrPeakLabel, kIdSdrHdrPeak, kIdSdrHdrPeakReadout, kIdSdrHdrPeakInfo,
    kIdSdrHdrLimit, kIdSdrHdrSrgb, kIdSdrHdrStatus, kIdSdrHdrHighlightsLabel, kIdSdrHdrHighlights,   // 1.51
    // HDR tab: ReShade preset import (1.44).
    kIdPresetHeader = 2120, kIdPresetHint, kIdPresetImport, kIdPresetStatus,
    // Settings > Experimental (1.48, Experimental build only).
    kIdExpHint = 2140, kIdExpOverlayBlock, kIdExpOverlayChoose, kIdExpBgApps, kIdExpBgChoose, kIdExpCompare,
    // G-SYNC tab: Vulkan/OpenGL present method (1.53).
    kIdPresentHeader = 2160, kIdPresentStatus, kIdPresentLayered,
    // 2170: NVIDIA driver low latency's check box (1.57); in the Pacing row since 2.11.
    // Motion tab: motion clarity itself (1.60, Experimental build only).
    kIdExpMotion = 2180,
    // Settings > Shortcuts: in-game shortcuts (1.81).
    kIdInGameKeysOn = 2190, kIdInGameKeyLabelFirst = 2191, kIdInGameKeyFirst = 2195,   // 4 labels, 4 fields
    // Overview: the load-based cap (1.90, Experimental build only).
    kIdLoadCap = 2200, kIdLoadCapLow = 2201,
    // G-SYNC tab on an AMD card: driver cap (1.93, Experimental build only).
    kIdAmdCapHeader = 2210, kIdAmdCap, kIdAmdCapHint,
    // Settings > About (2.11).
    kIdAboutSource = 2220, kIdAboutCreditsToggle, kIdAboutNotices, kIdAboutChannelNote,
    // HDR tab: Windows HDR on or off (2.11).
    kIdHdrSwitch = 2230, kIdHdrSwitchNote,
    // "Guide" at the top right of a tab, one for each core::Guide (2.11).
    kIdGuideFirst = 2240,
};
constexpr int kMaxFlickerApps = 24;
constexpr int kHdrModLinks = 3;
static_assert(kIdPowerCountdown < kIdSectionFirst, "Settings control ids run into the section headers");

constexpr int kSectionCount = 9;
constexpr std::array<const wchar_t*, kSectionCount> kSectionTitles{L"General", L"Shortcuts", L"Display", L"Detection", L"Reports", L"Limiter", L"GPU power", L"About", L"Experimental"};
constexpr int kAboutSection = 7;
constexpr int kExperimentalSection = 8;   // 1.48: shown above About, in the Experimental build only.
constexpr std::array<int, 7> kRenderScaleValues{0, 33, 50, 58, 67, 77, 100};

enum class Corner { TopLeft, TopRight, BottomLeft, BottomRight };
enum class WindowMode { Windowed, Borderless, LikelyExclusive, Unknown };

// Overlay defaults (the design review's values); Reset to defaults returns to them.
constexpr int kDefaultOverlayMargin = 24, kDefaultOverlayPt = 14, kDefaultOverlayOpacityPct = 70, kDefaultGraphSpan = 10;

struct Settings {
    // Overlay (applies live).
    Corner corner = Corner::BottomRight;
    int overlayMargin = kDefaultOverlayMargin;          // DIP on the game's monitor, 0..64.
    int overlayPt = kDefaultOverlayPt;                  // Overlay text, 8..24 pt.
    int overlayOpacityPct = kDefaultOverlayOpacityPct;  // Background only; text stays opaque.
    core::OsdMask overlayItems = core::kOsdDefaultItems;
    int overlayLayout = 0;                               // 0: one column, 1: two columns.
    // Text size, background and layout per style slot (core::OsdStyleSlot): FPS only,
    // Standard, Detailed, Custom. The fields above hold the current slot's values.
    struct OverlayStyle { int pt = 14; int opacityPct = 70; int layout = 0; };
    std::array<OverlayStyle, 4> overlayStyles{{{14, 0, 0}, {14, 0, 0}, {14, 70, 0}, {14, 70, 0}}};
    bool compactOne = false, compactTwo = true;          // Compact rows, per layout.
    bool fpsLarge = true;                                // One column: the FPS number at 1.6x.
    bool fpsOnlyLarge = false;                           // FPS only preset: its own Regular / Large.
    std::array<core::OsdGroup, core::kOsdGroupCount> overlayOrder = core::kOsdDefaultGroupOrder;   // Dragged on the Overlay tab.
    int graphSpan = kDefaultGraphSpan;                  // Seconds: 5, 10 or 20.
    bool overlayShown = true;
    // 1.15 (ideas from CapFrameX 1.9.2). Classic is the 1.14 overlay, kept as it was.
    int overlayDesign = 0;        // core::OsdDesign: 0 Classic, 1 Tiles.
    int overlayTheme = 0;         // core::OsdTheme for Tiles.
    // 1.22: Classic's colors: 0 Original (the 1.14 grays), otherwise core::OsdTheme + 1.
    int classicTheme = 0;
    bool cardsOnly = false;       // Classic: the group cards alone, no panel around them.
    int hwTitle = 0;              // core::OsdHwTitle for the GPU and CPU titles.
    bool brandColors = false;     // GPU and CPU titles in the vendor's color.
    std::array<int, core::kOsdGroupCount> groupScale{100, 100, 100, 100, 100};   // Text size per group, % (core::OsdGroup order).
    int latencyShow = 0;          // Overlay LATENCY rows (1.30): one bit per core::LatencyMetric, 0 automatic.
    int overlayRate = 0;          // Redraws a second: 0 10/s, 1 5/s, 2 2/s, 3 1/s (core::OsdRateTicks).
    bool oledShift = true;        // Move the overlay 1 px every 3 minutes (OLED burn-in care).
    // 1.19: input and PC latency tracking (Windows input events, NVIDIA PCL markers). Off by
    // default: the input events cost a little CPU while the mouse moves.
    bool latencyInput = false;
    // App.
    bool darkMode = true;         // In effect now (from themeMode and, for Match Windows, Windows' app mode).
    int themeMode = 0;            // 0 Dark (default), 1 Light, 2 Match Windows.
    int textSize = 100;           // 1.36: percent (70, 85, 100, 125, 150; 1.76). The window always opens at this size.
    bool closeToTray = true;
    // GPU power safety (12V-2x6 connector): alert level in watts (0 = off); amber
    // 100 W below it, red 50 W below it. Safeguards are off until the user turns them on.
    int powerYellowW = 400;   // POWER value turns yellow from here (0 = off).
    int powerRedW = 450;      // And red from here (0 = off).
    int powerAlertW = 500;
    bool powerSound = true;
    bool powerCapGuard = false;
    int powerCapFps = 60;
    bool powerCloseGuard = false;
    bool powerOverlayAlert = true;   // Red line in the overlay while over the alert.
    int powerAlertDelay = 5;         // Seconds over the alert before each step.
    int powerCapDelay = 10;
    int powerCloseDelay = 30;
    int powerCountdown = 10;         // Seconds of warning before the close (0 = none).
    bool trayReminderShown = false;
    bool startupMoveAsked = false;   // 1.94: the offer to move to Program Files was answered.
    int knownRenderScalePercent = 0;
    int vrrMinHz = 48;
    // G-SYNC tab: the choice Flatline wrote for each core::GsyncTweaks entry
    // (0 = NVIDIA default, -1 = left as another tool set it). The driver itself
    // holds the values; these are kept to notice when a clean driver install removed them.
    std::array<int, core::kGsyncTweakCount> gsyncChoice{};
    bool gsyncKnown = false;          // gsyncChoice was saved at least once.
    bool gsyncPending = false;        // Changed since the driver last started.
    unsigned long long gsyncChangedAt = 0;   // FILETIME (UTC) of the last change.
    // Live limiter (FlatlinePacer.dll).
    bool liveConsent = false;     // The user confirmed the single-player notice once.
    int defaultEngine = 2;        // core::LimiterEngine for games without a choice: Flatline's own (driver cap where it can't run).
    int antiCheatEngine = 1;      // 1.21: what anti-cheat games use instead of Flatline's own: 1 driver cap, 3 the game's own limiter.
    bool capNewGames = true;      // Games without a saved rule start at NVIDIA recommended.
    bool gpuCut = true;           // 1.39: Low latency cuts extra lag when the GPU is maxed out (core/low_latency.h).
    int pacingPoint = 0;          // As GameRule::pacing: 0 Smooth, 1 Low latency, 2 NVIDIA.
    // Last window position (physical pixels) and size (DIPs, so it survives scaling changes).
    bool windowSaved = false;
    int windowX = 0, windowY = 0, windowW = 0, windowH = 0;
    std::wstring hotkey = core::kOverlayShortcut;
    std::wstring reportHotkey = L"Ctrl+Alt+D";
    std::wstring notGameHotkey = L"Ctrl+Alt+N";   // 1.21: "Not a game" for the app in front (a toggle).
    std::wstring hintedGames;     // 1.21: apps that got the one-time "New game" hint, so it shows once.
    std::wstring reportFolder;    // Empty: Documents\Flatline.
    int reportGameAction = 0;     // ReportAction for the shortcut: copy, save or both.
    int reportLastChoice = 0;     // Default button of the app's export prompt.
    // Settings > Detection (1.20): the user's own additions to the built-in list
    // (core::BuiltInBlocklist), and apps always treated as games, which wins over both.
    std::wstring exclusions;
    std::wstring alwaysGames;
    std::wstring flickerHidden;   // 1.69: common apps the user removed from that list.
    std::wstring motionFixedApps; // 1.80: games Flatline set fixed refresh for because motion clarity is on in them.
    std::wstring displayStrobes;  // 1.99: displays that strobe by themselves (core::DisplayStrobeFor), tested by the user.
    std::wstring motionFixedOff;  // 1.83: of those, games unchecked in "Apps that flicker" (not set again when they start).
    std::wstring flickerApps;     // 1.38: apps added to the G-SYNC tab's flicker list (exe names), beyond the common ones.
    // Motion clarity (1.24). The mode and frame rate are per game (GameRule); these apply to all.
    std::wstring motionHotkey = core::kMotionShortcut;
    int motionGainBfi = 0;        // Brightness in percent for black frames; 0 = pure black frames.
    int motionGainCrt = 0;        // Brightness in percent for CRT beam; 0 = Blur Busters' default for the ratio.
    int motionGamma = 220;        // Display gamma x100 (SDR).
    bool motionCompare = false;   // Left half without motion clarity, for comparing.
    bool motionStrobeWarned = false;   // The flicker warning was accepted. 1.98: a new key, so one accepted while the modes only measured doesn't count.
    int motionLastMode = 4;       // The mode the shortcut turns on (the last one used).
    int motionPanel = 0;          // 1.34: display type, kMotionPanel* (0: not asked yet).
    int motionCrtScan = 0;        // 1.49: CRT beam's scan, core::CrtScan (0 rolling, 1 global refresh).
    // 1.48: update channel, core::UpdateChannel (-1: not chosen yet, so the channel of this build).
    int updateChannel = -1;
    // 1.79: the check at start (Settings > About > Check at startup): on by default, and the Unix time of the last answer (0: never).
    bool autoUpdateCheck = true;
    long long lastUpdateCheck = 0;
    // 1.48: experimental features' settings ("exp." keys, lower case). Kept as text so the Stable
    // build keeps them untouched when it saves, and its undo code can still read them.
    std::map<std::wstring, std::wstring> experimental;
};

// The display type motion clarity was told (1.34): an LCD gets the image-retention guard.
constexpr int kMotionPanelUnknown = 0, kMotionPanelOled = 1, kMotionPanelLcd = 2;

struct Snapshot {
    unsigned long long sequence = 0;
    DWORD processId = 0;
    std::wstring processName;
    std::wstring title;
    std::wstring displayId;
    int displayWidth = 0;
    int displayHeight = 0;
    int targetWidth = 0;
    int targetHeight = 0;
    int clientWidth = 0;
    int clientHeight = 0;
    int refreshNumerator = 0;
    int refreshDenominator = 1;
    int maxRefreshHz = 0;         // Highest refresh rate the display offers at this resolution.
    int presentWidth = 0;
    int presentHeight = 0;
    int renderWidth = 0;
    int renderHeight = 0;
    int outputWidth = 0;
    int outputHeight = 0;
    bool presentReported = false;
    bool presentEtwMeasured = false;
    bool renderReported = false;
    bool renderDerived = false;
    bool renderNative = false;      // Live limiter sees no upscaler pass: render = present size.
    bool renderFromGame = false;    // Read inside the game from DLSS or XeSS.
    bool outputReported = false;
    std::wstring upscaler;
    std::wstring upscalerMode;      // Extras: "RR", "FG".
    std::wstring upscalerQuality;   // "Balanced", "Off"; empty when unknown.
    std::wstring upscalerPreset;    // "K", "Default", "—"; empty for XeSS or unknown.
    std::wstring presentRuntime;
    std::wstring presentationModel;
    bool mpoActive = false;
    bool mpoReported = false;
    spikebuster::MpoSetting mpo;
    spikebuster::EtwCollectorState etwState = spikebuster::EtwCollectorState::Stopped;
    DWORD etwError = 0;
    UINT dpi = 96;
    WindowMode mode = WindowMode::Unknown;
    HMONITOR monitor = nullptr;
    bool lowerDisplayMode = false;
    bool valid = false;
};

struct Controls {
    std::array<HWND, kTabCount> tabs{};
    std::array<HWND, kTabCount> pages{};
    // Overview.
    HWND gameName{}, liveBadge{}, pause{}, tiles{}, sparkline{}, showOverlay{}, exportReport{}, checkOverlays{};
    HWND limiterLabel{}, capLabel{}, capSlider{}, capReadout{}, limiterStatus{}, capEdit{};
    std::array<HWND, 3> modes{};
    HWND engineLabel{};
    std::array<HWND, 3> engines{};       // Flatline (live), Driver, Game
    HWND loadCap{}, loadCapLow{};        // 1.90, Experimental build only.
    HWND notGame{};                      // "Not a game" link beside the game name (1.21).
    HWND updateLine{}, updateLink{};     // The version, or what an update check said; Check for updates (2.11).
    // Overlay.
    HWND cornerLabel{}, marginLabel{}, marginSlider{}, marginReadout{}, textLabel{}, textSlider{}, textReadout{};
    HWND bgLabel{}, bgSlider{}, bgReadout{}, spanLabel{}, itemsHeader{}, resetItems{};
    std::array<HWND, 4> corners{};
    HWND layoutLabel{}, styleHeader{}, fpsSizeLabel{}, compactRows{}, tooTall{};
    std::array<HWND, 2> fpsSizes{};
    std::array<HWND, 2> layouts{};
    std::array<HWND, 3> spans{};
    HWND designLabel{}, tileThemeLabel{}, tileTheme{}, rateLabel{}, rateHint{}, oledShift{};
    std::array<HWND, core::kOsdDesignCount> designs{};
    std::array<HWND, core::kOsdRateCount> rates{};
    std::array<HWND, core::kOsdItemCount> items{};
    std::array<HWND, core::kOsdGroupCount> groups{};
    std::array<HWND, 3> presets{};
    std::array<HWND, core::kOsdGroupCount> groupAll{};
    std::array<HWND, core::kOsdGroupCount> groupGrips{};
    std::array<HWND, core::kOsdGroupCount> groupLines{};
    std::array<HWND, core::kOsdGroupCount> groupScaleLabels{}, groupScales{}, groupScaleReadouts{};
    HWND cardsOnly{}, hwTitleLabel{}, hwTitle{}, brandColors{}, latencySourceLabel{}, overlayLatencyInput{};
    std::array<HWND, 1 + core::kLatencyMetricCount> latencyShow{};   // Automatic, then one per core::LatencyMetric (1.30).
    // Analyzer.
    HWND analyzerStatus{}, analyzerGraph{}, analyzerLive{}, analyzerVerify{}, analyzerExport{}, analyzerOpenLog{}, analyzerReset{};
    HWND latencyHeader{}, latencyInput{}, latencyTable{}, latencyHint{}, latencyBefore{}, latencyAfter{}, latencyClear{};
    HWND presentationHeader{}, presentationGrade{}, presentationSummary{};
    std::array<HWND, 5> presentationLabels{};
    std::array<HWND, 5> presentationValues{};
    // Settings.
    std::array<HWND, kSectionCount> sections{};
    std::array<HWND, static_cast<size_t>(core::Guide::Count)> guides{};
    std::array<HWND, 3> themes{};
    HWND textSizeLabel{}, textSizeSlider{}, textSizeReadout{};
    HWND resetWindowSize{};
    HWND themeLabel{}, closeToTray{}, startWithWindows{}, hotkeyLabel{}, hotkey{}, reportHotkeyLabel{}, reportHotkey{}, reportActionLabel{}, reportAction{};
    HWND vrrLabel{}, vrrSlider{}, vrrReadout{}, vrrHint{}, renderScaleLabel{}, renderScale{}, exclusionsLabel{}, exclusions{}, browse{};
    HWND exclusionsHint{}, showBuiltIn{}, allowLabel{}, allow{}, browseAllow{}, allowHint{};
    HWND reportFolderLabel{}, reportFolder{}, reportBrowse{}, reportOpen{}, reportDelete{};
    HWND driverHint{}, removeCaps{}, openProfiles{}, capNewGames{}, gpuCut{};
    HWND inGameKeysOn{};      // 1.81: the check box, then the 4 shortcuts.
    HWND inGameKeyLabels[4]{}, inGameKeys[4]{};
    HWND expMotion{};         // 1.60, Experimental build only.
    HWND notGameHotkeyLabel{}, notGameHotkey{}, antiCheatLabel{}, antiCheatEngine{};
    HWND storageInfo{}, restoreSettings{}, uninstall{}, settingsCopyLabel{}, settingsCopy{};
    HWND powerYellowLabel{}, powerYellow{}, powerRedLabel{}, powerRed{}, powerAlertLabel{}, powerAlert{}, powerSound{}, powerCapGuard{}, powerCapFps{}, powerClose{}, powerHint{}, powerCapAfter{}, powerOverlayAlert{}, powerAlertAfter{}, powerAlertDelay{}, powerCapDelay{}, powerCloseAfter{}, powerCloseDelay{}, powerCountdownLabel{}, powerCountdown{};
    HWND pacingLabel{};
    std::array<HWND, 3> pacings{};       // Smooth, Low latency, NVIDIA
    HWND gsyncHint{}, gsyncStatus{}, gsyncRestart{}, gsyncApplyAgain{}, gsyncDefaults{};
    HWND flickerHeader{}, flickerHint{}, flickerAdd{}, flickerStatus{}, flickerRemove{};   // 1.38; Remove 1.65
    HWND presentHeader{}, presentStatus{}, presentLayered{};              // 1.53
    HWND amdCapHeader{}, amdCap{}, amdCapHint{};                          // 1.93, Experimental build only.
    std::vector<HWND> flickerApps;
    std::array<HWND, core::kGsyncTweakCount> gsyncLabels{}, gsyncCombos{};
    HWND aboutText{}, aboutSource{}, aboutLicense{}, aboutCreditsToggle{}, aboutCredits{}, aboutNotices{}, aboutChannelNote{}, aboutSupport{}, aboutFeedback{}, aboutChannelLabel{}, aboutChannel{}, aboutAuto{}, aboutAdmin{};
    HWND expHint{}, expOverlayBlock{}, expOverlayChoose{}, expBgApps{}, expBgChoose{}, expCompare{};
    // Motion tab (1.24).
    HWND motionDriver{}, motionGames{}, motionGamesOff{};   // 1.84: what it changed in the driver; the games it is on in.
    HWND motionHint{}, motionWarning{}, motionGame{}, motionModeLabel{}, motionMode{}, motionModeInfo{}, motionRateLabel{}, motionRate{};
    HWND motionGainLabel{}, motionGain{}, motionGainReadout{}, motionGammaLabel{}, motionGamma{}, motionCompare{}, motionStatus{};
    HWND motionPanelLabel{}, motionPanel{};   // 1.34
    HWND motionScanLabel{}, motionScan{}, motionScanInfo{};   // 1.49
    HWND motionHotkeyLabel{}, motionHotkey{}, motionTest{};
    HWND motionStrobeLine{}, motionStrobeSetup{};   // 1.99
    HWND motionRateInfo{}, motionGainInfo{};   // 1.31
    // HDR tab (1.41).
    HWND hdrSwitch{}, hdrSwitchNote{}, hdrDisplayHeader{}, hdrDisplay{}, hdrCalibrate{}, hdrWindowsSettings{}, hdrGameHeader{}, hdrGame{}, hdrGameNotes{}, hdrWarnings{}, hdrNotes{};
    HWND hdrModsHeader{}, hdrModsHint{}, hdrFind{}, hdrModsStatus{};
    HWND hdrModsWarnings{};   // 1.50: the lists' notes about online bans and anti-cheat.
    std::array<HWND, kHdrModLinks> hdrModLinks{};
    // Fixes for HDR games (1.42).
    HWND hdrFixHeader{}, hdrFixHint{}, hdrFixOn{}, hdrFixBlack{}, hdrFixTonemap{}, hdrFixPeakLabel{}, hdrFixPeak{}, hdrFixPeakReadout{}, hdrFixPeakInfo{};
    HWND hdrFixGainLabel{}, hdrFixGain{}, hdrFixGainReadout{}, hdrFixCompare{}, hdrFixStatus{};
    HWND hdrFixGamePeakLabel{}, hdrFixGamePeak{};   // 1.50
    HWND sdrHdrHeader{}, sdrHdrHint{}, sdrHdrOn{}, sdrHdrPeakLabel{}, sdrHdrPeak{}, sdrHdrPeakReadout{}, sdrHdrPeakInfo{}, sdrHdrLimit{}, sdrHdrSrgb{}, sdrHdrStatus{};
    HWND sdrHdrHighlightsLabel{}, sdrHdrHighlights{};   // 1.51
    HWND presetHeader{}, presetHint{}, presetImport{}, presetStatus{};   // 1.44
};

HINSTANCE g_instance{};
HWND g_settingsWindow{};
HWND g_overlayWindow{};
Controls g_controls;
Settings g_settings;
bool g_startWithWindows = false;
int g_dlssPresetOverride = -1;     // NVIDIA app DLSS preset for the limiter's game (driver profile); -1 none.
std::wstring g_dlssProfile;        // The game's own driver profile, for the report.
int g_dlssRrPresetOverride = -1;   // The same for Ray Reconstruction.
int g_dlssFgPresetOverride = -1;   // The same for Frame Generation.
int g_rtxHdr = -1;                 // 1.41: RTX HDR on for the game in its driver profile (1/0), -1 not read (no NVIDIA card).
core::DriverSync g_driverSync;      // 1.68: the game's Vertical sync and G-SYNC settings (motion clarity's report); -1: not read.
// 1.80: the game's G-SYNC setting (VRR_APP_OVERRIDE) as first read for this process: the one it started with.
int64_t g_gsyncAppAtStart = -1;
DWORD g_gsyncAppPid = 0;
// The driver's DLSS override state for the measured game (nvidia_drs NgxState),
// asked when the game's DLLs change and a few times after, until each part in use is created.
struct NgxWatch {
    DWORD pid = 0;
    bool read = false;
    int srPreset = -1, rrPreset = -1, fgPreset = -1;
    int driverMask = 0, createdMask = 0;
    unsigned modulesVersion = 0;
    ULONGLONG askedAt = 0;
    int asks = 0;
};
NgxWatch g_ngx;
int g_dlssDriverMask = 0;          // core::kDriverDlss*: the driver supplies DLSS for the limiter's game.
// FPS only keeps its own FPS size; every other preset shares one.
bool& FpsLargeSetting() { return core::OsdStyleSlot(g_settings.overlayItems) == 0 ? g_settings.fpsOnlyLarge : g_settings.fpsLarge; }
Snapshot g_snapshot;
HWND g_candidateWindow{};
int g_candidateSamples{};
int g_ineligibleSamples{};
bool g_monitoring{};
bool g_gameForeground{};
bool g_hotkeyRegistered{};
HWINEVENTHOOK g_foregroundEventHook{};
HFONT g_uiFont{}, g_boldFont{}, g_tileFont{}, g_captionFont{}, g_linkFont{};
std::vector<HWND> g_links;   // Text that opens something when clicked: underlined, in the accent color.
HFONT g_overlayValueFont{}, g_overlayLabelFont{}, g_overlaySmallFont{}, g_overlayTitleFont{}, g_overlayBigFont{}, g_overlayLargeFont{};
HFONT g_overlayTileLabelFont{};   // Tiles: labels at 0.62x, semibold.
HFONT g_overlayHeroFont{};        // Tiles: the FPS hero, sized to its tile.
int g_overlayHeroPx = 0;
HBRUSH g_pageBrush{}, g_editBrush{};
bool g_trayAdded{};
UINT g_uiDpi = 96;                                // What the app's contents are drawn at: g_windowDpi x g_uiZoom.
UINT g_windowDpi = 96;                            // 1.36: the window's own DPI (its monitor, or --osd-preview's): frame and 100% text.
int g_uiZoom = 100;                               // 1.36: size of everything in the window, in percent: the text size,
                                                  // or what dragging the window's width made it (until Flatline closes).
bool g_zoomFollowsWidth = true;                   // --osd-preview turns it off for pictures at fixed sizes.
int g_sizingStartZoom = 100, g_sizingStartH = 0;  // Window drag: zoom and client height when it began.
constexpr int kMinUiZoom = 80, kMaxUiZoom = 300;   // Dragging the window stays within these; the text size slider may go down to 70% (MinUiZoom).
constexpr int kBaseClientW = 434, kBaseClientH = 500;   // Default client size at 100%, in DIPs (1.41: 372 x 428 for 12 px text; scaled by 14/12 for 14 px text).
constexpr const auto& kTextSizes = spikebuster::core::kTextSizeStops;   // 1.76: the slider's 5 stops, 100% is the default (the middle).
constexpr int kDefaultTextSizeStop = spikebuster::core::kDefaultTextSizeStop;
int TextSizeStop(int percent) { return spikebuster::core::TextSizeStopFor(percent); }
HWND g_tooltip{};
int g_activeTab = 0;
std::array<bool, kSectionCount> g_sectionOpen{};   // Settings sections, all collapsed at start.
bool g_presentationOpen{};                         // Analyzer > Presentation.
bool g_latencyOpen = true;                         // Analyzer > Latency (1.19), open by default.
UINT g_forcedUiDpi = 0;                            // --osd-preview: draw the app at this DPI (300% shots).
std::array<int, kTabCount> g_scroll{};             // Scroll position of each page, in pixels.
std::array<int, kTabCount> g_contentHeight{};
std::wstring g_reportMessage;  // Short export result shown in the Overview status line.
ULONGLONG g_reportMessageUntil{};
HWND g_hoverButton{};          // Owner-drawn control under the mouse.
core::FrameStats g_sessionStats;
std::wstring g_overlayNotice;
// App picker: a running app the user chose on the Overview. 0 follows the focused game.
DWORD g_pinnedPid = 0;
std::wstring g_pinnedExe;
// Anti-cheat alert: shown once per game per Flatline run.
std::set<std::wstring> g_antiCheatAlerted;
std::wstring g_antiCheatNotice;
// 1.21: a short message on the overlay (Not a game, New game hint), shown even
// when no game is in front, on the monitor of the app it is about.
std::wstring g_toast;
ULONGLONG g_toastUntil{};
HMONITOR g_toastMonitor{};
ULONGLONG g_antiCheatNoticeUntil{};
// GPU power safety: the POWER color level (0 normal, 1 amber, 2 red), the alert,
// a lowered cap and a pending close, all from once-a-second readings (PowerGuardTick).
// Off, then 250-700 W in 25 W steps: shared by the yellow, red and alert lists.
constexpr std::array<int, 20> kPowerAlertValues{0, 250, 275, 300, 325, 350, 375, 400, 425, 450, 475, 500, 525, 550, 575, 600, 625, 650, 675, 700};
constexpr std::array<int, 5> kPowerCapValues{30, 45, 60, 90, 120};
constexpr std::array<int, 6> kPowerAlertDelays{1, 3, 5, 10, 15, 30};      // Seconds.
constexpr std::array<int, 7> kPowerCapDelays{1, 5, 10, 15, 30, 60, 120};
constexpr std::array<int, 7> kPowerCloseDelays{5, 10, 15, 30, 60, 120, 300};
constexpr std::array<int, 5> kPowerCountdowns{0, 5, 10, 15, 30};
std::wstring PowerHintText();
template <size_t N> size_t IndexOf(const std::array<int, N>& values, int value) {
    for (size_t i = 0; i < N; ++i) if (values[i] == value) return i;
    return 0;
}

struct PowerGuard {
    int level = 0, riseCount = 0, fallCount = 0;
    int aboveAlert = 0, belowRearm = 0;
    bool alerting = false, soundArmed = true;
    ULONGLONG alertUntil = 0, soundAt = 0;
    int watts = -1;
    DWORD capPid = 0;            // Game whose cap the safeguard lowered (until it exits).
    DWORD closePid = 0;          // Game counting down to close.
    ULONGLONG closeAt = 0;
    DWORD closeCanceledPid = 0; // The user said no for this game run.
} g_power;

// Other frame limiters beside Flatline that conflict with its cap (RTSS with a
// limit, Special K, Lossless Scaling); see core/overlays.h and UpdateOverlayWatch.
struct ConflictingTool { std::wstring name; DWORD pid = 0; };
std::vector<ConflictingTool> g_conflicts;  // The ones Flatline may offer to close.
std::wstring g_conflictNames;          // "RTSS and Special K".
size_t g_conflictCount = 0;
std::wstring g_conflictShort;          // "RTSS", "RTSS + Special K", "3 frame tools".
ULONGLONG g_conflictNoticeUntil{};
ULONGLONG g_overlayNoticeUntil{};
std::wstring g_limiterStatusTip;

// Analyzer session: frames of the tracked game since it was first seen.
core::FrameAnalyzer g_analyzer;
core::FrameStats g_liveStats;          // Last 10 s: 1% low, flatness, flicker.
core::FrameStats g_fastStats;          // Last 0.5 s: FPS and frame time, like RTSS.
core::FrameGenMeter g_frameGenMeter;   // 2.02: real and generated frames.
core::FrameGenRates g_frameGen;        // Last second, for the overlay.
core::FrameGenHistory g_frameGenHistory;   // 2.03: this session, one reading a second.
DWORD g_sessionPid{};
std::wstring g_sessionProcess;
std::string g_sessionStarted;
int g_analyzerTicks{};
UINT g_analyzerIntervalMs{};
bool g_overlayTooTall{};
std::array<int, 5> g_groupHeaderY{};   // Overlay tab: each group header's top in page content coordinates.   // The overlay is taller than its screen (shown on the Overlay tab).
// Built-in comparison with PresentMon's console tool.
HANDLE g_verifyProcess{};
DWORD g_verifyPid{};
ULONGLONG g_verifyStartTick{};
std::filesystem::path g_verifyCsv;
std::wstring g_verifyReport;
std::wstring g_verifyDetails;          // File paths, shown under "See details".
std::filesystem::path g_verifyFolder;
bool g_verifyReportPending{};
std::wstring g_analyzerMessage;

// Frame limiter: the NVIDIA driver's own cap in the game's profile. The cap stays
// in the profile (the driver reads it when the game starts) until the user picks
// Off or removes Flatline's caps in Settings > Driver.
core::GameRules g_gameRules;
DWORD g_limiterPid{};                  // Running game the limiter follows; 0 once it closed.
std::wstring g_limiterExe;             // Last game seen; kept after it closes so its cap can still be changed.
int g_limiterMaxHz{};                  // Highest refresh rate of the game's display.
int g_limiterRequestedFps{};           // Last cap sent to the driver for this game.
bool g_limiterReadDone{};              // The driver profile has been read for this game.
int g_driverCapFps = -1;               // Cap in the game's driver profile now; -1 unknown.
ULONGLONG g_driverCapTick{};           // When that cap was confirmed or the game started.
std::wstring g_limiterProfile;         // NVIDIA profile that holds the cap.
core::OtherGpu g_otherGpu;             // 1.93: the AMD or Intel card, read only when there is no NVIDIA one.
int g_amdCapFps = 0;                   // 1.93: cap Flatline holds with Radeon Chill now (0: none).
std::wstring g_limiterMessage;         // Last driver error, one sentence.
bool g_limiterError{};
bool g_limiterNeedsRestart{};          // The game runs faster than the cap: it only applies at the next start.
ULONGLONG g_limiterOverSince{};
double g_limiterRecentFps{};
int g_capPreviewFps{};                 // Manual slider value not yet written.
// Live limiter (FlatlinePacer.dll inside the game).
bool g_liveDriverCleared{};            // Flatline's own driver cap was removed so the two limiters don't stack.
bool g_liveUnsupported{};              // The limiter loaded but saw no frames: the game's API isn't hooked.
ULONGLONG g_liveReadySince{};
uint64_t g_livePresentsAtReady{};

void ShowSettings();
std::wstring Quoted(const std::filesystem::path& path);
void UpdateHeader();
void LayoutSettingsControls(HWND window);
std::wstring StorageText();
std::filesystem::path PickFolder(const wchar_t* title);
void MirrorSettings();
void ChangeSettingsCopy(int choice);
void RestoreSettingsFromFolder();
int SettingsCopyChoice();
void StartUninstall();
void UpdateReportControls();
void UpdateAnalyzerPage(bool includeSession);
void UpdateLatencyPage();
const core::LatencySummary& LatencyLive();
core::LatencyMetric g_latencyOsdChoice = core::LatencyMetric::Count;   // The overlay row's source this session.
void UpdateLimiterUi();
uint32_t GsyncFrameSplit();
double GsyncDisplayHz();
std::wstring GsyncCapAdvice(int capFps);
void UpdatePresentationPage();
void RenderOverlay();
int ScreenshotDemoTab();
void LayoutScrollPage(int tab);
core::GameRule RuleFor(const std::wstring& exe);
void UpdateAnalyzerRate();
void PositionOverlay() { RenderOverlay(); }
void LimiterTick();
void HdrTick();
std::wstring ReadTextFile(const std::filesystem::path& path);
COLORREF FlickerRiskColor(core::FlickerRisk risk);
std::wstring LimiterCapLine();
COLORREF LimiterStateColor(bool onPage);
bool SaveSettings();
int Ui(int value);
constexpr int kTooltipWidth = 292;   // DIP: long tooltips wrap at about 40 characters a line, well inside the window.
int ComboFieldItemHeight();
int ComboListItemHeight();
bool RegisterReportHotkey(bool showError);
bool RegisterConfiguredHotkey(bool showError);
bool RegisterMotionHotkey(bool showError);
bool MotionClarityAvailable();
void PromptExportReport();
void BrowseReportFolder();
void OpenReportFolder();
void DeleteAllReports();
void ExportReport(int action, bool interactive);

void CALLBACK ForegroundEventProc(HWINEVENTHOOK, DWORD, HWND, LONG, LONG, DWORD, DWORD) {
    if (g_settingsWindow) PostMessageW(g_settingsWindow, kForegroundChangedMessage, 0, 0);
}

std::filesystem::path LocalAppData() {
    std::array<wchar_t, 32768> buffer{};
    const DWORD count = GetEnvironmentVariableW(L"LOCALAPPDATA", buffer.data(), static_cast<DWORD>(buffer.size()));
    return count && count < buffer.size() ? std::filesystem::path(buffer.data()) : std::filesystem::path(L".");
}

std::filesystem::path ExeFolder() {
    std::array<wchar_t, 32768> path{};
    const DWORD length = GetModuleFileNameW(nullptr, path.data(), static_cast<DWORD>(path.size()));
    return length && length < path.size() ? std::filesystem::path(path.data()).parent_path() : std::filesystem::path(L".");
}

// Installed by the setup program: its uninstaller sits next to Flatline.exe.
bool IsInstalledCopy() {
    std::error_code ec;
    return std::filesystem::exists(ExeFolder() / L"unins000.exe", ec);
}

std::filesystem::path KnownFolder(REFKNOWNFOLDERID id) {
    PWSTR folder = nullptr;
    std::filesystem::path result;
    if (SUCCEEDED(SHGetKnownFolderPath(id, 0, nullptr, &folder)) && folder) result = folder;
    CoTaskMemFree(folder);
    return result;
}

std::filesystem::path RoamingAppData() {
    PWSTR path = nullptr;
    std::filesystem::path result = LocalAppData();
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_RoamingAppData, 0, nullptr, &path)) && path) result = path;
    if (path) CoTaskMemFree(path);
    return result;
}

// Where Flatline keeps its files (see docs/FILES.md for the full list).
//
// Installed (setup): profiles in %APPDATA%\Flatline\Profiles, logs, the driver
// backup and Verify captures in %LOCALAPPDATA%\Flatline, reports in Documents\Flatline.
//
// Portable (the zip): everything inside its own folder (Profiles, Data, Reports), so
// deleting the folder removes it all. On first start it asks whether the profiles
// should live in %APPDATA%\Flatline\Profiles instead, where they survive the folder
// and later copies find them. The choice is in Flatline-portable.ini next to the exe.
// A portable copy in a folder it can't write to behaves like the installed one.
constexpr wchar_t kPortableConfig[] = L"Flatline-portable.ini";
std::filesystem::path PortableConfigPath() { return ExeFolder() / kPortableConfig; }
std::filesystem::path UserProfilesFolder() { return RoamingAppData() / L"Flatline" / L"Profiles"; }
std::filesystem::path FolderProfilesFolder() { return ExeFolder() / L"Profiles"; }

bool FolderWritable(const std::filesystem::path& folder) {
    static std::map<std::wstring, bool> known;
    const auto key = folder.wstring();
    if (const auto it = known.find(key); it != known.end()) return it->second;
    const auto probe = folder / L".flatline-write-test";
    bool ok;
    {
        std::ofstream file(probe, std::ios::trunc);
        ok = static_cast<bool>(file);
    }
    std::error_code ec;
    std::filesystem::remove(probe, ec);
    return known[key] = ok;
}

// Portable and able to keep its files in its own folder.
bool IsPortable() {
    static const bool portable = !IsInstalledCopy() && FolderWritable(ExeFolder());
    return portable;
}

enum class ProfilesPlace { Folder, User };
ProfilesPlace ReadProfilesPlace() {
    std::wifstream file(PortableConfigPath());
    std::wstring line;
    while (std::getline(file, line)) {
        if (Lower(Trim(line)) == L"profiles=user") return ProfilesPlace::User;
    }
    return ProfilesPlace::Folder;
}

std::filesystem::path g_profilesFolder;

// Profiles: Flatline.ini (the app's own settings) and Apps\<exe>.ini per game.
std::filesystem::path ProfilesFolder() {
    if (!g_profilesFolder.empty()) return g_profilesFolder;
    if (!IsPortable()) return g_profilesFolder = UserProfilesFolder();
    return g_profilesFolder = ReadProfilesPlace() == ProfilesPlace::User ? UserProfilesFolder() : FolderProfilesFolder();
}

// Logs, the driver backup, Verify captures: %LOCALAPPDATA%\Flatline, or Data in the portable folder.
std::filesystem::path DataFolder() { return IsPortable() ? ExeFolder() / L"Data" : LocalAppData() / L"Flatline"; }

std::filesystem::path AppProfilesFolder() { return ProfilesFolder() / L"Apps"; }
std::filesystem::path SettingsPath() { return ProfilesFolder() / L"Flatline.ini"; }
// 1.8 and older kept the settings in the data folder.
std::filesystem::path OldSettingsPath() { return DataFolder() / L"settings.ini"; }

// First start after the rename from SpikeBuster: copy its data folder (settings,
// per-game caps, the driver backup, the session log) so nothing is lost.
void MigrateSpikeBusterData() {
    if (IsPortable()) return;   // The portable copy writes nothing outside its folder.
    std::error_code ec;
    const auto oldFolder = LocalAppData() / L"SpikeBuster";
    const auto newFolder = LocalAppData() / L"Flatline";
    if (std::filesystem::exists(newFolder, ec) || !std::filesystem::exists(oldFolder, ec)) return;
    std::filesystem::copy(oldFolder, newFolder, std::filesystem::copy_options::recursive, ec);
}

// First run after the rename: start from the user's ResID settings if they exist.
std::filesystem::path LegacyResIdSettingsPath() {
    return LocalAppData() / L"ResID" / L"settings.ini";
}

std::string ReadBytes(const std::filesystem::path& path) {
    std::ifstream file(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(file), {}};
}

// Settings that are read and written as they are, by their names in Flatline.ini. LoadSettings and SaveSettings
// handle the others (older names, lists, values that depend on another) themselves.
struct SavedFlag { const wchar_t* key; bool Settings::*field; };
struct SavedNumber { const wchar_t* key; int Settings::*field; int low, high; };
struct SavedText { const wchar_t* key; std::wstring Settings::*field; };
constexpr SavedFlag kSavedFlags[]{
    {L"compactOne", &Settings::compactOne}, {L"compactTwo", &Settings::compactTwo}, {L"fpsLarge", &Settings::fpsLarge}, {L"fpsOnlyLarge", &Settings::fpsOnlyLarge},
    {L"overlayShown", &Settings::overlayShown}, {L"cardsOnly", &Settings::cardsOnly}, {L"brandColors", &Settings::brandColors}, {L"oledShift", &Settings::oledShift},
    {L"latencyInput", &Settings::latencyInput}, {L"closeToTray", &Settings::closeToTray}, {L"powerSound", &Settings::powerSound},
    {L"powerCapGuard", &Settings::powerCapGuard}, {L"powerOverlayAlert", &Settings::powerOverlayAlert}, {L"powerCloseGuard", &Settings::powerCloseGuard},
    {L"trayReminderShown", &Settings::trayReminderShown}, {L"liveConsent", &Settings::liveConsent},
    {L"motionCompare", &Settings::motionCompare}, {L"motionStrobeWarned", &Settings::motionStrobeWarned}, {L"capNewGames", &Settings::capNewGames},
    {L"gpuCut", &Settings::gpuCut},
};
constexpr SavedNumber kSavedNumbers[]{
    {L"overlayMargin", &Settings::overlayMargin, 0, 64}, {L"overlayDesign", &Settings::overlayDesign, 0, core::kOsdDesignCount - 1},
    {L"overlayTheme", &Settings::overlayTheme, 0, core::kOsdThemeCount - 1}, {L"classicTheme", &Settings::classicTheme, 0, core::kOsdThemeCount},
    {L"hwTitle", &Settings::hwTitle, 0, core::kOsdHwTitleCount - 1}, {L"overlayRate", &Settings::overlayRate, 0, core::kOsdRateCount - 1},
    {L"powerYellowW", &Settings::powerYellowW, 0, 1000}, {L"powerRedW", &Settings::powerRedW, 0, 1000}, {L"powerAlertW", &Settings::powerAlertW, 0, 1000},
    {L"powerCapFps", &Settings::powerCapFps, 20, 240}, {L"powerAlertDelay", &Settings::powerAlertDelay, 1, 600},
    {L"powerCapDelay", &Settings::powerCapDelay, 1, 600}, {L"powerCloseDelay", &Settings::powerCloseDelay, 1, 600},
    {L"powerCountdown", &Settings::powerCountdown, 0, 600}, {L"knownRenderScalePercent", &Settings::knownRenderScalePercent, 0, 100},
    {L"vrrMinHz", &Settings::vrrMinHz, 30, 90}, {L"defaultEngine", &Settings::defaultEngine, 1, 2}, {L"motionGainBfi", &Settings::motionGainBfi, 0, 100},
    {L"motionGainCrt", &Settings::motionGainCrt, 0, 100}, {L"motionGamma", &Settings::motionGamma, 180, 260},
    {L"motionLastMode", &Settings::motionLastMode, 1, 5}, {L"motionPanel", &Settings::motionPanel, 0, 2}, {L"pacingPoint", &Settings::pacingPoint, 0, 2},
    {L"reportGameAction", &Settings::reportGameAction, 0, 2}, {L"reportLastChoice", &Settings::reportLastChoice, 0, 2},
};
constexpr SavedText kSavedTexts[]{
    {L"notGameHotkey", &Settings::notGameHotkey}, {L"motionHotkey", &Settings::motionHotkey}, {L"hintedGames", &Settings::hintedGames},
    {L"hotkey", &Settings::hotkey}, {L"reportHotkey", &Settings::reportHotkey}, {L"reportFolder", &Settings::reportFolder}, {L"flickerApps", &Settings::flickerApps},
    {L"flickerHidden", &Settings::flickerHidden}, {L"motionFixedApps", &Settings::motionFixedApps}, {L"motionFixedOff", &Settings::motionFixedOff},
    {L"displayStrobes", &Settings::displayStrobes},
};

// False: not a setting of these tables.
bool LoadPlainSetting(const std::wstring& key, const std::wstring& value) {
    const auto named = [&](const auto& saved) { return _wcsicmp(saved.key, key.c_str()) == 0; };
    if (const auto flag = std::ranges::find_if(kSavedFlags, named); flag != std::end(kSavedFlags)) g_settings.*flag->field = std::stoi(value) != 0;
    else if (const auto number = std::ranges::find_if(kSavedNumbers, named); number != std::end(kSavedNumbers))
        g_settings.*number->field = std::clamp(std::stoi(value), number->low, number->high);
    else if (const auto text = std::ranges::find_if(kSavedTexts, named); text != std::end(kSavedTexts)) g_settings.*text->field = value;
    else return false;
    return true;
}

void LoadSettings() {
    std::error_code ec;
    auto path = SettingsPath();
    if (!std::filesystem::exists(path, ec) && std::filesystem::exists(OldSettingsPath(), ec)) path = OldSettingsPath();
    if (!std::filesystem::exists(path, ec) && std::filesystem::exists(LegacyResIdSettingsPath(), ec)) path = LegacyResIdSettingsPath();
    const bool found = std::filesystem::is_regular_file(path, ec);
    std::wistringstream file(core::RejoinLists(core::SettingsText(ReadBytes(path))));
    std::wstring line;
    bool haveOpacityPct = false;
    bool haveTheme = false;
    int itemsVersion = 1;   // No version key: a 1.7 or older file.
    int shortcutDefaults = 0;   // No key: saved by 1.61 or older (core/shortcut_defaults.h).
    int gsyncList = 1;      // No gsyncList key: G-SYNC choice lists from before 1.61.
    int limiterDefaults = 0;
    bool stylesLoaded = false;
    int legacyOpacity = -1;
    while (std::getline(file, line)) {
        const auto equals = line.find(L'=');
        if (equals == std::wstring::npos) continue;
        const auto key = Lower(Trim(line.substr(0, equals)));
        const auto value = Trim(line.substr(equals + 1));
        try {
            if (LoadPlainSetting(key, value)) continue;
            if (key == L"corner") g_settings.corner = static_cast<Corner>(std::clamp(std::stoi(value), 0, 3));
            else if (key == L"overlaypt") g_settings.overlayPt = std::clamp(std::stoi(value), 8, 24);
            else if (key == L"overlayopacitypct") { g_settings.overlayOpacityPct = std::clamp(std::stoi(value), 0, 100); haveOpacityPct = true; }
            else if (key == L"opacity") legacyOpacity = std::clamp(std::stoi(value), 40, 255);   // 1.2 and older: whole-window alpha.
            else if (key == L"overlayitems") g_settings.overlayItems = static_cast<core::OsdMask>(std::stoull(value)) & core::kOsdAllItems;
            else if (key == L"overlayitemsversion") itemsVersion = std::stoi(value);
            else if (key == L"overlaylayout") g_settings.overlayLayout = std::clamp(std::stoi(value), 0, 1);
            else if (key.rfind(L"overlaystyle", 0) == 0 && key.size() == 13 && key[12] >= L'0' && key[12] <= L'3') {
                auto& st = g_settings.overlayStyles[static_cast<size_t>(key[12] - L'0')];
                if (swscanf_s(value.c_str(), L"%d,%d,%d", &st.pt, &st.opacityPct, &st.layout) == 3) stylesLoaded = true;
                st.pt = std::clamp(st.pt, 8, 24); st.opacityPct = std::clamp(st.opacityPct / 5 * 5, 0, 100); st.layout = std::clamp(st.layout, 0, 1);
            }
            else if (key == L"overlayorder") g_settings.overlayOrder = core::ParseOsdGroupOrder(value);
            else if (key == L"graphspan") { const int span = std::stoi(value); g_settings.graphSpan = span <= 5 ? 5 : span >= 20 ? 20 : 10; }
            else if (key == L"latencyshow") g_settings.latencyShow = std::stoi(value) & ((1 << core::kLatencyMetricCount) - 1);
            else if (key == L"latencysource") {   // 1.22 to 1.27: one reading (0 automatic, else metric + 1).
                const int old = std::clamp(std::stoi(value), 0, core::kLatencyMetricCount);
                if (old > 0 && !g_settings.latencyShow) g_settings.latencyShow = 1 << (old - 1);
            }
            else if (key.rfind(L"groupscale", 0) == 0 && key.size() == 11 && key[10] >= L'0' && key[10] < L'0' + core::kOsdGroupCount)
                g_settings.groupScale[static_cast<size_t>(key[10] - L'0')] = std::clamp(std::stoi(value) / core::kOsdGroupScaleStep * core::kOsdGroupScaleStep, core::kOsdGroupScaleMin, core::kOsdGroupScaleMax);
            else if (key == L"darkmode") { g_settings.darkMode = std::stoi(value) != 0; if (!haveTheme) g_settings.themeMode = g_settings.darkMode ? 0 : 1; }
            else if (key == L"theme") { g_settings.themeMode = std::clamp(std::stoi(value), 0, 2); haveTheme = true; }
            else if (key == L"textsize") { const int v = std::stoi(value); g_settings.textSize = kTextSizes[static_cast<size_t>(TextSizeStop(v))]; }
            else if (key == L"startupmoveasked") g_settings.startupMoveAsked = std::stoi(value) != 0;
            // Window keys were renamed in 1.3: the old 720x620 default is far too big for the compact layout.
            else if (key == L"appx") { g_settings.windowX = std::stoi(value); g_settings.windowSaved = true; }
            else if (key == L"appy") g_settings.windowY = std::stoi(value);
            else if (key == L"appw") g_settings.windowW = std::clamp(std::stoi(value), 0, 10000);
            else if (key == L"apph") g_settings.windowH = std::clamp(std::stoi(value), 0, 10000);
            else if (key.rfind(L"gsync", 0) == 0 && key.size() == 6 && key[5] >= L'0' && key[5] < L'0' + core::kGsyncTweakCount) {
                const size_t i = static_cast<size_t>(key[5] - L'0');
                g_settings.gsyncChoice[i] = std::clamp(std::stoi(value), -1, static_cast<int>(core::GsyncTweaks()[i].choices.size()) - 1);
                g_settings.gsyncKnown = true;
            }
            else if (key == L"gsynclist") gsyncList = std::stoi(value);
            else if (key == L"gsyncpending") g_settings.gsyncPending = std::stoi(value) != 0;
            else if (key == L"gsyncchangedat") g_settings.gsyncChangedAt = std::stoull(value);
            else if (key == L"anticheatengine") g_settings.antiCheatEngine = std::stoi(value) == 3 ? 3 : 1;
            else if (key == L"motioncrtscan") g_settings.motionCrtScan = static_cast<int>(core::CrtScanFromInt(std::stoi(value)));
            else if (key == L"limiterdefaults") limiterDefaults = std::stoi(value);
            else if (key == L"shortcutdefaults") shortcutDefaults = std::stoi(value);
            else if (key == L"exclusions") g_settings.exclusions = core::WithoutBuiltIns(value);   // Before 1.20 the defaults lived here.
            else if (key == L"alwaysgames") g_settings.alwaysGames = value;
            else if (key == L"updatechannel") g_settings.updateChannel = std::clamp(std::stoi(value), -1, 1);
            else if (key == L"autoupdatecheck") g_settings.autoUpdateCheck = std::stoi(value) != 0;
            else if (key == L"lastupdatecheck") g_settings.lastUpdateCheck = std::max(0LL, std::stoll(value));
            else if (key.rfind(L"exp.", 0) == 0 || core::IsMovedSetting(key)) g_settings.experimental[key] = value;
        } catch (...) {}
    }
    core::MoveTestedSettings(g_settings.experimental, !kExperimentalBuild && g_settings.updateChannel == 0);   // 1.88.
    g_settings.overlayItems = core::MigrateOsdMask(g_settings.overlayItems, itemsVersion);
    // 1.63: shortcuts still on the old three-key defaults move to Alt+F and Alt+M; chosen ones stay.
    g_settings.hotkey = core::UpgradeShortcut(g_settings.hotkey, shortcutDefaults, core::kOverlayShortcut161, core::kOverlayShortcut,
                                              {g_settings.reportHotkey, g_settings.notGameHotkey, g_settings.motionHotkey});
    g_settings.motionHotkey = core::UpgradeShortcut(g_settings.motionHotkey, shortcutDefaults, core::kMotionShortcut161, core::kMotionShortcut,
                                                    {g_settings.reportHotkey, g_settings.notGameHotkey, g_settings.hotkey});
    for (size_t i = 0; i < g_settings.gsyncChoice.size(); ++i) {
        const auto& tweak = core::GsyncTweaks()[i];
        g_settings.gsyncChoice[i] = std::min(core::GsyncUpgradeSavedChoice(tweak.id, g_settings.gsyncChoice[i], gsyncList),
                                             static_cast<int>(tweak.choices.size()) - 1);
    }
    if (!stylesLoaded) {
        // Before 1.11 one style served every preset: FPS only and Standard start without a background.
        for (size_t i = 0; i < g_settings.overlayStyles.size(); ++i)
            g_settings.overlayStyles[i] = {g_settings.overlayPt, i < 2 ? 0 : g_settings.overlayOpacityPct, i < 2 ? 0 : g_settings.overlayLayout};
    }
    {
        const auto& st = g_settings.overlayStyles[static_cast<size_t>(core::OsdStyleSlot(g_settings.overlayItems))];
        g_settings.overlayPt = st.pt; g_settings.overlayOpacityPct = st.opacityPct; g_settings.overlayLayout = st.layout;
    }
    if (limiterDefaults < 2) {
        // 1.11: new games start capped, in-game method, smooth pacing (the user asked for it).
        g_settings.defaultEngine = 2;
        g_settings.capNewGames = true;
        g_settings.liveConsent = found;   // 2.01: a new user hasn't seen the notice; wWinMain shows it.
    }
    if (!haveOpacityPct && legacyOpacity >= 0)
        g_settings.overlayOpacityPct = std::clamp(static_cast<int>(std::lround(legacyOpacity * 100.0 / 255.0 / 5.0)) * 5, 0, 100);
}

// The settings files on disk belong to the Flatline started next (Restore from a folder, the move to Program Files).
bool g_settingsFrozen = false;

bool SaveSettings() {
    if (g_settingsFrozen) return true;
    {
        auto& st = g_settings.overlayStyles[static_cast<size_t>(core::OsdStyleSlot(g_settings.overlayItems))];
        st = {g_settings.overlayPt, g_settings.overlayOpacityPct, g_settings.overlayLayout};
    }
    std::wostringstream file;
    file << L"corner=" << static_cast<int>(g_settings.corner) << L"\n"
         << L"overlayPt=" << g_settings.overlayPt << L"\n"
         << L"overlayOpacityPct=" << g_settings.overlayOpacityPct << L"\n"
         << L"overlayItems=" << g_settings.overlayItems << L"\n"
         << L"overlayItemsVersion=" << core::kOsdMaskVersion << L"\n"
         << L"overlayLayout=" << g_settings.overlayLayout << L"\n"
         << L"overlayOrder=" << core::FormatOsdGroupOrder(g_settings.overlayOrder) << L"\n"
         << L"graphSpan=" << g_settings.graphSpan << L"\n"
         << L"latencyShow=" << g_settings.latencyShow << L"\n";
    for (size_t g = 0; g < g_settings.groupScale.size(); ++g) file << L"groupScale" << g << L"=" << g_settings.groupScale[g] << L"\n";
    file << L"darkMode=" << g_settings.darkMode << L"\n"
         << L"theme=" << g_settings.themeMode << L"\n"
         << L"textSize=" << g_settings.textSize << L"\n";
    if (g_settings.gsyncKnown) {
        for (size_t i = 0; i < g_settings.gsyncChoice.size(); ++i) file << L"gsync" << i << L"=" << g_settings.gsyncChoice[i] << L"\n";
        file << L"gsyncList=" << core::kGsyncListVersion << L"\n";
        file << L"gsyncPending=" << g_settings.gsyncPending << L"\n" << L"gsyncChangedAt=" << g_settings.gsyncChangedAt << L"\n";
    }
    file << L"antiCheatEngine=" << g_settings.antiCheatEngine << L"\n"
         << L"limiterDefaults=2\n";
    for (size_t i = 0; i < g_settings.overlayStyles.size(); ++i) {
        const auto& st = g_settings.overlayStyles[i];
        file << L"overlayStyle" << i << L"=" << st.pt << L"," << st.opacityPct << L"," << st.layout << L"\n";
    }
    if (g_settings.windowSaved && g_settings.windowW > 0 && g_settings.windowH > 0)
        file << L"appX=" << g_settings.windowX << L"\n" << L"appY=" << g_settings.windowY << L"\n"
             << L"appW=" << g_settings.windowW << L"\n" << L"appH=" << g_settings.windowH << L"\n";
    file << L"shortcutDefaults=" << core::kShortcutDefaultsVersion << L"\n"
         << L"motionCrtScan=" << g_settings.motionCrtScan << L"\n"
         << L"exclusions=" << core::OneLineList(g_settings.exclusions) << L"\n"
         << L"alwaysGames=" << core::OneLineList(g_settings.alwaysGames) << L"\n";
    if (g_settings.updateChannel >= 0) file << L"updateChannel=" << g_settings.updateChannel << L"\n";
    if (g_settings.startupMoveAsked) file << L"startupMoveAsked=1\n";
    if (!g_settings.autoUpdateCheck) file << L"autoUpdateCheck=0\n";   // On is the default: no line.
    if (g_settings.lastUpdateCheck > 0) file << L"lastUpdateCheck=" << g_settings.lastUpdateCheck << L"\n";
    for (const auto& [key, value] : g_settings.experimental) file << key << L"=" << value << L"\n";
    for (const auto& flag : kSavedFlags) file << flag.key << L"=" << g_settings.*flag.field << L"\n";
    for (const auto& number : kSavedNumbers) file << number.key << L"=" << g_settings.*number.field << L"\n";
    for (const auto& text : kSavedTexts) file << text.key << L"=" << g_settings.*text.field << L"\n";
    const bool ok = core::WriteWholeFile(SettingsPath(), core::SettingsBytes(file.str()));
    if (ok) MirrorSettings();
    return ok;
}

// Many slider steps in a row: write settings.ini once, half a second after the last one.
void ScheduleSave() { if (g_settingsWindow) SetTimer(g_settingsWindow, kSaveTimer, 500, nullptr); }

std::wstring ProcessName(DWORD pid) {
    HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!process) return {};
    std::array<wchar_t, 32768> path{};
    DWORD size = static_cast<DWORD>(path.size());
    std::wstring result;
    if (QueryFullProcessImageNameW(process, 0, path.data(), &size))
        result = std::filesystem::path(std::wstring(path.data(), size)).filename().wstring();
    CloseHandle(process);
    return result;
}

std::wstring ProcessPath(DWORD pid) {
    HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!process) return {};
    std::array<wchar_t, 32768> path{};
    DWORD size = static_cast<DWORD>(path.size());
    std::wstring result;
    if (QueryFullProcessImageNameW(process, 0, path.data(), &size)) result.assign(path.data(), size);
    CloseHandle(process);
    return result;
}

const std::wstring& WindowsFolder() {
    static const std::wstring folder = [] {
        std::array<wchar_t, MAX_PATH> path{};
        const UINT length = GetWindowsDirectoryW(path.data(), static_cast<UINT>(path.size()));
        return length && length < path.size() ? std::wstring(path.data(), length) : std::wstring();
    }();
    return folder;
}

// Settings > Detection: is this program on a list? `exe` is a full path when
// known; a bare name skips the Windows folder rule.
core::AppVerdict AppVerdictFor(const std::wstring& exe) {
    // The lists change only from Settings: split them again only then.
    static std::wstring blockedText{L"\x1"}, allowedText{L"\x1"};
    static std::vector<std::wstring> blocked, allowed;
    if (blockedText != g_settings.exclusions) { blockedText = g_settings.exclusions; blocked = SplitList(blockedText); }
    if (allowedText != g_settings.alwaysGames) { allowedText = g_settings.alwaysGames; allowed = SplitList(allowedText); }
    const bool fullPath = exe.find_first_of(L"\\/") != std::wstring::npos;
    return core::ClassifyApp(exe, fullPath ? WindowsFolder() : std::wstring(), blocked, allowed);
}

bool IsExcluded(const std::wstring& exe) { return core::IsBlocked(AppVerdictFor(exe)); }

// The last app in front that Flatline left alone, for the report.
std::wstring g_lastSkippedApp;
core::AppVerdict g_lastSkippedVerdict = core::AppVerdict::Unlisted;

// The measured window's loaded DLLs, read once when it is first seen (a few
// milliseconds, read from outside: the game isn't paused). After that, DLL
// loads in the game arrive as ETW events and ask for one re-read
// (UpdateOverlayWatch), so nothing re-reads on a timer while a game runs.
struct ModuleCache {
    DWORD pid = 0;
    std::vector<std::wstring> paths;
    bool readable = true;    // False when anti-cheat blocks reading the game.
    unsigned version = 0;    // Changes on every read.
    ULONGLONG readAt = 0;
    int reads = 0;           // Reads for this process.
};
ModuleCache g_modules;

const ModuleCache& ReadGameModules(DWORD pid) {
    if (pid != g_modules.pid) g_modules.reads = 0;
    g_modules.pid = pid;
    g_modules.readable = spikebuster::pacer::ReadModulePaths(pid, g_modules.paths);
    ++g_modules.version;
    ++g_modules.reads;
    g_modules.readAt = GetTickCount64();
    return g_modules;
}

const ModuleCache& GameModules(DWORD pid) { return pid == g_modules.pid ? g_modules : ReadGameModules(pid); }

// Full-screen windows, games with a profile and the picked app are games. A
// smaller window counts when its process has a 3D runtime loaded and isn't a
// common desktop app, so browsing or Task Manager doesn't start frame tracing.
bool LooksLikeGame(HWND window, DWORD pid, const std::wstring& name, const std::wstring& path) {
    RECT rect{};
    MONITORINFO monitor{sizeof(monitor)};
    if (GetWindowRect(window, &rect) && GetMonitorInfoW(MonitorFromWindow(window, MONITOR_DEFAULTTONEAREST), &monitor) &&
        rect.left <= monitor.rcMonitor.left && rect.top <= monitor.rcMonitor.top &&
        rect.right >= monitor.rcMonitor.right && rect.bottom >= monitor.rcMonitor.bottom) return true;
    const auto lower = Lower(name);
    if (lower == Lower(g_pinnedExe) || g_gameRules.All().count(lower)) return true;
    static DWORD seenPid = 0;
    static unsigned seenVersion = 0;
    static bool cached = false;
    const auto& modules = GameModules(pid);
    // Not a game yet: its 3D runtime may still be loading, so look again every
    // 10 seconds for its first minute in front, then stop.
    if (!cached && seenPid == pid && modules.reads < 7 && GetTickCount64() - modules.readAt >= 10000) ReadGameModules(pid);
    if (pid != seenPid || modules.version != seenVersion) {
        seenPid = pid;
        seenVersion = modules.version;
        cached = core::LooksLikeWindowedGame(path, modules.paths);
    }
    return cached;
}

bool IsEligibleWindow(HWND window) {
    if (!window || window == g_settingsWindow || window == g_overlayWindow || !IsWindowVisible(window) || IsIconic(window)) return false;
    if (GetAncestor(window, GA_ROOT) != window) return false;
    const LONG_PTR exStyle = GetWindowLongPtrW(window, GWL_EXSTYLE);
    if (exStyle & WS_EX_TOOLWINDOW) return false;
    BOOL cloaked = FALSE;
    if (SUCCEEDED(DwmGetWindowAttribute(window, DWMWA_CLOAKED, &cloaked, sizeof(cloaked))) && cloaked) return false;
    DWORD pid = 0;
    GetWindowThreadProcessId(window, &pid);
    if (!pid || pid == GetCurrentProcessId()) return false;
    const auto path = ProcessPath(pid);
    if (path.empty()) return false;
    const auto name = std::filesystem::path(path).filename().wstring();
    // Windows, browsers, launchers and other desktop apps: no overlay, no measuring.
    const auto verdict = AppVerdictFor(path);
    if (core::IsBlocked(verdict)) {
        if (g_lastSkippedApp != name) { g_lastSkippedApp = name; g_lastSkippedVerdict = verdict; }
        return false;
    }
    RECT client{};
    if (!GetClientRect(window, &client) || client.right - client.left < 320 || client.bottom - client.top < 200) return false;
    return verdict == core::AppVerdict::UserAllowed || LooksLikeGame(window, pid, name, path);
}

HMONITOR MonitorByLargestIntersection(const RECT& windowRect) {
    struct Context { RECT window; HMONITOR best{}; long long area{}; } context{windowRect};
    EnumDisplayMonitors(nullptr, nullptr, [](HMONITOR monitor, HDC, LPRECT rect, LPARAM data) -> BOOL {
        auto& context = *reinterpret_cast<Context*>(data);
        RECT intersection{};
        if (IntersectRect(&intersection, &context.window, rect)) {
            const long long area = static_cast<long long>(intersection.right - intersection.left) * (intersection.bottom - intersection.top);
            if (area > context.area) { context.area = area; context.best = monitor; }
        }
        return TRUE;
    }, reinterpret_cast<LPARAM>(&context));
    return context.best ? context.best : MonitorFromRect(&windowRect, MONITOR_DEFAULTTONEAREST);
}

const wchar_t* ModeName(WindowMode mode) {
    switch (mode) {
    case WindowMode::Windowed: return L"Windowed";
    case WindowMode::Borderless: return L"Borderless";
    case WindowMode::LikelyExclusive: return L"Likely exclusive";
    default: return L"Unknown";
    }
}

// Highest refresh rate the display offers at its current resolution (144 on the
// S90F at 4K), cached per display and resolution: EnumDisplaySettings is slow.
int MaxRefreshHz(const wchar_t* device, const DEVMODEW& current) {
    static std::map<std::tuple<std::wstring, DWORD, DWORD>, int> cache;
    const auto key = std::make_tuple(std::wstring(device), current.dmPelsWidth, current.dmPelsHeight);
    if (const auto it = cache.find(key); it != cache.end()) return it->second;
    int best = static_cast<int>(current.dmDisplayFrequency);
    DEVMODEW mode{}; mode.dmSize = sizeof(mode);
    for (DWORD i = 0; EnumDisplaySettingsExW(device, i, &mode, 0); ++i) {
        if (mode.dmPelsWidth == current.dmPelsWidth && mode.dmPelsHeight == current.dmPelsHeight && mode.dmDisplayFrequency < 1000)
            best = std::max(best, static_cast<int>(mode.dmDisplayFrequency));
        mode = {}; mode.dmSize = sizeof(mode);
    }
    cache[key] = best;
    return best;
}

// The game's upscaler from its loaded DLLs (name, version and frame generation).
// Worked out again only when the module list changes (see ModuleCache).
std::wstring FileVersion(const std::wstring& path) {
    DWORD ignored = 0;
    const DWORD size = GetFileVersionInfoSizeW(path.c_str(), &ignored);
    if (!size) return {};
    std::vector<BYTE> data(size);
    VS_FIXEDFILEINFO* info = nullptr;
    UINT length = 0;
    if (!GetFileVersionInfoW(path.c_str(), 0, size, data.data()) || !VerQueryValueW(data.data(), L"\\", reinterpret_cast<void**>(&info), &length) || !info) return {};
    return std::to_wstring(HIWORD(info->dwFileVersionMS)) + L"." + std::to_wstring(LOWORD(info->dwFileVersionMS)) + L"." + std::to_wstring(HIWORD(info->dwFileVersionLS));
}

// The driver's newest DLSS file for `feature` ("dlss" or "dlssd") in
// %ProgramData%\NVIDIA\NGX\models\<feature>\versions\<n>\files\; empty when none.
std::wstring NewestDriverDlss(const wchar_t* feature) {
    PWSTR programData = nullptr;
    std::filesystem::path root;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_ProgramData, 0, nullptr, &programData)) && programData) root = programData;
    CoTaskMemFree(programData);
    if (root.empty()) return {};
    root = root / L"NVIDIA" / L"NGX" / L"models" / feature / L"versions";
    std::error_code ec;
    unsigned best = 0;
    std::filesystem::path bestDir;
    for (std::filesystem::directory_iterator it(root, ec), end; !ec && it != end; it.increment(ec)) {
        const unsigned n = core::DriverDlssFolderNumber(it->path().filename().wstring());
        if (n > best && it->is_directory(ec)) { best = n; bestDir = it->path(); }
    }
    if (!best) return {};
    for (std::filesystem::directory_iterator it(bestDir / L"files", ec), end; !ec && it != end; it.increment(ec))
        if (it->is_regular_file(ec)) return it->path().wstring();
    return (bestDir / L"").wstring();   // No file listed: the folder number still names the version.
}

// A driver DLSS file's version: its version resource, else its folder number.
std::wstring DriverDlssVersion(const std::wstring& path) {
    auto version = FileVersion(path);
    return version.empty() ? core::DriverDlssFolderVersion(path) : version;
}

struct GameUpscalerInfo {
    std::wstring first;    // "DLSS 310.4.0 (driver)"
    std::wstring second;   // "RR + FG"
    int parts = 0;         // core::kDriverDlss*: DLSS parts the game has loaded.
    unsigned modulesVersion = 0;
};

// `driverMask` (core::kDriverDlss*) is the driver profile's DLSS override for this game.
const GameUpscalerInfo& GameUpscaler(DWORD pid, int driverMask) {
    static DWORD cachedPid = 0;
    static unsigned cachedVersion = 0;
    static int cachedMask = -1;
    static GameUpscalerInfo cached;
    const auto& modules = GameModules(pid);
    if (pid != cachedPid || modules.version != cachedVersion || driverMask != cachedMask) {
        cachedPid = pid;
        cachedVersion = modules.version;
        cachedMask = driverMask;
        const auto found = core::DetectUpscaler(modules.paths);
        cached = {};
        cached.modulesVersion = modules.version;
        if (found.name == L"DLSS") {
            if (found.superResolution) cached.parts |= core::kDriverDlssSr;
            if (found.rayReconstruction) cached.parts |= core::kDriverDlssRr;
        }
        if (found.frameGeneration && (found.name.empty() || found.name == L"DLSS")) cached.parts |= core::kDriverDlssFg;
        if (!found.name.empty()) {
            cached.first = found.name;
            // With the override on, the driver loads its own newest DLSS, not the game's file.
            std::wstring driverFile = found.driverModulePath;
            if (driverFile.empty() && found.name == L"DLSS") {
                const bool rrOnly = core::LowerName(found.modulePath).ends_with(L"nvngx_dlssd.dll");
                if (!rrOnly && (driverMask & core::kDriverDlssSr)) driverFile = NewestDriverDlss(L"dlss");
                else if (rrOnly && (driverMask & core::kDriverDlssRr)) driverFile = NewestDriverDlss(L"dlssd");
            }
            const auto version = driverFile.empty() ? FileVersion(found.modulePath) : DriverDlssVersion(driverFile);
            if (!version.empty()) cached.first += L" " + version;
            if (!driverFile.empty()) cached.first += L" (driver)";
        }
        std::wstring extras;
        if (found.rayReconstruction) extras += L"RR";
        if (found.frameGeneration) extras += (extras.empty() ? L"" : L" + ") + std::wstring(L"FG");
        cached.second = extras;
        if (cached.first.empty() && !extras.empty()) { cached.first = L"Frame generation"; cached.second.clear(); }
    }
    return cached;
}

// ---------------------------------------------------------------------------
// Other overlays and frame tools beside the game (core/overlays.h).
//
// Checked once when a game is first measured: one process list and the game's
// module list (already read above). After that nothing polls: process starts
// and stops anywhere, and DLL loads in the game, arrive with the ETW frame
// events Flatline already receives. Only when the ETW session isn't running is
// the process list read again, every 30 seconds. The overlay windows over the
// game are looked at only when the display path turns composed.
// ---------------------------------------------------------------------------
struct OverlayWatch {
    DWORD pid = 0;
    HWND window{};
    std::map<DWORD, core::OverlayId> processes;   // Process id -> tool.
    std::vector<DWORD> rtssLoaders;               // RTSSHooksLoader, closed with RTSS.
    std::set<core::OverlayId> modules;
    unsigned modulesVersion = 0;
    uint32_t frameGenTools = 0;   // core::FrameGenTool bits of those DLLs (2.02).
    bool modulesReadable = true;
    std::set<core::OverlayId> windows;
    bool composed = false;
    int rtssLimit = -1;
    ULONGLONG rereadAt = 0;   // A watched DLL loaded: read the module list again then.
    ULONGLONG polledAt = 0;   // Without ETW events only.
    ULONGLONG startedAt = 0;
    unsigned imageEvents = 0; // DLL load events seen for this game (shown in the report).
    int fallbackReads = 0;
    bool phosphor = false;    // Phosphor's filter module is in the game (latency comparison).
    std::set<core::HdrTool> hdrTools;   // RenoDX, Luma... in the game (1.41, HDR tab).
    std::map<DWORD, std::wstring> sensorApps;   // Background sensor/RGB apps (1.47): process id -> name.
    bool fossilizeChecked = false;  // The game's environment was read once for Steam Fossilize (1.47).
    bool fossilizeEveryFrame = false;
    bool fthActive = false;         // Read once per game (1.47).
    int gameModeListed = -1;
    std::vector<core::OverlayFinding> findings;
} g_overlays;

void ScanOverlayProcesses() {
    g_overlays.processes.clear();
    g_overlays.rtssLoaders.clear();
    g_overlays.sensorApps.clear();
    HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snapshot == INVALID_HANDLE_VALUE) return;
    PROCESSENTRY32W entry{};
    entry.dwSize = sizeof(entry);
    for (BOOL more = Process32FirstW(snapshot, &entry); more; more = Process32NextW(snapshot, &entry)) {
        const auto exe = core::LowerName(entry.szExeFile);
        if (const auto id = core::OverlayFromProcess(exe)) g_overlays.processes[entry.th32ProcessID] = *id;
        else if (exe == L"rtsshooksloader64.exe" || exe == L"rtsshooksloader.exe") g_overlays.rtssLoaders.push_back(entry.th32ProcessID);
        else if (const auto app = core::SensorAppFromProcess(exe)) g_overlays.sensorApps[entry.th32ProcessID] = *app;
    }
    CloseHandle(snapshot);
}

bool OverlayRunning(core::OverlayId id) {
    for (const auto& [pid, tool] : g_overlays.processes) if (tool == id) return true;
    return false;
}

// RTSS's frame limit for this game, read (never written) from its own profile
// files next to RTSS.exe: Profiles\<game>.exe.cfg, else Profiles\Global.
// 0 means no limit, -1 unknown.
int ReadRtssLimit(const std::wstring& gameExe) {
    DWORD rtssPid = 0;
    for (const auto& [pid, tool] : g_overlays.processes) if (tool == core::OverlayId::Rtss) { rtssPid = pid; break; }
    if (!rtssPid) return -1;
    HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, rtssPid);
    if (!process) return -1;
    wchar_t path[MAX_PATH * 2]{};
    DWORD size = static_cast<DWORD>(std::size(path));
    const bool ok = QueryFullProcessImageNameW(process, 0, path, &size);
    CloseHandle(process);
    if (!ok) return -1;
    const auto profiles = std::filesystem::path(path).parent_path() / L"Profiles";
    for (const auto& file : {profiles / (gameExe + L".cfg"), profiles / L"Global"}) {
        if (gameExe.empty() && file.filename() != L"Global") continue;
        std::error_code error;
        if (!std::filesystem::exists(file, error)) continue;
        const int limit = static_cast<int>(GetPrivateProfileIntW(L"Framerate", L"Limit", -1, file.c_str()));
        if (limit < 0) continue;
        const int denominator = static_cast<int>(GetPrivateProfileIntW(L"Framerate", L"LimitDenominator", 1, file.c_str()));
        return core::RtssLimitFps(limit, denominator);
    }
    return -1;
}

// A DLL's product name (or description), lower case, for proxy DLLs only.
std::wstring FileProduct(const std::wstring& path) {
    DWORD ignored = 0;
    const DWORD size = GetFileVersionInfoSizeW(path.c_str(), &ignored);
    if (!size) return {};
    std::vector<BYTE> data(size);
    if (!GetFileVersionInfoW(path.c_str(), 0, size, data.data())) return {};
    struct Translation { WORD language, codePage; }* translations = nullptr;
    UINT length = 0;
    if (!VerQueryValueW(data.data(), L"\\VarFileInfo\\Translation", reinterpret_cast<void**>(&translations), &length) || length < sizeof(Translation)) return {};
    std::wstring text;
    for (const wchar_t* field : {L"ProductName", L"FileDescription"}) {
        wchar_t key[96];
        swprintf_s(key, L"\\StringFileInfo\\%04x%04x\\%s", translations[0].language, translations[0].codePage, field);
        wchar_t* value = nullptr;
        UINT chars = 0;
        if (VerQueryValueW(data.data(), key, reinterpret_cast<void**>(&value), &chars) && value && chars) text += std::wstring(value) + L" ";
    }
    return core::LowerName(text);
}

void WatchReflex(DWORD pid, const std::vector<std::wstring>& modules);

// The environment block of a 64-bit game ("NAME=value\0...\0\0"), read from its
// process parameters; empty for 32-bit games, protected games or on any error.
// Read once per game, only when Steam's shader recorder is loaded in it (1.47).
std::wstring ReadProcessEnvironment(DWORD pid) {
    using QueryFn = LONG(WINAPI*)(HANDLE, int, void*, ULONG, ULONG*);
    static const auto query = reinterpret_cast<QueryFn>(GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "NtQueryInformationProcess"));
    if (!query || !pid) return {};
    HANDLE process = OpenProcess(PROCESS_QUERY_INFORMATION | PROCESS_VM_READ, FALSE, pid);
    if (!process) return {};
    std::wstring block;
    BOOL wow64 = FALSE;
    struct BasicInfo { void* reserved1; void* peb; void* reserved2[2]; ULONG_PTR pid; void* reserved3; } info{};
    if (IsWow64Process(process, &wow64) && !wow64 && query(process, 0 /* ProcessBasicInformation */, &info, sizeof(info), nullptr) >= 0 && info.peb) {
        auto read = [&](ULONG_PTR address, void* out, SIZE_T size) {
            SIZE_T done = 0;
            return ReadProcessMemory(process, reinterpret_cast<const void*>(address), out, size, &done) && done == size;
        };
        ULONG_PTR params = 0, environment = 0, size = 0;
        // 64-bit layouts: PEB.ProcessParameters at 0x20; RTL_USER_PROCESS_PARAMETERS.Environment
        // at 0x80 and EnvironmentSize at 0x3F0 (Windows 8.1 and later).
        if (read(reinterpret_cast<ULONG_PTR>(info.peb) + 0x20, &params, sizeof(params)) && params &&
            read(params + 0x80, &environment, sizeof(environment)) && environment &&
            read(params + 0x3F0, &size, sizeof(size)) && size >= sizeof(wchar_t) && size <= (ULONG_PTR{1} << 20)) {
            block.resize(size / sizeof(wchar_t));
            if (!read(environment, block.data(), block.size() * sizeof(wchar_t))) block.clear();
        }
    }
    CloseHandle(process);
    return block;
}

// Windows' Fault Tolerant Heap list (HKLM\SOFTWARE\Microsoft\FTH\State): its value names are
// the full paths of programs it added crash checks to. Read only, once per game (1.47).
std::vector<std::wstring> ReadFthList() {
    std::vector<std::wstring> paths;
    HKEY key{};
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, L"SOFTWARE\\Microsoft\\FTH\\State", 0, KEY_READ | KEY_WOW64_64KEY, &key) != ERROR_SUCCESS) return paths;
    for (DWORD i = 0;; ++i) {
        wchar_t name[1024];
        DWORD length = static_cast<DWORD>(std::size(name));
        if (RegEnumValueW(key, i, name, &length, nullptr, nullptr, nullptr, nullptr) != ERROR_SUCCESS) break;
        paths.emplace_back(name, length);
    }
    RegCloseKey(key);
    return paths;
}

// Whether this game is on Windows' own list of games, which decides if Game Mode turns
// on for it (HKCU\System\GameConfigStore\Children\*\MatchedExeFullPath). -1 when
// Game Mode is switched off or the list can't be read. Read only, once per game (1.47).
int ReadGameModeListed(const std::wstring& gamePath) {
    if (gamePath.empty()) return -1;
    DWORD autoGameMode = 1, size = sizeof(autoGameMode);
    if (RegGetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\GameBar", L"AutoGameModeEnabled", RRF_RT_REG_DWORD, nullptr, &autoGameMode, &size) == ERROR_SUCCESS &&
        autoGameMode == 0)
        return -1;
    HKEY children{};
    if (RegOpenKeyExW(HKEY_CURRENT_USER, L"System\\GameConfigStore\\Children", 0, KEY_READ, &children) != ERROR_SUCCESS) return -1;
    const auto game = core::LowerName(gamePath);
    int listed = 0;
    for (DWORD i = 0; listed == 0; ++i) {
        wchar_t sub[256];
        DWORD length = static_cast<DWORD>(std::size(sub));
        if (RegEnumKeyExW(children, i, sub, &length, nullptr, nullptr, nullptr, nullptr) != ERROR_SUCCESS) break;
        wchar_t path[1024]{};
        DWORD bytes = sizeof(path);
        if (RegGetValueW(children, sub, L"MatchedExeFullPath", RRF_RT_REG_SZ, nullptr, path, &bytes) == ERROR_SUCCESS && core::LowerName(path) == game)
            listed = 1;
    }
    RegCloseKey(children);
    return listed;
}

void ClassifyGameModules() {
    static const std::wstring windowsFolder = [] {
        wchar_t folder[MAX_PATH]{};
        GetSystemWindowsDirectoryW(folder, MAX_PATH);
        return core::LowerName(folder) + L"\\";
    }();
    const auto& modules = GameModules(g_overlays.pid);
    g_overlays.modules.clear();
    g_overlays.hdrTools.clear();
    bool phosphor = false;
    g_overlays.modulesReadable = modules.readable;
    g_overlays.modulesVersion = modules.version;
    g_overlays.frameGenTools = modules.readable ? core::FrameGenToolsFromModules(modules.paths) : core::kFrameGenUnreadable;
    for (const auto& path : modules.paths) {
        const auto lower = core::LowerName(path);
        const auto slash = lower.find_last_of(L"\\/");
        const auto file = slash == std::wstring::npos ? lower : lower.substr(slash + 1);
        // Proxy DLLs from outside the Windows folder: their file says what they are.
        const bool proxy = core::IsProxyDllName(file) && lower.rfind(windowsFolder, 0) != 0;
        if (const auto id = core::OverlayFromModulePath(lower, proxy ? FileProduct(path) : std::wstring())) g_overlays.modules.insert(*id);
        if (core::IsPhosphorModuleName(file)) phosphor = true;
        if (const auto tool = core::HdrToolFromModule(file)) g_overlays.hdrTools.insert(*tool);
    }
    g_overlays.phosphor = phosphor;
    WatchReflex(g_overlays.pid, modules.paths);
    // Steam's shader recorder is in the game: read the game's environment once to see
    // whether Steam turned on its every-frame mode (1.47). Only while the layer is loaded.
    if (g_overlays.modules.count(core::OverlayId::SteamFossilize) && !g_overlays.fossilizeChecked) {
        g_overlays.fossilizeChecked = true;
        g_overlays.fossilizeEveryFrame = core::FossilizeEveryFrame(ReadProcessEnvironment(g_overlays.pid));
    }
}

// ---------------------------------------------------------------------------
// NVIDIA Reflex in the game (1.38, see core/reflex.h): from its DLLs at once, from
// its own files on a background thread, and from Reflex markers while it runs.
// The Overlay tab's "PC latency (Reflex)" choice is grayed out without it.
// ---------------------------------------------------------------------------

struct ReflexWatch {
    DWORD pid = 0;
    core::ReflexState state;
} g_reflex;

void ReflexChanged();
void ApplyGpuCut();

core::ReflexSupport CurrentReflex() { return g_reflex.pid ? g_reflex.state.Support() : core::ReflexSupport::Unknown; }
bool ReflexMissing() { return CurrentReflex() == core::ReflexSupport::No; }

void WatchReflex(DWORD pid, const std::vector<std::wstring>& modules) {
    bool changed = false;
    if (pid != g_reflex.pid) {
        g_reflex = {};
        g_reflex.pid = pid;
        changed = true;
        if (pid) {
            static const std::wstring windowsFolder = [] {
                wchar_t folder[MAX_PATH]{};
                GetSystemWindowsDirectoryW(folder, MAX_PATH);
                return core::LowerName(folder) + L"\\";
            }();
            const auto exe = ProcessPath(pid);
            std::vector<std::wstring> files;
            if (!exe.empty()) {
                files.push_back(exe);
                const auto folder = core::GameInstallFolder(exe);
                for (const auto& module : modules)
                    if (core::IsGameOwnModule(module, folder, windowsFolder) && core::LowerName(module) != core::LowerName(exe)) files.push_back(module);
            }
            // No path (a protected process): stay unsure rather than gray out a choice that may work.
            if (!files.empty()) spikebuster::reflex::StartScan(g_settingsWindow, kReflexScanMessage, pid, std::move(files));
        }
    }
    const auto sign = pid ? core::ReflexSignFromModules(modules) : core::ReflexSign::None;
    if (sign != g_reflex.state.moduleSign) { g_reflex.state.moduleSign = sign; changed = true; }
    if (changed) ReflexChanged();
}

void HandleReflexScan(DWORD pid) {
    bool found = false;
    if (pid != g_reflex.pid || !spikebuster::reflex::TakeResult(pid, found)) return;
    g_reflex.state.filesRead = true;
    g_reflex.state.fileSign = found ? core::ReflexSign::GameFiles : core::ReflexSign::None;
    ReflexChanged();
}

void NoteReflexMarkers(DWORD pid, bool markers) {
    if (!markers || !pid || pid != g_reflex.pid || g_reflex.state.markers) return;
    g_reflex.state.markers = true;
    ReflexChanged();
}

// One line for the report and the tooltips.
std::wstring ReflexStatusText() {
    switch (CurrentReflex()) {
    case core::ReflexSupport::Yes: return std::wstring(L"found (") + core::ReflexSignText(g_reflex.state.Sign()) + L")";
    case core::ReflexSupport::No: return L"not found";
    default: return g_reflex.pid ? L"checking" : L"no game";
    }
}

constexpr int kIdLatencyShowPc = kIdLatencyShowFirst + 1 + static_cast<int>(core::LatencyMetric::Pc);
bool FrameGenMissing();
bool IsSoftDisabled(int id) {
    return (id == kIdLatencyShowPc && ReflexMissing()) || (id == kIdItemFirst + static_cast<int>(OsdItem::RealFps) && FrameGenMissing());
}

// The PC latency choice's tooltip: what it is, then what Flatline knows about this game.
std::wstring PcLatencyTip() {
    std::wstring tip = core::LatencyMetricTip(core::LatencyMetric::Pc);
    switch (CurrentReflex()) {
    case core::ReflexSupport::Yes: return tip + L"\nNVIDIA Reflex found in this game.";
    case core::ReflexSupport::No: return L"NVIDIA Reflex wasn't found in this game, so there is no PC latency.";
    default: return tip + (g_reflex.pid ? L"\nChecking this game for NVIDIA Reflex…" : L"");
    }
}

void ReflexChanged() {
    ApplyGpuCut();
    if (!g_settingsWindow) return;
    HWND button = g_controls.latencyShow[1 + static_cast<size_t>(core::LatencyMetric::Pc)];
    if (button && g_tooltip) {
        static std::wstring tip;
        tip = PcLatencyTip();
        TOOLINFOW info{sizeof(info)};
        info.hwnd = GetParent(button);
        info.uId = reinterpret_cast<UINT_PTR>(button);
        info.lpszText = tip.data();
        SendMessageW(g_tooltip, TTM_UPDATETIPTEXTW, 0, reinterpret_cast<LPARAM>(&info));
        // The reason in the label too, not only on hover.
        SetWindowTextW(button, ReflexMissing() ? L"PC latency (no Reflex here)" : core::LatencyMetricName(core::LatencyMetric::Pc));
        InvalidateRect(button, nullptr, FALSE);
    }
    if (g_controls.latencyTable) InvalidateRect(g_controls.latencyTable, nullptr, FALSE);
    RenderOverlay();
}

// ---------------------------------------------------------------------------
// Real and generated FPS (2.02, see core/frame_gen.h). The Overlay tab's choice is
// grayed out in a game where nothing can generate frames, and the overlay leaves its rows out.
// ---------------------------------------------------------------------------

// What could generate frames in the watched game; 0 without a game too.
uint32_t FrameGenTools() {
    if (!g_overlays.pid) return 0;
    uint32_t tools = g_overlays.frameGenTools;
    if (OverlayRunning(core::OverlayId::LosslessScaling)) tools |= core::kFrameGenLossless;
    if (g_otherGpu.vendor == core::OtherVendor::Amd) tools |= core::kFrameGenAmdDriver;
    return tools;
}
bool FrameGenMissing() { return g_overlays.pid && !FrameGenTools(); }

std::wstring FrameGenTip() {
    if (FrameGenMissing()) return L"This game has no generated frames to tell apart.";
    return L"Splits the frame rate into frames the game draws and frames added by DLSS, FSR, Smooth Motion or Lossless Scaling.";
}

// The choice and its tooltip follow the game.
void SyncFrameGenChoice() {
    static int shown = -1;
    const int missing = FrameGenMissing() ? 1 : 0;
    HWND box = g_controls.items[static_cast<size_t>(OsdItem::RealFps)];
    if (missing == shown || !box || !g_tooltip) return;
    shown = missing;
    static std::wstring tip;
    tip = FrameGenTip();
    TOOLINFOW info{sizeof(info)};
    info.hwnd = GetParent(box);
    info.uId = reinterpret_cast<UINT_PTR>(box);
    info.lpszText = tip.data();
    SendMessageW(g_tooltip, TTM_UPDATETIPTEXTW, 0, reinterpret_cast<LPARAM>(&info));
    InvalidateRect(box, nullptr, FALSE);
}

// Overlay apps' windows above the game in the Z order, covering part of it.
std::set<core::OverlayId> OverlayWindowsOverGame(HWND game) {
    std::set<core::OverlayId> found;
    RECT gameRect{};
    if (!game || !GetWindowRect(game, &gameRect)) return found;
    int count = 0;
    for (HWND w = GetWindow(game, GW_HWNDPREV); w && count < 256; w = GetWindow(w, GW_HWNDPREV), ++count) {
        if (!IsWindowVisible(w) || IsIconic(w)) continue;
        BOOL cloaked = FALSE;
        if (SUCCEEDED(DwmGetWindowAttribute(w, DWMWA_CLOAKED, &cloaked, sizeof(cloaked))) && cloaked) continue;
        RECT rect{}, overlap{};
        if (!GetWindowRect(w, &rect) || !IntersectRect(&overlap, &rect, &gameRect)) continue;
        DWORD pid = 0;
        GetWindowThreadProcessId(w, &pid);
        if (!pid || pid == GetCurrentProcessId()) continue;
        if (const auto id = core::OverlayFromWindowProcess(core::LowerName(ProcessName(pid)))) found.insert(*id);
    }
    return found;
}

void RecomputeOverlays(bool newGame) {
    core::OverlayState state;
    for (const auto& [pid, tool] : g_overlays.processes) state.processes.insert(tool);
    state.modules = g_overlays.modules;
    state.windowsOverGame = g_overlays.windows;
    state.modulesReadable = g_overlays.modulesReadable;
    state.composed = g_overlays.composed;
    state.rtssLimitFps = g_overlays.rtssLimit;
    for (const auto& [pid, name] : g_overlays.sensorApps) state.sensorApps.insert(name);
    state.fossilizeEveryFrame = g_overlays.fossilizeEveryFrame;
    state.fthActive = g_overlays.fthActive;
    state.gameModeListed = g_overlays.gameModeListed;
    // Phosphor (1.56): what its filter costs, read from its status block in the game.
    if (g_overlays.phosphor) {
        spikebuster::phosphor::StatusReader reader;
        if (reader.Open(g_overlays.pid)) {
            const auto status = reader.Read();
            if (status.valid) { state.phosphorFilter = status.drawing ? 1 : 0; state.phosphorGpuMs = status.gpuMs; }
        }
    }
    g_overlays.findings = core::AssessOverlays(state);

    std::vector<ConflictingTool> closable;
    std::vector<std::wstring> names;
    for (const auto& f : g_overlays.findings) {
        if (f.kind != core::OverlayKind::Conflict) continue;
        names.push_back(core::OverlayName(f.id));
        if (!f.closable) continue;
        for (const auto& [pid, tool] : g_overlays.processes) if (tool == f.id) closable.push_back({core::OverlayName(f.id), pid});
        if (f.id == core::OverlayId::Rtss) for (DWORD pid : g_overlays.rtssLoaders) closable.push_back({L"", pid});
    }
    const auto text = core::ConflictNames(g_overlays.findings);
    const bool changed = text != g_conflictNames;
    g_conflicts = std::move(closable);
    g_conflictNames = text;
    g_conflictCount = names.size();
    g_conflictShort = names.empty() ? L"" : names.size() == 1 ? names[0] : names.size() == 2 ? names[0] + L" + " + names[1]
                    : std::to_wstring(names.size()) + L" frame tools";
    // Say so in the game for 15 seconds when a game starts with them running, or they start.
    if (!text.empty() && (newGame || changed)) { g_conflictNoticeUntil = GetTickCount64() + 15000; RenderOverlay(); }
    if (changed) UpdateLimiterUi();
}

void ResetOverlayWatch() {
    g_overlays = {};
    WatchReflex(0, {});
    if (!g_conflictNames.empty()) RecomputeOverlays(false);
    SyncFrameGenChoice();
}

void RecheckOverlayBlocks();   // 1.48 Experimental.

// Called with each measurement of the game. Cheap unless something changed.
void UpdateOverlayWatch(HWND window, DWORD pid, const std::wstring& exe, const std::wstring& presentationModel, bool etwRunning) {
    const ULONGLONG now = GetTickCount64();
    const bool newGame = pid != g_overlays.pid;
    bool changed = newGame;
    if (newGame) {
        g_overlays = {};
        g_overlays.pid = pid;
        spikebuster::TakePresentationSystemEvents();   // Belong to the last game.
        ScanOverlayProcesses();
        g_overlays.rtssLimit = ReadRtssLimit(core::LowerName(exe));
        g_overlays.polledAt = now;
        g_overlays.startedAt = now;
        const auto gamePath = ProcessPath(pid);
        g_overlays.fthActive = core::FthListsGame(ReadFthList(), gamePath);
        g_overlays.gameModeListed = ReadGameModeListed(gamePath);
        RecheckOverlayBlocks();   // 1.48 Experimental: a few permission reads, only with the feature on.
    } else {
        for (const auto& e : spikebuster::TakePresentationSystemEvents()) {
            using Type = spikebuster::EtwSystemEvent::Type;
            if (e.type == Type::ProcessStart) {
                const auto name = core::LowerName(e.imageName);
                if (const auto id = core::OverlayFromProcess(name)) {
                    g_overlays.processes[e.processId] = *id;
                    if (*id == core::OverlayId::Rtss) g_overlays.rtssLimit = ReadRtssLimit(core::LowerName(exe));
                    changed = true;
                } else if (name == L"rtsshooksloader64.exe" || name == L"rtsshooksloader.exe") {
                    g_overlays.rtssLoaders.push_back(e.processId);
                } else if (const auto app = core::SensorAppFromProcess(name)) {
                    g_overlays.sensorApps[e.processId] = *app;
                    changed = true;
                }
            } else if (e.type == Type::ProcessStop) {
                if (g_overlays.processes.erase(e.processId)) changed = true;
                if (g_overlays.sensorApps.erase(e.processId)) changed = true;
                std::erase(g_overlays.rtssLoaders, e.processId);
            } else if (e.processId == pid) {
                ++g_overlays.imageEvents;
                // Several DLLs load together: read the list once they've settled.
                if ((e.imageName.empty() || core::IsWatchedModuleName(core::LowerName(e.imageName))) && !g_overlays.rereadAt)
                    g_overlays.rereadAt = now + 1500;
            }
        }
        // No DLL load events at all (Windows didn't allow them): read the list
        // again 30 seconds and 2 minutes after the game was first seen, then stop.
        if (!g_overlays.imageEvents && g_overlays.fallbackReads < 2 &&
            now - g_overlays.startedAt >= (g_overlays.fallbackReads == 0 ? 30000ull : 120000ull)) {
            ++g_overlays.fallbackReads;
            if (!g_overlays.rereadAt) g_overlays.rereadAt = now;
        }
        if (!etwRunning && now - g_overlays.polledAt >= 30000) {
            ScanOverlayProcesses();
            g_overlays.polledAt = now;
            changed = true;
        }
    }
    g_overlays.window = window;
    if (g_overlays.rereadAt && now >= g_overlays.rereadAt) {
        g_overlays.rereadAt = 0;
        ReadGameModules(pid);
    }
    if (newGame || GameModules(pid).version != g_overlays.modulesVersion) {
        ClassifyGameModules();
        changed = true;
    }
    const bool composed = presentationModel.rfind(L"Composed", 0) == 0;
    if (composed != g_overlays.composed) {
        g_overlays.composed = composed;
        g_overlays.windows = composed ? OverlayWindowsOverGame(window) : std::set<core::OverlayId>{};
        changed = true;
    }
    if (changed) { RecomputeOverlays(newGame); SyncFrameGenChoice(); }
}

// The "Check other apps" button and the status line: look at everything again now.
void RefreshOverlaysNow() {
    if (!g_overlays.pid) return;
    ScanOverlayProcesses();
    g_overlays.rtssLimit = ReadRtssLimit(core::LowerName(ProcessName(g_overlays.pid)));
    g_overlays.polledAt = GetTickCount64();
    ReadGameModules(g_overlays.pid);
    ClassifyGameModules();
    g_overlays.windows = OverlayWindowsOverGame(g_overlays.window);
    RecomputeOverlays(false);
    SyncFrameGenChoice();
}

// Asks the driver what it did with DLSS in the game: when its DLLs change, then
// every 5 seconds at most 6 times until each loaded part has been created.
void AskNgxState(DWORD pid, int parts, unsigned modulesVersion) {
    if (!parts || !spikebuster::nvidia::Driver().available) return;
    const ULONGLONG now = GetTickCount64();
    if (pid != g_ngx.pid) { g_ngx = {}; g_ngx.pid = pid; }
    const bool changed = !g_ngx.asks || modulesVersion != g_ngx.modulesVersion;
    const bool waiting = (g_ngx.createdMask & parts) != parts && g_ngx.asks < 6 && now - g_ngx.askedAt >= 5000;
    if (!changed && !waiting) return;
    if (changed) g_ngx.asks = 0;
    g_ngx.modulesVersion = modulesVersion;
    g_ngx.askedAt = now;
    ++g_ngx.asks;
    spikebuster::nvidia::RequestNgxState(pid);
}

Snapshot Measure(HWND window) {
    Snapshot s;
    if (!IsEligibleWindow(window)) return s;
    RECT outer{}, client{};
    if (!GetWindowRect(window, &outer) || !GetClientRect(window, &client)) return s;
    POINT topLeft{client.left, client.top}, bottomRight{client.right, client.bottom};
    ClientToScreen(window, &topLeft);
    ClientToScreen(window, &bottomRight);
    RECT clientScreen{topLeft.x, topLeft.y, bottomRight.x, bottomRight.y};
    s.monitor = MonitorByLargestIntersection(clientScreen);
    MONITORINFOEXW monitorInfo{sizeof(monitorInfo)};
    if (!GetMonitorInfoW(s.monitor, &monitorInfo)) return s;
    DEVMODEW current{}; current.dmSize = sizeof(current);
    DEVMODEW configured{}; configured.dmSize = sizeof(configured);
    if (!EnumDisplaySettingsExW(monitorInfo.szDevice, ENUM_CURRENT_SETTINGS, &current, 0)) return s;
    if (!EnumDisplaySettingsExW(monitorInfo.szDevice, ENUM_REGISTRY_SETTINGS, &configured, 0)) configured = current;
    DWORD pid = 0;
    GetWindowThreadProcessId(window, &pid);
    std::array<wchar_t, 512> title{};
    GetWindowTextW(window, title.data(), static_cast<int>(title.size()));
    s.processId = pid;
    s.processName = ProcessName(pid);
    s.title = title.data();
    s.displayId = monitorInfo.szDevice;
    s.displayWidth = static_cast<int>(current.dmPelsWidth);
    s.displayHeight = static_cast<int>(current.dmPelsHeight);
    s.targetWidth = static_cast<int>(configured.dmPelsWidth);
    s.targetHeight = static_cast<int>(configured.dmPelsHeight);
    s.refreshNumerator = static_cast<int>(current.dmDisplayFrequency);
    s.maxRefreshHz = MaxRefreshHz(monitorInfo.szDevice, current);
    s.clientWidth = client.right - client.left;
    s.clientHeight = client.bottom - client.top;
    s.dpi = GetDpiForWindow(window);
    if (!s.dpi) s.dpi = 96;
    constexpr int tolerance = 2;
    const bool fillsMonitor = abs(clientScreen.left - monitorInfo.rcMonitor.left) <= tolerance &&
        abs(clientScreen.top - monitorInfo.rcMonitor.top) <= tolerance &&
        abs(clientScreen.right - monitorInfo.rcMonitor.right) <= tolerance &&
        abs(clientScreen.bottom - monitorInfo.rcMonitor.bottom) <= tolerance;
    s.lowerDisplayMode = static_cast<long long>(s.displayWidth) * s.displayHeight < static_cast<long long>(s.targetWidth) * s.targetHeight;
    if (fillsMonitor && s.lowerDisplayMode) s.mode = WindowMode::LikelyExclusive;
    else if (fillsMonitor) s.mode = WindowMode::Borderless;
    else s.mode = WindowMode::Windowed;
    spikebuster::SetPresentationEtwTarget(pid);
    const auto etw = spikebuster::ReadPresentationEtw();
    const auto telemetry = spikebuster::ReadAdapterTelemetry(pid);
    s.presentWidth = etw.presentMeasured ? etw.presentWidth : telemetry.presentWidth;
    s.presentHeight = etw.presentMeasured ? etw.presentHeight : telemetry.presentHeight;
    s.renderWidth = telemetry.renderWidth;
    s.renderHeight = telemetry.renderHeight;
    s.outputWidth = telemetry.outputWidth;
    s.outputHeight = telemetry.outputHeight;
    s.presentReported = etw.presentMeasured || telemetry.presentReported;
    s.presentEtwMeasured = etw.presentMeasured;
    s.renderReported = telemetry.renderReported;
    s.outputReported = telemetry.outputReported;
    s.upscaler = telemetry.upscaler;
    s.upscalerMode = telemetry.upscalerMode;
    int dlssParts = 0;        // core::kDriverDlss*: DLSS parts the game has loaded.
    int gamePresetKind = 0;   // The live limiter's preset hint: core::kPacerUpscalerDlss or DlssRr.
    int gamePreset = -1;
    if (s.upscaler.empty()) {
        const int driverMask = (pid == g_limiterPid ? g_dlssDriverMask : 0) | (pid == g_ngx.pid ? g_ngx.driverMask : 0);
        const auto& found = GameUpscaler(pid, driverMask);
        s.upscaler = found.first;
        s.upscalerMode = found.second;
        dlssParts = found.parts;
        AskNgxState(pid, found.parts, found.modulesVersion);
    }
    // The live limiter's DLL reads DLSS and XeSS from inside the game.
    if (spikebuster::pacer::AttachedProcess() == pid) {
        const auto live = spikebuster::pacer::Status();
        const bool hooked = live.state == spikebuster::pacer::HostState::Running && live.dllVersion >= 11200;
        const bool recent = live.upscaleTickMs && GetTickCount64() - live.upscaleTickMs < 2000;
        if (hooked && recent && live.renderWidth && live.renderHeight) {
            s.renderWidth = static_cast<int>(live.renderWidth);
            s.renderHeight = static_cast<int>(live.renderHeight);
            s.renderReported = true;
            s.renderFromGame = true;
            if (live.outputWidth && live.outputHeight) {
                s.outputWidth = static_cast<int>(live.outputWidth);
                s.outputHeight = static_cast<int>(live.outputHeight);
                s.outputReported = true;
            }
            const bool dlss = live.upscaler != core::kPacerUpscalerXess;
            if (s.upscaler.empty()) s.upscaler = dlss ? L"DLSS" : L"XeSS";
            s.upscalerQuality = core::UpscalerQualityName(live.upscalerQuality, dlss);
            if (s.upscalerQuality.empty()) s.upscalerQuality = L"—";
            // The preset line is put together below, with the driver's presets.
            if (dlss) { gamePresetKind = static_cast<int>(live.upscaler); gamePreset = live.upscalerPreset; s.upscalerPreset = L"—"; }
        } else if (hooked && !recent && !s.renderReported && (s.upscaler.empty() || s.upscaler.rfind(L"DLSS", 0) == 0 || s.upscaler.rfind(L"XeSS", 0) == 0)) {
            // DLSS and XeSS are watched and idle; FSR and a game's own scaler are not seen, so they stay unknown.
            s.renderNative = true;
            if (!s.upscaler.empty() && s.upscaler != L"Frame generation") {
                s.upscalerQuality = L"Off";
                if (s.upscaler.rfind(L"DLSS", 0) == 0) s.upscalerPreset = L"—";
            }
        }
    }
    // PRESET: each DLSS part in use, from what the driver applied, what the NVIDIA
    // app or DLSSX forces, or the game's own choice (live limiter only).
    if (gamePresetKind == core::kPacerUpscalerDlss) dlssParts |= core::kDriverDlssSr;
    if (gamePresetKind == core::kPacerUpscalerDlssRr) dlssParts |= core::kDriverDlssRr;
    if (dlssParts) {
        const bool ngx = pid == g_ngx.pid && g_ngx.read;
        const bool profile = pid == g_limiterPid;
        auto source = [&](int part, int applied, int forced, int kind) {
            core::DlssPresetSource src;
            src.used = (dlssParts & part) != 0;
            if (ngx) src.applied = applied;
            if (profile) src.forced = forced;
            if (gamePresetKind == kind) src.game = gamePreset;
            return src;
        };
        const auto text = core::DlssPresetSummary(
            source(core::kDriverDlssSr, g_ngx.srPreset, g_dlssPresetOverride, core::kPacerUpscalerDlss),
            source(core::kDriverDlssRr, g_ngx.rrPreset, g_dlssRrPresetOverride, core::kPacerUpscalerDlssRr),
            source(core::kDriverDlssFg, g_ngx.fgPreset, g_dlssFgPresetOverride, -1));
        if (!text.empty()) s.upscalerPreset = text;
    }
    s.presentRuntime = !etw.runtime.empty() ? etw.runtime : telemetry.presentRuntime;
    s.presentationModel = !etw.presentationModel.empty() ? etw.presentationModel : telemetry.presentationModel;
    s.mpoActive = etw.mpoReported ? etw.mpoActive : telemetry.mpoActive;
    s.mpoReported = etw.mpoReported || telemetry.mpoReported;
    s.mpo = spikebuster::ReadMpoPolicy();
    s.etwState = etw.state;
    s.etwError = etw.errorCode;
    if (s.renderNative && s.presentReported) {
        s.renderWidth = s.presentWidth;
        s.renderHeight = s.presentHeight;
    } else if (s.renderNative) {
        s.renderNative = false;
    }
    if (!s.renderReported && !s.renderNative && s.presentReported && g_settings.knownRenderScalePercent > 0) {
        s.renderWidth = core::DeriveScaledDimension(s.presentWidth, g_settings.knownRenderScalePercent);
        s.renderHeight = core::DeriveScaledDimension(s.presentHeight, g_settings.knownRenderScalePercent);
        s.renderDerived = true;
    }
    if (!s.outputReported && s.presentReported) {
        s.outputWidth = s.presentWidth;
        s.outputHeight = s.presentHeight;
    }
    UpdateOverlayWatch(window, pid, s.processName, s.presentationModel, etw.state == spikebuster::EtwCollectorState::Running);
    s.valid = true;
    s.sequence = g_snapshot.sequence + 1;
    return s;
}

bool Equivalent(const Snapshot& a, const Snapshot& b) {
    return a.valid == b.valid && a.processId == b.processId && a.displayWidth == b.displayWidth &&
        a.displayHeight == b.displayHeight && a.targetWidth == b.targetWidth && a.targetHeight == b.targetHeight &&
        a.clientWidth == b.clientWidth && a.clientHeight == b.clientHeight && a.refreshNumerator == b.refreshNumerator &&
        a.mode == b.mode && a.monitor == b.monitor && a.title == b.title &&
        a.presentWidth == b.presentWidth && a.presentHeight == b.presentHeight &&
        a.renderWidth == b.renderWidth && a.renderHeight == b.renderHeight &&
        a.outputWidth == b.outputWidth && a.outputHeight == b.outputHeight &&
        a.presentReported == b.presentReported && a.presentEtwMeasured == b.presentEtwMeasured && a.renderReported == b.renderReported &&
        a.renderDerived == b.renderDerived && a.renderNative == b.renderNative && a.outputReported == b.outputReported &&
        a.renderWidth == b.renderWidth && a.renderHeight == b.renderHeight && a.outputWidth == b.outputWidth && a.outputHeight == b.outputHeight &&
        a.upscaler == b.upscaler && a.upscalerMode == b.upscalerMode && a.upscalerQuality == b.upscalerQuality && a.upscalerPreset == b.upscalerPreset &&
        a.presentRuntime == b.presentRuntime && a.presentationModel == b.presentationModel &&
        a.mpoActive == b.mpoActive && a.mpoReported == b.mpoReported && a.mpo.policy == b.mpo.policy && a.mpo.offSetting == b.mpo.offSetting &&
        a.etwState == b.etwState && a.etwError == b.etwError;
}

COLORREF PresentationGradeColor(PresentationGrade grade) {
    switch (grade) {
    case PresentationGrade::Best: return RGB(71, 201, 120);
    case PresentationGrade::Good: return RGB(245, 194, 66);
    case PresentationGrade::Poor: return RGB(239, 99, 99);
    default: return RGB(166, 174, 187);
    }
}

std::wstring CollectorShortName(const Snapshot& s) {
    switch (s.etwState) {
    case spikebuster::EtwCollectorState::Running: return L"ETW";
    case spikebuster::EtwCollectorState::AccessDenied: return L"ETW denied";
    case spikebuster::EtwCollectorState::Failed: return L"ETW error";
    default: return L"ETW stopped";
    }
}

core::PresentationInfo PresentationInfoOf(const Snapshot& s) {
    core::PresentationInfo info;
    info.valid = s.valid;
    info.presentationModel = s.presentationModel;
    info.likelyExclusive = s.mode == WindowMode::LikelyExclusive;
    info.mpoReported = s.mpoReported;
    info.mpoActive = s.mpoActive;
    info.mpoOffSetting = s.mpo.offSetting;
    info.presentRuntime = s.presentRuntime;
    info.collector = CollectorShortName(s);
    return info;
}

PresentationGrade GradePresentation(const Snapshot& s) {
    return core::GradePresentation(s.presentationModel, s.mode == WindowMode::LikelyExclusive);
}

std::wstring PresentationModelDisplay(const Snapshot& s) {
    return core::PresentationModelDisplay(s.presentationModel, s.mode == WindowMode::LikelyExclusive);
}

std::wstring PresentationHeading(const Snapshot& s) { return core::PresentationHeading(PresentationInfoOf(s)); }
std::wstring PresentationSummary(const Snapshot& s) { return core::PresentationSummary(PresentationInfoOf(s)); }
std::wstring PresentationPathText(const Snapshot& s) { return core::PresentationPathText(PresentationInfoOf(s)); }

std::wstring FormatNumber(double value, int decimals) {
    wchar_t buffer[64]{};
    swprintf_s(buffer, L"%.*f", decimals, value);
    return buffer;
}

std::wstring Size(int w, int h) { return std::to_wstring(w) + L"×" + std::to_wstring(h); }

// ---------------------------------------------------------------------------
// In-game overlay: one row per item the user shows, a frame-time graph, drawn
// with per-pixel alpha so only the background is translucent.
// ---------------------------------------------------------------------------

constexpr COLORREF kOsdText = RGB(245, 247, 250);
constexpr COLORREF kOsdLabel = RGB(200, 206, 215);
constexpr COLORREF kOsdPanel = RGB(12, 14, 18);    // Background, at the opacity setting.
constexpr COLORREF kOsdCard = RGB(30, 34, 42);     // A group's card, a third more opaque than the panel.
constexpr COLORREF kOsdNotice = RGB(110, 180, 255);
constexpr COLORREF kOsdTitle = RGB(167, 176, 190);   // Block titles (GAME, GPU, CPU, FRAMES).
constexpr COLORREF kOsdWarning = RGB(245, 194, 66);
constexpr COLORREF kOsdGraphTarget = RGB(255, 255, 255);     // The graph's dashed target line, over the frame times.
constexpr COLORREF kOsdMonoGraphLine = RGB(132, 138, 147);   // Mono: the frame times, gray enough for the target to show on them.
constexpr COLORREF kOsdDanger = RGB(239, 99, 99);

// One overlay row: LABEL and value, a full-width line (warnings), or the graph.
constexpr int kNoticeLines = 16;   // A message is never cut: NoticeAloneCheck holds the longest one against it.

struct OsdRow {
    std::wstring label;
    std::wstring value;
    COLORREF color = kOsdText;
    COLORREF color2 = CLR_INVALID;   // Compact rows: the second value's color (CLR_INVALID: same as color).
    bool graph = false;
    bool wide = false;       // One line without a label (warnings, notices).
    int maxLines = 2;        // Value lines before it ends in "…" (the game name gets 3).
    int item = -1;           // OsdItem, for layouts that place items (two-column FRAMES).
    std::vector<OsdRow> parts;   // Compact rows: the two rows merged here, drawn apart when the pair doesn't fit.
};

// Rows that are not items of their own (shown with the item before them).
constexpr int kOsdRowMode = -2;      // Window mode, under PROCESS.
constexpr int kOsdRowRefresh = -3;   // Refresh rate, under DISPLAY.
constexpr int kOsdRowQuality = -4;   // Upscaler quality mode, under UPSCALER.
constexpr int kOsdRowPreset = -5;    // DLSS preset, under QUALITY.

// The overlay's blocks, top to bottom. GAME, GPU, CPU and FRAMES carry a title;
// notices and the time don't.
enum class OsdBlock { Status, Time, Game, Gpu, Cpu, Frames };

struct OsdBlockRows {
    OsdBlock block = OsdBlock::Status;
    std::wstring title;
    std::vector<OsdRow> rows;
};

std::wstring g_cpuName;   // Read once from the registry.
// --osd-preview: sample readings instead of the sensors (see RunOsdPreview).
bool g_osdPreviewMode = false;
spikebuster::sensors::Values g_previewSensors;
std::wstring g_previewCpuName;

const std::wstring& CpuName() {
    if (g_osdPreviewMode) return g_previewCpuName;
    static bool read = false;
    if (!read) {
        read = true;
        wchar_t buffer[256]{};
        DWORD size = sizeof(buffer);
        if (RegGetValueW(HKEY_LOCAL_MACHINE, L"HARDWARE\\DESCRIPTION\\System\\CentralProcessor\\0", L"ProcessorNameString",
                RRF_RT_REG_SZ, nullptr, buffer, &size) == ERROR_SUCCESS) g_cpuName = Trim(buffer);
    }
    return g_cpuName;
}

// GPU and CPU blocks: one row per reading the user shows.
spikebuster::sensors::Values LatestSensors() { return g_osdPreviewMode ? g_previewSensors : spikebuster::sensors::Latest(); }

// The game's own RAM (working set), read once a second while GAME RAM shows (AnalyzerTick).
double g_gameRamGb = -1;

// GPU and CPU titles: Automatic shows the model in two columns and Tiles, the type in
// one column and Tiles ("GPU · RTX 4090" in Tiles).
std::wstring HwTitle(const wchar_t* type, const std::wstring& model, bool twoColumns, bool tiles) {
    return core::OsdHwTitleText(static_cast<core::OsdHwTitle>(g_settings.hwTitle), type, model, twoColumns || tiles, tiles || !twoColumns);
}

void AddHardwareBlocks(std::vector<OsdBlockRows>& blocks, core::OsdMask mask, bool twoColumns, bool tiles) {
    if (!(mask & (core::kOsdGpuItems | core::kOsdCpuItems))) return;
    const auto v = LatestSensors();
    const std::wstring none = L"—";
    auto shows = [&](OsdItem item) { return core::OsdShows(mask, item); };
    auto add = [&](OsdBlockRows& block, OsdItem item, bool have, const std::wstring& text) {
        if (!shows(item)) return false;
        OsdRow row{core::OsdItemLabel(item), have ? text : none};
        row.item = static_cast<int>(item);
        block.rows.push_back(row);
        return true;
    };
    OsdBlockRows gpu{OsdBlock::Gpu, HwTitle(L"GPU", v.gpuName.empty() ? L"" : core::ShortGpuName(v.gpuName), twoColumns, tiles)};
    if (mask & core::kOsdGpuItems) {
        if (v.tick && !v.gpuAvailable) {
            gpu.rows.push_back({core::OsdItemLabel(OsdItem::GpuUsage), v.gpuError.empty() ? L"unavailable" : v.gpuError});
        } else {
            add(gpu, OsdItem::GpuUsage, v.gpuUsagePct >= 0, std::to_wstring(v.gpuUsagePct) + L"%");
            add(gpu, OsdItem::GpuTemp, v.gpuTempC >= 0, std::to_wstring(v.gpuTempC) + L" °C");
            add(gpu, OsdItem::GpuClock, v.gpuClockMhz >= 0, std::to_wstring(v.gpuClockMhz) + L" MHz");
            add(gpu, OsdItem::GpuFan, v.fanRpm >= 0 || v.fanPct >= 0, v.fanRpm >= 0 ? std::to_wstring(v.fanRpm) + L" RPM" : std::to_wstring(v.fanPct) + L"%");
            add(gpu, OsdItem::Vram, v.vramUsedMb >= 0, FormatNumber(v.vramUsedMb / 1024.0, 1) + L" GB");
            add(gpu, OsdItem::MemClock, v.memClockMhz >= 0, std::to_wstring(v.memClockMhz) + L" MHz");
            if (add(gpu, OsdItem::GpuPower, v.powerW >= 0, FormatNumber(v.powerW, 0) + L" W") && g_power.level)
                gpu.rows.back().color = g_power.level == 2 ? kOsdDanger : kOsdWarning;
            add(gpu, OsdItem::GpuVoltage, v.voltageMv >= 0, FormatNumber(v.voltageMv, 0) + L" mV");
        }
    }
    if (!gpu.rows.empty()) blocks.push_back(std::move(gpu));
    OsdBlockRows cpu{OsdBlock::Cpu, HwTitle(L"CPU", CpuName().empty() ? L"" : core::ShortCpuName(CpuName()), twoColumns, tiles)};
    add(cpu, OsdItem::CpuUsage, v.cpuUsagePct >= 0, std::to_wstring(v.cpuUsagePct) + L"%");
    add(cpu, OsdItem::CpuMaxCore, v.cpuBusiestCorePct >= 0, std::to_wstring(v.cpuBusiestCorePct) + L"%");
    add(cpu, OsdItem::CpuClock, v.cpuClockMhz >= 0, FormatNumber(v.cpuClockMhz / 1000.0, 2) + L" GHz");
    add(cpu, OsdItem::Ram, v.ramUsedGb >= 0, FormatNumber(v.ramUsedGb, 1) + L" GB");
    add(cpu, OsdItem::GameRam, g_gameRamGb >= 0, FormatNumber(g_gameRamGb, 1) + L" GB");
    add(cpu, OsdItem::CpuTemp, v.cpuTempC >= 0, std::to_wstring(v.cpuTempC) + L" °C");
    if (!cpu.rows.empty()) blocks.push_back(std::move(cpu));
}

bool PowerWatchWanted();
void PowerGuardTick();
void ApplyLiveCap();

// Asks the sensor thread only for what the overlay shows right now.
void UpdateSensorRequest(bool overlayVisible) {
    if (g_osdPreviewMode) return;
    const core::OsdMask mask = overlayVisible ? g_settings.overlayItems : 0;
    spikebuster::sensors::Request request;
    request.gpu = (mask & core::kOsdGpuItems & ~core::kOsdRiskyItems) != 0;
    request.gpuPower = core::OsdShows(mask, OsdItem::GpuPower) || PowerWatchWanted();   // Power safety reads it even when not shown.
    request.gpuVoltage = core::OsdShows(mask, OsdItem::GpuVoltage);
    request.cpu = (mask & core::kOsdCpuItems) != 0;
    spikebuster::sensors::SetRequest(request);
}

// "BEST" -> "Best": overlay values are in sentence case, labels in capitals.
std::wstring SentenceCase(const std::wstring& text) {
    std::wstring out = Lower(text);
    if (!out.empty()) out[0] = static_cast<wchar_t>(std::towupper(out[0]));
    return out;
}

// Compact rows: pairs that fit on one line share it. Each pair merges only when
// both of its items show; otherwise the shown one keeps its own row.
void CompactOsdRows(std::vector<OsdBlockRows>& blocks) {
    enum class Join { Dot, At, Size, Arrow };
    struct Pair { int a, b; const wchar_t* label; Join join; };
    static const Pair pairs[] = {
        {static_cast<int>(OsdItem::Game), kOsdRowMode, L"PROCESS", Join::Dot},
        {static_cast<int>(OsdItem::Display), kOsdRowRefresh, L"DISPLAY", Join::At},
        {static_cast<int>(OsdItem::Client), static_cast<int>(OsdItem::Present), L"WINDOW · PRESENT", Join::Size},
        {static_cast<int>(OsdItem::Render), static_cast<int>(OsdItem::Output), L"RENDER", Join::Arrow},
        {kOsdRowQuality, kOsdRowPreset, L"QUALITY · PRESET", Join::Dot},
        {static_cast<int>(OsdItem::GpuUsage), static_cast<int>(OsdItem::GpuTemp), L"USAGE · TEMP", Join::Dot},
        {static_cast<int>(OsdItem::Vram), static_cast<int>(OsdItem::MemClock), L"VRAM · MEM CLOCK", Join::Dot},
        {static_cast<int>(OsdItem::GpuPower), static_cast<int>(OsdItem::GpuVoltage), L"POWER · VOLTAGE", Join::Dot},
        {static_cast<int>(OsdItem::CpuUsage), static_cast<int>(OsdItem::CpuMaxCore), L"USAGE · MAX CORE", Join::Dot},
    };
    for (auto& block : blocks) {
        auto& rows = block.rows;
        for (const auto& pair : pairs) {
            auto find = [&](int item) { return std::find_if(rows.begin(), rows.end(), [&](const OsdRow& r) { return r.item == item && !r.graph && !r.wide; }); };
            auto first = find(pair.a), second = find(pair.b);
            if (first == rows.end() || second == rows.end()) continue;
            // "Quality · SR K · RR E" would hide where the quality ends: presets of several parts keep their row.
            if (pair.b == kOsdRowPreset && second->value.find(L" · ") != std::wstring::npos) continue;
            OsdRow& row = *first;
            row.parts = {*first, *second};
            if (second->color != first->color) row.color2 = second->color;
            const std::wstring a = row.value, b = second->value;
            switch (pair.join) {
            case Join::Dot: row.value = b == L"—" ? a : a + L" · " + b; row.label = pair.label; break;   // "Off", not "Off · —".
            case Join::At: row.value = a + L" @ " + b; row.label = pair.label; break;
            case Join::Size: row.value = a == b ? a : a + L" · " + b; row.label = pair.label; break;
            case Join::Arrow:
                if (a == L"—") { row.value = b; row.label = core::OsdItemLabel(OsdItem::Output); }   // No render size: just the output.
                else { row.value = a + L" → " + b; row.label = pair.label; }
                break;
            }
            row.maxLines = 2;
            rows.erase(find(pair.b));
        }
    }
}

// The game's graphics API ("DX12", "Vulkan"), from its loaded DLLs (read when the game
// is first seen and again when it loads a DLL) and PresentMon's runtime. Worked out
// again only when either changes.
std::wstring GameApiLabel(const Snapshot& s) {
    if (g_osdPreviewMode) return L"DX12";
    if (!s.valid || !s.processId) return L"";
    static DWORD pid = 0;
    static unsigned version = 0;
    static uint32_t inGame = 0;
    static std::wstring runtime, label;
    static const std::wstring windowsDir = [] {
        wchar_t dir[MAX_PATH]{};
        const UINT length = GetWindowsDirectoryW(dir, MAX_PATH);
        return length && length < MAX_PATH ? std::wstring(dir) : std::wstring();
    }();
    // Flatline's limiter DLL in the game sees which API it presents with: exact, also
    // for Vulkan and OpenGL games that NVIDIA's driver shows through DXGI.
    const auto live = spikebuster::pacer::Status();
    const uint32_t presentApi = live.processId == s.processId && live.state == spikebuster::pacer::HostState::Running ? live.presentApi : 0;
    const auto& modules = GameModules(s.processId);
    if (pid != s.processId || version != modules.version || runtime != s.presentRuntime || inGame != presentApi) {
        pid = s.processId; version = modules.version; runtime = s.presentRuntime; inGame = presentApi;
        label = modules.readable || presentApi ? core::GraphicsApiLabel(modules.readable ? modules.paths : std::vector<std::wstring>{}, runtime, presentApi, windowsDir) : L"";
    }
    return label;
}

// The Overlay tab offers the Motion clarity item where the build has the feature
// (Experimental). Without the box, its bit follows the rest of the set (core::OsdTieMotion).
constexpr bool kOsdMotionOffered = kExperimentalBuild;
core::MotionOsdRow MotionOverlayRow();
core::MotionOsdRow g_previewMotionRow;   // --osd-preview: the MOTION row to draw (pictures in any build).

// The overlay's blocks with the rows the user shows; empty blocks are left out.
// Top to bottom: notices and warnings, time, GAME, GPU, CPU, FRAMES (FPS and the graph last).
std::vector<OsdBlockRows> BuildOsdBlocks(const Snapshot& s, core::OsdMask mask, bool twoColumns, bool tiles = false) {
    // Two columns need both a GPU and a CPU block; otherwise it is one column throughout.
    twoColumns = twoColumns && (mask & core::kOsdGpuItems) && (mask & core::kOsdCpuItems);
    if (tiles) twoColumns = false;
    std::vector<OsdBlockRows> blocks;
    const bool frames = g_sessionPid && (!s.valid || s.processId == g_sessionPid) && g_liveStats.frames > 0;
    const auto& st = g_liveStats;
    const std::wstring none = L"—";
    auto push = [&](OsdBlockRows block) { if (!block.rows.empty()) blocks.push_back(std::move(block)); };
    auto add = [&](OsdBlockRows& block, OsdItem item, std::wstring value, COLORREF color = kOsdText) -> OsdRow* {
        if (!core::OsdShows(mask, item)) return nullptr;
        OsdRow row{core::OsdItemLabel(item), std::move(value), color};
        row.item = static_cast<int>(item);
        block.rows.push_back(std::move(row));
        return &block.rows.back();
    };
    auto wide = [](std::wstring text, COLORREF color) { OsdRow row{L"", std::move(text), color}; row.wide = true; return row; };

    OsdBlockRows status{OsdBlock::Status};
    if (!g_toast.empty() && GetTickCount64() < g_toastUntil) { status.rows.push_back(wide(g_toast, kOsdNotice)); status.rows.back().maxLines = kNoticeLines; }
    if (core::OsdShows(mask, OsdItem::Notices) && !g_overlayNotice.empty() && GetTickCount64() < g_overlayNoticeUntil) {
        std::wstring notice = g_overlayNotice;
        if (notice.rfind(L"REPORT", 0) == 0) notice = L"Report " + Lower(Trim(notice.substr(6)));
        status.rows.push_back(wide(notice, kOsdNotice));
    }
    // Power safety lines show whatever items are on: they are about the hardware.
    {
        const ULONGLONG now = GetTickCount64();
        if (g_power.closeAt && g_power.closePid) {
            const int left = static_cast<int>((g_power.closeAt > now ? g_power.closeAt - now : 0) + 999) / 1000;
            status.rows.push_back(wide(L"⚠ GPU power " + std::to_wstring(g_power.watts) + L"\u00A0W, closing game in " + std::to_wstring(left) + L"\u00A0s", kOsdDanger));
        }
        if (g_settings.powerOverlayAlert && (g_power.alerting || now < g_power.alertUntil))
            status.rows.push_back(wide(L"⚠ GPU power high: " + std::to_wstring(std::max(0, g_power.watts)) + L"\u00A0W", kOsdDanger));
        if (g_power.capPid && g_power.capPid == g_limiterPid)
            status.rows.push_back(wide(L"⚠ FPS capped to " + std::to_wstring(g_settings.powerCapFps) + L" (GPU power)", kOsdWarning));
    }
    if (core::OsdShows(mask, OsdItem::Warnings)) {
        if (s.lowerDisplayMode) status.rows.push_back(wide(L"⚠ Lower display mode", kOsdWarning));
        if (!g_antiCheatNotice.empty() && GetTickCount64() < g_antiCheatNoticeUntil) status.rows.push_back(wide(L"⚠ " + g_antiCheatNotice, kOsdWarning));
        if (!g_conflictNames.empty() && GetTickCount64() < g_conflictNoticeUntil) status.rows.push_back(wide(L"⚠ " + g_conflictShort + L" running", kOsdWarning));
    }
    push(std::move(status));

    OsdBlockRows time{OsdBlock::Time};
    if (core::OsdShows(mask, OsdItem::Clock)) {
        wchar_t text[64]{};
        GetTimeFormatEx(LOCALE_NAME_USER_DEFAULT, TIME_NOSECONDS, nullptr, nullptr, text, static_cast<int>(std::size(text)));
        add(time, OsdItem::Clock, text);
    }
    push(std::move(time));

    OsdBlockRows game{OsdBlock::Game, L"GAME"};
    // Process and window mode as two short rows.
    if (add(game, OsdItem::Game, s.valid ? s.processName : none)) {
        game.rows.push_back({L"MODE", s.valid ? std::wstring(ModeName(s.mode)) : none});
        game.rows.back().item = kOsdRowMode;
    }
    // Display mode as two short rows: size, then refresh rate.
    if (core::OsdShows(mask, OsdItem::Display)) {
        add(game, OsdItem::Display, s.valid ? Size(s.displayWidth, s.displayHeight) : none);
        game.rows.push_back({L"REFRESH", s.valid ? std::to_wstring(s.refreshNumerator) + L" Hz" : none});
        game.rows.back().item = kOsdRowRefresh;
    }
    add(game, OsdItem::Client, s.valid ? Size(s.clientWidth, s.clientHeight) : none);
    add(game, OsdItem::Present, s.valid && s.presentReported ? Size(s.presentWidth, s.presentHeight) : none);
    add(game, OsdItem::Render, s.valid && (s.renderReported || s.renderDerived || s.renderNative)
        ? Size(s.renderWidth, s.renderHeight) + (s.renderDerived ? L" (derived)" : s.renderNative ? L" native" : L"") : none);
    add(game, OsdItem::Output, s.valid && s.presentReported ? Size(s.outputWidth, s.outputHeight) : none);
    // UPSCALER is name and version; quality and preset get rows of their own so no row wraps.
    // PRESET names each DLSS part in use ("SR K · RR E · FG B"); it shows without
    // QUALITY too, since the driver knows presets in games the live limiter can't enter.
    if (add(game, OsdItem::Upscaler, s.upscaler.empty() ? none : s.upscaler + (s.upscalerMode.empty() ? L"" : L" \u00B7 " + s.upscalerMode)) && s.valid) {
        if (!s.upscalerQuality.empty()) {
            game.rows.push_back({L"QUALITY", s.upscalerQuality});
            game.rows.back().item = kOsdRowQuality;
        }
        if (!s.upscalerPreset.empty()) {
            game.rows.push_back({L"PRESET", s.upscalerPreset});
            game.rows.back().item = kOsdRowPreset;
        }
    }
    push(std::move(game));

    AddHardwareBlocks(blocks, mask, twoColumns, tiles);

    OsdBlockRows block{OsdBlock::Frames, L"FRAMES"};
    // Short values only: the Analyzer has the details (presentation model, MPO, LFC count, spikes).
    const bool fast = frames && g_fastStats.presentIntervals > 0;
    add(block, OsdItem::Fps, fast ? FormatNumber(g_fastStats.avgFps, 0) : none);
    if (core::OsdShows(mask, OsdItem::RealFps) && !FrameGenMissing()) {
        // 2.02: gray while no frames are generated, "—" while the game gives no way to tell them apart.
        const bool known = frames && g_frameGen.known;
        const COLORREF color = known && g_frameGen.Generating() ? kOsdText : kOsdLabel;
        add(block, OsdItem::RealFps, known ? FormatNumber(g_frameGen.realFps, 0) : none, color);
        if (auto* row = add(block, OsdItem::RealFps, known ? core::GeneratedFpsText(g_frameGen) : none, color)) row->label = L"GENERATED";
        // 2.07: the FPS row counts what the game presents, so frames added outside the game need a total of their own.
        if (const auto total = known ? core::TotalFpsText(g_frameGen) : std::wstring(); !total.empty())
            if (auto* row = add(block, OsdItem::RealFps, total)) row->label = L"TOTAL FPS";
    }
    add(block, OsdItem::Low1, frames && st.low1Fps > 0 ? FormatNumber(st.low1Fps, 0) : none);
    add(block, OsdItem::FrameTime, fast ? FormatNumber(g_fastStats.avgFrameTimeMs, 1) + L" ms" : none);
    if (core::OsdShows(mask, OsdItem::Latency)) {
        const auto& live = LatencyLive();
        if (g_settings.latencyShow) {
            // The readings the user picked (1.30: any number of them, in this order), "—" until measured.
            for (int i = 0; i < core::kLatencyMetricCount; ++i) {
                if (!(g_settings.latencyShow & (1 << i))) continue;
                const auto metric = static_cast<core::LatencyMetric>(i);
                if (metric == core::LatencyMetric::Pc && ReflexMissing()) continue;   // 1.38: nothing to show in this game.
                const double value = frames ? live.Value(metric) : -1;
                if (auto* row = add(block, OsdItem::Latency, value >= 0 ? core::FormatLatencyMs(value) : none)) row->label = core::LatencyMetricOsdLabel(metric);
            }
        } else {
            // Automatic: PC latency in Reflex games, else input to photon while input arrives, else render latency.
            const auto metric = frames ? (g_latencyOsdChoice = core::OsdLatencyChoice(live, g_latencyOsdChoice)) : core::LatencyMetric::Count;
            const bool have = metric != core::LatencyMetric::Count;
            if (auto* row = add(block, OsdItem::Latency, have ? core::FormatLatencyMs(live.Value(metric)) : none); row && have)
                row->label = core::LatencyMetricOsdLabel(metric);
        }
    }
    if (core::OsdShows(mask, OsdItem::Api)) {
        const auto api = GameApiLabel(s);
        add(block, OsdItem::Api, api.empty() ? none : api);
    }
    if (core::OsdShows(mask, OsdItem::Path)) {
        const auto grade = GradePresentation(s);
        add(block, OsdItem::Path, s.valid ? SentenceCase(PresentationGradeName(grade)) : none, s.valid ? PresentationGradeColor(grade) : kOsdText);
    }
    {
        const auto cap = LimiterCapLine();
        add(block, OsdItem::Cap, cap.empty() ? L"Off" : cap, cap.empty() ? kOsdLabel : LimiterStateColor(false));
    }
    if (core::OsdShows(mask, OsdItem::Motion)) {
        // 1.63: only while a motion clarity mode is picked for the game. It names the mode and
        // frame rate, and says so when motion clarity isn't showing instead of looking like it works.
        const auto motion = MotionOverlayRow();
        if (!motion.text.empty())
            add(block, OsdItem::Motion, motion.text,
                motion.tone == core::MotionOsdTone::Showing ? kOsdText : motion.tone == core::MotionOsdTone::CantRun ? kOsdDanger : kOsdWarning);
    }
    add(block, OsdItem::Flatness, frames && st.rated ? FormatNumber(st.flatnessPct, 0) + L"%" : none);
    add(block, OsdItem::Flicker, frames && st.displayIntervals ? SentenceCase(core::FlickerRiskName(st.flickerRisk)) : none,
        frames && st.displayIntervals ? FlickerRiskColor(st.flickerRisk) : kOsdText);
    if (core::OsdShows(mask, OsdItem::Graph)) { OsdRow graph; graph.graph = true; block.rows.push_back(graph); }
    push(std::move(block));
    if (!tiles && (twoColumns ? g_settings.compactTwo : g_settings.compactOne)) CompactOsdRows(blocks);   // A tile holds one reading.
    // The user's group order (notices and time count as one group).
    auto rank = [](OsdBlock block) {
        const core::OsdGroup group = block == OsdBlock::Game ? core::OsdGroup::Game : block == OsdBlock::Gpu ? core::OsdGroup::Gpu :
            block == OsdBlock::Cpu ? core::OsdGroup::Cpu : block == OsdBlock::Frames ? core::OsdGroup::Frames : core::OsdGroup::Status;
        const auto& order = g_settings.overlayOrder;
        return static_cast<int>(std::find(order.begin(), order.end(), group) - order.begin());
    };
    std::stable_sort(blocks.begin(), blocks.end(), [&](const OsdBlockRows& a, const OsdBlockRows& b) { return rank(a.block) < rank(b.block); });
    // A lone titled group needs no title (FPS only, Standard), even with a warning above it.
    if (std::count_if(blocks.begin(), blocks.end(), [](const OsdBlockRows& b) { return !b.title.empty(); }) == 1)
        for (auto& b : blocks) b.title.clear();
    return blocks;
}

// Plain text of the shown items, for the report: a title line per block.
std::wstring OsdBlocksText(const std::vector<OsdBlockRows>& blocks) {
    std::wstringstream out;
    bool first = true;
    auto line = [&](const std::wstring& text) { if (!first) out << L"\n"; first = false; out << text; };
    for (const auto& block : blocks) {
        if (!block.title.empty()) line(block.title);
        for (const auto& row : block.rows) {
            if (row.graph) continue;
            line(row.wide ? row.value : (block.title.empty() ? L"" : L"  ") + row.label + L"  " + row.value);
        }
    }
    return out.str();
}

std::wstring SnapshotJson(const Snapshot& s) {
    std::wstringstream out;
    out << L"{\"schemaVersion\":1,\"sequence\":" << s.sequence
        << L",\"valid\":" << (s.valid ? L"true" : L"false")
        << L",\"processId\":" << s.processId
        << L",\"processName\":\"" << spikebuster::JsonEscape(s.processName) << L"\""
        << L",\"display\":[" << s.displayWidth << L"," << s.displayHeight << L"]"
        << L",\"refresh\":[" << s.refreshNumerator << L"," << s.refreshDenominator << L"]"
        << L",\"client\":[" << s.clientWidth << L"," << s.clientHeight << L"]";
    if (s.presentReported) out << L",\"present\":[" << s.presentWidth << L"," << s.presentHeight << L"],\"presentConfidence\":\"" <<
        (s.presentEtwMeasured ? L"Measured" : L"Reported") << L"\"";
    if (s.renderReported || s.renderDerived || s.renderNative)
        out << L",\"render\":[" << s.renderWidth << L"," << s.renderHeight << L"],\"renderConfidence\":\""
            << (s.renderDerived ? L"Derived" : s.renderNative ? L"Native (no upscaler pass)" : s.renderFromGame ? L"Upscaler (in game)" : L"Reported") << L"\"";
    if (s.presentReported) out << L",\"output\":[" << s.outputWidth << L"," << s.outputHeight << L"]";
    if (!s.upscaler.empty()) out << L",\"upscaler\":\"" << spikebuster::JsonEscape(s.upscaler + (s.upscalerMode.empty() ? L"" : L" \u00B7 " + s.upscalerMode)) << L"\"";
    if (!s.upscalerQuality.empty()) out << L",\"upscalerQuality\":\"" << spikebuster::JsonEscape(s.upscalerQuality) << L"\",\"dlssPreset\":\"" << spikebuster::JsonEscape(s.upscalerPreset)
        << L"\",\"dlssPresetOverride\":" << g_dlssPresetOverride << L",\"dlssRrPresetOverride\":" << g_dlssRrPresetOverride
        << L",\"dlssDriverOverride\":" << g_dlssDriverMask;
    if (!s.upscalerPreset.empty()) out << L",\"dlssPresets\":\"" << spikebuster::JsonEscape(s.upscalerPreset) << L"\",\"dlssFgPresetOverride\":" << g_dlssFgPresetOverride
        << L",\"ngxStateRead\":" << (g_ngx.read ? L"true" : L"false");
    if (!s.presentationModel.empty()) out << L",\"presentationModel\":\"" << spikebuster::JsonEscape(s.presentationModel) << L"\"";
    if (!s.presentRuntime.empty()) out << L",\"presentRuntime\":\"" << spikebuster::JsonEscape(s.presentRuntime) << L"\"";
    if (s.mpoReported) out << L",\"mpoActive\":" << (s.mpoActive ? L"true" : L"false");
    out << L",\"presentationGrade\":\"" << PresentationGradeName(GradePresentation(s)) << L"\"";
    out << L",\"mpoPolicy\":\"" << (s.mpo.policy == spikebuster::MpoPolicy::Disabled ? L"Disabled" : s.mpo.policy == spikebuster::MpoPolicy::Enabled ? L"Enabled" : L"Unknown") << L"\"";
    out << L",\"collector\":\"" << spikebuster::JsonEscape(CollectorShortName(s)) << L"\"";
    if (s.processId == g_sessionPid && g_liveStats.frames > 0) {
        out << L",\"frames\":{\"avgFps\":" << g_liveStats.avgFps << L",\"low1Fps\":" << g_liveStats.low1Fps
            << L",\"flatnessPct\":" << g_liveStats.flatnessPct << L",\"spikes\":" << g_liveStats.spikes
            << L",\"lfcCrossings\":" << g_liveStats.lfcCrossings << L",\"flickerScore\":" << g_liveStats.flickerScore
            << L",\"flickerRisk\":\"" << core::FlickerRiskName(g_liveStats.flickerRisk) << L"\"}";
    }
    out << L"}";
    return out.str();
}

UINT MonitorDpi(HMONITOR monitor) {
    UINT dpiX = 96, dpiY = 96;
    if (!monitor || FAILED(GetDpiForMonitor(monitor, MDT_EFFECTIVE_DPI, &dpiX, &dpiY)) || !dpiX) return 96;
    return dpiX;
}

HFONT MakeFont(int pointsTimes10, UINT dpi, int weight, DWORD quality = DEFAULT_QUALITY, const wchar_t* face = L"Segoe UI") {
    return CreateFontW(-MulDiv(pointsTimes10, static_cast<int>(dpi), 720), 0, 0, 0, weight, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
        OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, quality, DEFAULT_PITCH | FF_DONTCARE, face);
}

int OsdRowGap(int em) { return std::max(1, em * 12 / 100); }   // Space between overlay rows.

// Overlay fonts follow the game monitor's DPI, so 12 pt is the same size at 100% and 300%.
// Antialiased, not ClearType: ClearType fringes need an opaque background.
// 1.22: one set per text size, since each group can have its own size.
struct OsdFonts {
    HFONT value{}, label{}, smallText{}, title{}, big{}, large{}, tileLabel{}, hero{};
    int heroPx = 0, heroCap = 0;   // Hero font size and its digits' height in pixels.
};

OsdFonts MakeOsdFonts(UINT dpi, int ptTenths) {
    OsdFonts f;
    f.tileLabel = MakeFont(ptTenths * 62 / 100, dpi, FW_SEMIBOLD, ANTIALIASED_QUALITY);   // Tiles: labels at 0.62x.
    f.value = MakeFont(ptTenths, dpi, FW_SEMIBOLD, ANTIALIASED_QUALITY);
    f.label = MakeFont(ptTenths * 8 / 10, dpi, FW_SEMIBOLD, ANTIALIASED_QUALITY);
    f.smallText = MakeFont(ptTenths * 7 / 10, dpi, FW_NORMAL, ANTIALIASED_QUALITY);
    f.title = MakeFont(ptTenths * 75 / 100, dpi, FW_BOLD, ANTIALIASED_QUALITY);    // Block titles: 0.75x, bold.
    f.large = MakeFont(ptTenths * 16 / 10, dpi, FW_SEMIBOLD, ANTIALIASED_QUALITY);  // One column: FPS at 1.6x.
    // Two columns: FPS spans two rows. Its capital height runs from the first row's
    // cap top to the second row's baseline: size = s + pitch / (cap height / s).
    const int em = MulDiv(ptTenths, static_cast<int>(dpi), 720);
    HDC dc = CreateCompatibleDC(nullptr);
    HGDIOBJ old = SelectObject(dc, f.value);
    TEXTMETRICW tm{}; GetTextMetricsW(dc, &tm);
    GLYPHMETRICS glyph{}; const MAT2 identity{{0, 1}, {0, 0}, {0, 0}, {0, 1}};
    const int cap = GetGlyphOutlineW(dc, L'H', GGO_METRICS, &glyph, 0, nullptr, &identity) != GDI_ERROR && glyph.gmBlackBoxY > 0
        ? static_cast<int>(glyph.gmBlackBoxY) : em * 7 / 10;
    SelectObject(dc, old);
    DeleteDC(dc);
    const int pitch = static_cast<int>(tm.tmHeight) + OsdRowGap(em);
    const int size = em + MulDiv(pitch, em, std::max(1, cap));
    f.big = CreateFontW(-size, 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
        OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, ANTIALIASED_QUALITY, DEFAULT_PITCH | FF_DONTCARE, L"Segoe UI");
    // Tiles: the FPS hero at 2.8x, big enough to dominate, narrow enough to keep the columns compact.
    f.heroPx = std::max(static_cast<int>(tm.tmHeight), em * 28 / 10);
    f.hero = CreateFontW(-f.heroPx, 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
        ANTIALIASED_QUALITY, DEFAULT_PITCH | FF_DONTCARE, L"Segoe UI");
    {
        HDC heroDc = CreateCompatibleDC(nullptr);
        HGDIOBJ previous = SelectObject(heroDc, f.hero);
        GLYPHMETRICS digit{};
        f.heroCap = GetGlyphOutlineW(heroDc, L'0', GGO_METRICS, &digit, 0, nullptr, &identity) != GDI_ERROR && digit.gmBlackBoxY > 0
            ? static_cast<int>(digit.gmBlackBoxY) : f.heroPx * 7 / 10;
        SelectObject(heroDc, previous);
        DeleteDC(heroDc);
    }
    return f;
}

void DeleteOsdFonts(OsdFonts& f) {
    for (HFONT font : {f.value, f.label, f.smallText, f.title, f.big, f.large, f.tileLabel, f.hero}) if (font) DeleteObject(font);
    f = {};
}

// Sets in use, by DPI and size in tenths of a point. Only the sizes the overlay uses stay.
std::map<std::pair<UINT, int>, OsdFonts> g_osdFontCache;

const OsdFonts& OverlayFonts(UINT dpi, int ptTenths) {
    const auto key = std::make_pair(dpi, ptTenths);
    auto it = g_osdFontCache.find(key);
    if (it != g_osdFontCache.end()) return it->second;
    if (g_osdFontCache.size() >= 12) {   // Sizes changed a lot (slider drags): start over.
        for (auto& entry : g_osdFontCache) DeleteOsdFonts(entry.second);
        g_osdFontCache.clear();
    }
    return g_osdFontCache.emplace(key, MakeOsdFonts(dpi, ptTenths)).first->second;
}

// The overlay's base set (the text size setting) in the g_overlay* fonts the graph uses.
void EnsureOverlayFonts(UINT dpi) {
    const auto& f = OverlayFonts(dpi, g_settings.overlayPt * 10);
    g_overlayValueFont = f.value; g_overlayLabelFont = f.label; g_overlaySmallFont = f.smallText; g_overlayTitleFont = f.title;
    g_overlayBigFont = f.big; g_overlayLargeFont = f.large; g_overlayTileLabelFont = f.tileLabel; g_overlayHeroFont = f.hero;
    g_overlayHeroPx = f.heroPx;
}

core::LimiterMode CurrentLimiterMode();

// Cap that the graph's target line shows: the driver cap of the game in the graph, if any.
int GraphCapFps() {
    const int cap = std::max(g_driverCapFps, g_amdCapFps);
    if (CurrentLimiterMode() == core::LimiterMode::Off || cap <= 0 || !g_sessionPid || g_sessionPid != g_limiterPid) return 0;
    return cap;
}

struct GraphStyle {
    COLORREF line = RGB(74, 166, 255);
    double floor = 0.0;   // Bottom of the range as a share of the target frame time (the overlay starts at 0.75).
    COLORREF slow = RGB(245, 194, 66);     // Frames over 1.5x the target.
    COLORREF clip = RGB(255, 90, 90);      // Frames above the top of the graph.
    COLORREF target = RGB(140, 150, 163);
    COLORREF text = RGB(166, 174, 187);
    COLORREF stutter = CLR_INVALID;        // Tiles: a solid line at the stutter threshold (CapFrameX "Stutter Threshold").
};

// The graph's dashed line: the cap's frame time, or about the median; the graph is twice as tall.
double GraphTargetMs() {
    const double median = g_liveStats.p50FrameTimeMs > 0 ? g_liveStats.p50FrameTimeMs : 1000.0 / 60.0;
    return core::GraphTopMs(GraphCapFps(), median) / 2.0;
}

void DashedLine(HDC dc, int left, int right, int y, int dash, int gap, int thickness, COLORREF color) {
    HBRUSH brush = CreateSolidBrush(color);
    const int top = y - thickness / 2;
    for (const auto& [from, to] : core::DashBars(left, right, dash, gap)) {
        const RECT bar{from, top, to, top + thickness};
        FillRect(dc, &bar, brush);
    }
    DeleteObject(brush);
}

// Frame times of the last `span` seconds, newest at the right, one value per pixel
// column (the longest frame in it, so a spike is never averaged away). The range is
// 0 to twice the target frame time; the dashed line is the target.
void DrawFrameTimeGraph(HDC dc, const RECT& r, UINT dpi, double span, HFONT labelFont, const GraphStyle& style) {
    const int w = r.right - r.left, h = r.bottom - r.top;
    if (w <= 2 || h <= 4) return;
    auto px = [&](int dip) { return MulDiv(dip, static_cast<int>(dpi), 96); };
    std::vector<core::FrameRecord> frames;
    if (g_sessionPid) frames = g_analyzer.RecentFrames(span);
    const double target = GraphTargetMs();
    const double top = target * 2.0, bottom = target * style.floor;
    auto yOf = [&](double ms) { return r.bottom - 1 - static_cast<int>(std::lround(std::clamp((ms - bottom) / (top - bottom), 0.0, 1.0) * (h - 2))); };

    SetBkMode(dc, TRANSPARENT);
    HGDIOBJ oldFont = labelFont ? SelectObject(dc, labelFont) : nullptr;
    // Drawn over the frame times: at the cap they lie right on the target and would hide it.
    auto drawTarget = [&] { DashedLine(dc, r.left, r.right, yOf(target), std::max(2, px(4)), std::max(2, px(3)), std::max(1, px(1)), style.target); };
    if (style.stutter != CLR_INVALID) {
        HPEN pen = CreatePen(PS_SOLID, std::max(1, px(1)), style.stutter);
        HGDIOBJ previous = SelectObject(dc, pen);
        const int y = yOf(target * core::kGraphStutterRatio);
        MoveToEx(dc, r.left, y, nullptr); LineTo(dc, r.right, y);
        SelectObject(dc, previous); DeleteObject(pen);
    }
    if (frames.size() < 2 || !g_analyzer.QpcFrequency()) {
        drawTarget();
        if (labelFont) {
            SetTextColor(dc, style.text);
            RECT label = r;
            DrawTextW(dc, L"Waiting for frames", -1, &label, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
        }
        if (oldFont) SelectObject(dc, oldFont);
        return;
    }
    uint64_t newest = 0;
    for (const auto& f : frames) newest = std::max(newest, f.presentQpc);
    const double frequency = static_cast<double>(g_analyzer.QpcFrequency());
    std::vector<core::GraphSample> samples;
    samples.reserve(frames.size());
    for (const auto& f : frames) {
        const double ms = f.msBetweenPresents > 0 ? f.msBetweenPresents : f.msBetweenDisplayChange;
        if (ms > 0) samples.push_back({static_cast<double>(newest - std::min(newest, f.presentQpc)) / frequency, ms});
    }
    const auto columns = core::MaxPerColumn(samples, span, w);
    const int thickness = std::max(1, static_cast<int>(std::lround(1.5 * dpi / 96.0)));
    HPEN linePen = CreatePen(PS_SOLID, thickness, style.line);
    HPEN slowPen = CreatePen(PS_SOLID, thickness, style.slow);
    HPEN clipPen = CreatePen(PS_SOLID, thickness, style.clip);
    HGDIOBJ previous = SelectObject(dc, linePen);
    bool havePoint = false;
    POINT last{};
    for (int c = 0; c < w; ++c) {
        const double v = columns[static_cast<size_t>(c)];
        if (v < 0) continue;
        const POINT p{r.left + c, yOf(v)};
        if (havePoint) {
            SelectObject(dc, v > target * core::kGraphStutterRatio ? slowPen : linePen);
            MoveToEx(dc, last.x, last.y, nullptr);
            LineTo(dc, p.x, p.y);
        }
        if (v > top) {
            SelectObject(dc, clipPen);
            MoveToEx(dc, p.x, r.top, nullptr);
            LineTo(dc, p.x, r.top + std::max(3, px(5)));
        }
        last = p;
        havePoint = true;
    }
    SelectObject(dc, previous);
    DeleteObject(linePen); DeleteObject(slowPen); DeleteObject(clipPen);
    drawTarget();
    if (oldFont) SelectObject(dc, oldFont);
}

bool OverlayPreviewWanted() {
    return g_settingsWindow && g_activeTab == kOverlayTab && IsWindowVisible(g_settingsWindow) && !IsIconic(g_settingsWindow) &&
        GetForegroundWindow() == g_settingsWindow;
}

// Splits `text` into lines no wider than `maxW` in the font selected in `dc`:
// first after " · ", then at a space, then anywhere. More than `maxLines`
// lines: the last one ends in "…".
std::vector<std::wstring> WrapOsdText(HDC dc, const std::wstring& text, int maxW, int maxLines) {
    std::vector<std::wstring> lines;
    std::wstring rest = text;
    auto widthOf = [&](const std::wstring& t) { SIZE size{}; GetTextExtentPoint32W(dc, t.c_str(), static_cast<int>(t.size()), &size); return static_cast<int>(size.cx); };
    while (!rest.empty()) {
        int fit = 0; SIZE size{};
        GetTextExtentExPointW(dc, rest.c_str(), static_cast<int>(rest.size()), std::max(1, maxW), &fit, nullptr, &size);
        if (fit >= static_cast<int>(rest.size())) { lines.push_back(rest); break; }
        fit = std::max(1, fit);
        const std::wstring head = rest.substr(0, static_cast<size_t>(fit) + 1);
        size_t cut = head.rfind(L" · ");
        size_t skip = 3;
        if (cut == std::wstring::npos || cut == 0) {
            cut = head.rfind(L' ');
            skip = 1;
            if (cut != std::wstring::npos && cut + 1 < rest.size() && rest[cut + 1] == L'·') {
                // "name ·| Fullscreen": break before the dot and drop " · ".
                skip = 3;
            } else if (cut != std::wstring::npos && cut >= 2 && head.compare(cut - 2, 2, L" ·") == 0) {
                cut -= 2; skip = 3;
            }
        }
        if (cut == std::wstring::npos || cut == 0) { cut = static_cast<size_t>(fit); skip = 0; }
        lines.push_back(rest.substr(0, cut));
        rest = rest.substr(std::min(rest.size(), cut + skip));
    }
    if (static_cast<int>(lines.size()) > maxLines) {
        lines.resize(static_cast<size_t>(maxLines));
        std::wstring& last = lines.back();
        while (!last.empty() && widthOf(last + L"…") > maxW) last.pop_back();
        while (!last.empty() && (last.back() == L' ' || last.back() == L'·')) last.pop_back();
        last += L"…";
    }
    if (lines.empty()) lines.push_back(L"");
    return lines;
}

// One thing to draw on the overlay bitmap, placed by LayoutOsd.
struct OsdDraw {
    enum Kind { Text, Card, Graph } kind = Text;
    int x = 0, y = 0, w = 0, h = 0;   // Text: x (left, or right edge when rightAlign) and the baseline in y. Card/Graph: the rectangle.
    HFONT font{};
    COLORREF color = kOsdText;
    std::wstring text;
    bool rightAlign = false;
    bool title = false;               // Drawn with letter spacing.
    // Tiles (1.15): a Card's own color and opacity (-1: the background setting) and
    // corner radius (-1: the card radius); a Graph drawn with the tile style.
    COLORREF fill = CLR_INVALID;
    int alpha = -1;
    int radius = -1;
    bool tileGraph = false;
};

struct OsdMetrics {
    HDC dc{};
    // This size's fonts (1.22: each group can have its own size).
    HFONT valueFont{}, labelFont{}, smallFont{}, titleFont{}, bigFont{}, largeFont{}, tileLabelFont{}, heroFont{};
    int heroPx = 0, heroCap = 0;
    // Each group's metrics, by core::OsdGroup (all pointing at this one when the sizes match).
    std::array<const OsdMetrics*, core::kOsdGroupCount> groups{};
    COLORREF titleColor = kOsdTitle;   // Classic titles (a theme can tint them).
    std::array<COLORREF, 2> hwTitleColor{CLR_INVALID, CLR_INVALID};   // GPU, CPU titles in brand colors (CLR_INVALID: the theme's).
    int em = 0, lineH = 0, ascent = 0, rowGap = 0, bigH = 0, bigAscent = 0, titleH = 0, titleAscent = 0;
    int gap = 0, titleBelow = 0, titleAbove = 0, heroGap = 0, thin = 0, sepGap = 0, capH = 0, letterSpace = 0, graphH = 0, graphAbove = 0;
    bool largeFps = false;   // One column: FPS at 1.6x.
    bool bareFps = false;    // FPS only: the number without its label.
    int panelPad = 0, cardPadH = 0, cardPadV = 0, cardGap = 0;
    bool rightCorner = false;
    // Tiles.
    int tilePadX = 0, tilePadY = 0, tileGap = 0, tileLabelGap = 0, tileLabelH = 0, tileLabelAscent = 0;
    COLORREF accent = RGB(74, 166, 255), tileFill = RGB(30, 34, 42), heroFill = RGB(30, 34, 42), tileLabel = RGB(200, 206, 215);
    COLORREF cardFill = kOsdCard, panelFill = kOsdPanel;   // Classic: the cards and the panel behind them.
    COLORREF graphLine = RGB(74, 166, 255);                 // Classic: the graph line (a theme's accent).
    bool mono = false;                                      // Mono: no color, except warnings (amber and red).
    // Letter spacing of a title font: a group drawn at its own size has its own.
    int SpacingFor(HFONT font) const {
        for (const OsdMetrics* g : groups)
            if (g && g != this && (font == g->titleFont || font == g->tileLabelFont)) return g->letterSpace;
        return letterSpace;
    }
    int Width(HFONT font, const std::wstring& text, bool title = false) const {
        SelectObject(dc, font);
        const int spacing = title ? SpacingFor(font) : 0;
        SetTextCharacterExtra(dc, spacing);
        SIZE size{}; GetTextExtentPoint32W(dc, text.c_str(), static_cast<int>(text.size()), &size);
        SetTextCharacterExtra(dc, 0);
        return static_cast<int>(size.cx) - (!text.empty() ? spacing : 0);   // No spacing after the last letter.
    }
};

// "2805 MHz" -> "2805" and "MHz": units are drawn smaller and muted after the number.
struct OsdValueParts { std::wstring number, unit; bool tight = false; };
OsdValueParts SplitOsdUnit(const std::wstring& value) {
    static const wchar_t* const units[] = {L"ms", L"MHz", L"GHz", L"°C", L"W", L"mV", L"GB", L"Hz", L"RPM"};
    if (value.size() > 1 && value.back() == L'%' && std::iswdigit(value[value.size() - 2])) return {value.substr(0, value.size() - 1), L"%", true};
    const size_t space = value.rfind(L' ');
    if (space != std::wstring::npos && space > 0 && std::iswdigit(value[space - 1])) {
        const std::wstring unit = value.substr(space + 1);
        for (const auto* u : units) if (unit == u) return {value.substr(0, space), unit, false};
    }
    return {value, L"", false};
}

// A value as runs: numbers in the value font, units and separators (" · ", " @ ",
// " → ") smaller and muted. Compact rows join two values with a separator.
struct OsdRun { std::wstring text; bool muted = false; int gapBefore = 0; bool separator = false; };
std::vector<OsdRun> OsdValueRuns(const OsdMetrics& m, const std::wstring& value) {
    std::vector<OsdRun> runs;
    static const wchar_t* const separators[] = {L" · ", L" @ ", L" → "};
    size_t start = 0;
    auto addPart = [&](const std::wstring& part, int gap) {
        const auto parts = SplitOsdUnit(part);
        runs.push_back({parts.number, false, gap});
        if (!parts.unit.empty()) runs.push_back({parts.unit, true, parts.tight ? 0 : m.thin});
    };
    int gap = 0;
    while (true) {
        size_t best = std::wstring::npos; const wchar_t* found = nullptr;
        for (const auto* sep : separators) {
            const size_t at = value.find(sep, start);
            if (at < best) { best = at; found = sep; }
        }
        if (!found) { addPart(value.substr(start), gap); break; }
        addPart(value.substr(start, best - start), gap);
        runs.push_back({std::wstring(1, found[1]), true, m.sepGap, true});
        gap = m.sepGap;
        start = best + 3;
    }
    return runs;
}

int OsdValueWidth(const OsdMetrics& m, const std::wstring& value, HFONT font = nullptr) {
    int w = 0;
    for (const auto& run : OsdValueRuns(m, value)) w += run.gapBefore + m.Width(run.muted ? m.labelFont : (font ? font : m.valueFont), run.text);
    return w;
}

// A value flush right at `right`, its units and separators in the label font.
void PushOsdValue(const OsdMetrics& m, std::vector<OsdDraw>& out, int right, int baseline, const std::wstring& value, COLORREF color, HFONT font = nullptr,
                  COLORREF color2 = CLR_INVALID) {
    const auto runs = OsdValueRuns(m, value);
    // A compact row's second value (after the first separator) can have its own color.
    const auto firstSep = std::find_if(runs.begin(), runs.end(), [](const OsdRun& r) { return r.separator; });
    const size_t split = static_cast<size_t>(firstSep - runs.begin());
    int x = right;
    for (auto it = runs.rbegin(); it != runs.rend(); ++it) {
        HFONT runFont = it->muted ? m.labelFont : (font ? font : m.valueFont);
        const size_t index = static_cast<size_t>(runs.rend() - it - 1);
        const COLORREF valueColor = color2 != CLR_INVALID && index > split ? color2 : color;
        OsdDraw text{OsdDraw::Text, x, baseline, 0, 0, runFont, it->muted ? kOsdLabel : valueColor, it->text};
        text.rightAlign = true;
        out.push_back(text);
        x -= m.Width(runFont, it->text) + it->gapBefore;
    }
}

// The settings group a block belongs to (its text size, 1.22).
core::OsdGroup OsdGroupOfBlock(OsdBlock block) {
    switch (block) {
    case OsdBlock::Game: return core::OsdGroup::Game;
    case OsdBlock::Gpu: return core::OsdGroup::Gpu;
    case OsdBlock::Cpu: return core::OsdGroup::Cpu;
    case OsdBlock::Frames: return core::OsdGroup::Frames;
    default: return core::OsdGroup::Status;
    }
}

// A block's own metrics (its group's text size); `m` when there is no per-group set.
const OsdMetrics& GroupMetrics(const OsdMetrics& m, const OsdBlockRows* block) {
    const OsdMetrics* g = block ? m.groups[static_cast<size_t>(OsdGroupOfBlock(block->block))] : nullptr;
    return g ? *g : m;
}

// Title color of a block: GPU and CPU can carry the vendor's color.
// Mono (1.30): every color becomes gray at its own brightness, except warm warning
// colors (amber, red), which keep their meaning. Original keeps Flatline's colors.
COLORREF MonoColor(COLORREF color) {
    const int r = GetRValue(color), g = GetGValue(color), b = GetBValue(color);
    if (r >= g && r > b + 40) return color;
    const int luma = std::clamp((r * 2126 + g * 7152 + b * 722) / 10000, 0, 255);
    return RGB(luma, luma, luma);
}

COLORREF OsdTitleColor(const OsdMetrics& m, const OsdBlockRows* block, COLORREF fallback) {
    if (block->block == OsdBlock::Gpu && m.hwTitleColor[0] != CLR_INVALID) return m.hwTitleColor[0];
    if (block->block == OsdBlock::Cpu && m.hwTitleColor[1] != CLR_INVALID) return m.hwTitleColor[1];
    return fallback;
}

// Rows as sized: a merged pair counts as its two rows, so merging never widens a column.
// `f` gets each row with its block's metrics.
template <typename F> void ForEachSizedRow(const OsdMetrics& m, const std::vector<const OsdBlockRows*>& blocks, F f) {
    for (const auto* block : blocks) {
        const OsdMetrics& gm = GroupMetrics(m, block);
        for (const auto& row : block->rows) {
            if (row.parts.empty()) f(gm, row);
            else for (const auto& part : row.parts) f(gm, part);
        }
    }
}

// Widest label among the rows.
int OsdLabelWidth(const OsdMetrics& m, const std::vector<const OsdBlockRows*>& blocks) {
    int widest = 0;
    ForEachSizedRow(m, blocks, [&](const OsdMetrics& gm, const OsdRow& row) { if (!row.graph && !row.wide) widest = std::max(widest, gm.Width(gm.labelFont, row.label)); });
    return widest;
}

// Value column: as wide as `reference`, or a short value that needs more (up to
// half again). The game name and anything longer wrap instead.
int OsdValueColumn(const OsdMetrics& m, const std::vector<const OsdBlockRows*>& blocks, const std::wstring& reference) {
    int widest = blocks.empty() ? m.Width(m.valueFont, reference) : 0;
    for (const auto* block : blocks) { const OsdMetrics& gm = GroupMetrics(m, block); widest = std::max(widest, gm.Width(gm.valueFont, reference)); }
    ForEachSizedRow(m, blocks, [&](const OsdMetrics& gm, const OsdRow& row) {
        if (!row.graph && !row.wide && row.item != static_cast<int>(OsdItem::Game))
            widest = std::max(widest, std::min(OsdValueWidth(gm, row.value), gm.Width(gm.valueFont, reference) * 3 / 2));
    });
    return widest;
}

// LABEL flush left at `left`, value flush right at `right`; a value too long for
// the space between wraps onto more lines. Returns the y below it.
int LayoutOsdRow(const OsdMetrics& m, std::vector<OsdDraw>& out, const OsdRow& row, int left, int right, int y) {
    if (!row.parts.empty() && m.Width(m.labelFont, row.label) + m.gap + OsdValueWidth(m, row.value) > right - left) {
        // A merged pair that doesn't fit: its two rows, never a wrapped value.
        y = LayoutOsdRow(m, out, row.parts[0], left, right, y) + m.rowGap;
        return LayoutOsdRow(m, out, row.parts[1], left, right, y);
    }
    out.push_back({OsdDraw::Text, left, y + m.ascent, 0, 0, m.labelFont, kOsdLabel, row.label});
    const int room = std::max(1, right - left - m.Width(m.labelFont, row.label) - m.gap);
    if (OsdValueWidth(m, row.value) <= room) {
        PushOsdValue(m, out, right, y + m.ascent, row.value, row.color, nullptr, row.color2);
        return y + m.lineH;
    }
    SelectObject(m.dc, m.valueFont);
    for (const auto& line : WrapOsdText(m.dc, row.value, room, row.maxLines)) {
        OsdDraw text{OsdDraw::Text, right, y + m.ascent, 0, 0, m.valueFont, row.color, line};
        text.rightAlign = true;
        out.push_back(text);
        y += m.lineH;
    }
    return y;
}

// The blocks' rows from y between `left` and `right`: titles flush left, untitled
// lines (notices, warnings) toward the screen edge. Returns the y below the last.
// Each block uses its own group's metrics.
int LayoutOsdRows(const OsdMetrics& base, std::vector<OsdDraw>& out, const std::vector<const OsdBlockRows*>& blocks, int left, int right, int y) {
    bool any = false, afterWide = false;
    for (const auto* block : blocks) {
        const OsdMetrics& m = GroupMetrics(base, block);
        if (!block->title.empty()) {
            if (any) y += m.titleAbove;
            OsdDraw title{OsdDraw::Text, left, y + m.titleAscent, 0, 0, m.titleFont, OsdTitleColor(m, block, m.titleColor), block->title};
            title.title = true;
            out.push_back(title);
            y += m.titleH + m.titleBelow;
            any = false;
        }
        for (const auto& row : block->rows) {
            if (row.graph) {
                if (any) y += m.graphAbove;
                out.push_back({OsdDraw::Graph, left, y, right - left, m.graphH});
                y += m.graphH;
            } else if (row.wide) {
                if (any) y += m.rowGap;
                SelectObject(m.dc, m.valueFont);
                for (const auto& line : WrapOsdText(m.dc, row.value, right - left, row.maxLines)) {
                    OsdDraw text{OsdDraw::Text, m.rightCorner ? right : left, y + m.ascent, 0, 0, m.valueFont, row.color, line};
                    text.rightAlign = m.rightCorner;
                    out.push_back(text);
                    y += m.lineH;
                }
            } else if (m.bareFps && row.item == static_cast<int>(OsdItem::Fps)) {
                // FPS only: the number alone, toward the screen edge.
                HFONT font = m.largeFps ? m.largeFont : m.valueFont;
                if (any) y += m.rowGap;
                if (m.largeFps) y += m.capH * 6 / 10;
                const int w = std::max(OsdValueWidth(m, row.value, font), m.Width(font, L"000"));
                PushOsdValue(m, out, m.rightCorner ? right : left + w, y + m.ascent, row.value, row.color, font);
                y += m.lineH;
            } else if (m.largeFps && row.item == static_cast<int>(OsdItem::Fps)) {
                // FPS at 1.6x: its taller digits get the extra room above, so rows stay evenly spaced.
                if (any) y += m.rowGap + (afterWide ? m.em / 4 : 0);
                y += m.capH * 6 / 10;
                out.push_back({OsdDraw::Text, left, y + m.ascent, 0, 0, m.labelFont, kOsdLabel, row.label});
                PushOsdValue(m, out, right, y + m.ascent, row.value, row.color, m.largeFont);
                y += m.lineH;
            } else {
                if (any) y += m.rowGap + (afterWide ? m.em / 4 : 0);   // A notice stands apart from the rows under it.
                y = LayoutOsdRow(m, out, row, left, right, y);
            }
            afterWide = row.wide;
            any = true;
        }
    }
    return y;
}

// Width a merged pair needs on one line (its value up to twice `reference`), so
// compact rows fit wherever a column can reasonably hold them.
int OsdMergedNeed(const OsdMetrics& m, const std::vector<const OsdBlockRows*>& blocks, const std::wstring& reference) {
    int widest = 0;
    for (const auto* block : blocks) {
        const OsdMetrics& gm = GroupMetrics(m, block);
        const int cap = gm.Width(gm.valueFont, reference) * 2;
        for (const auto& row : block->rows)
            if (!row.parts.empty()) {
                const int need = gm.Width(gm.labelFont, row.label) + gm.gap + OsdValueWidth(gm, row.value);
                if (need <= gm.Width(gm.labelFont, row.label) + gm.gap + cap) widest = std::max(widest, need);
            }
    }
    return widest;
}

int OsdTitleWidth(const OsdMetrics& m, const std::vector<const OsdBlockRows*>& blocks) {
    int widest = 0;
    for (const auto* block : blocks) {
        const OsdMetrics& gm = GroupMetrics(m, block);
        if (!block->title.empty()) widest = std::max(widest, gm.Width(gm.titleFont, block->title, true));
    }
    return widest;
}

bool OsdHasGraph(const OsdBlockRows* block) {
    return block && std::any_of(block->rows.begin(), block->rows.end(), [](const OsdRow& r) { return r.graph; });
}

// Places every block and returns the overlay's size. Each titled group sits on its
// own card; with one group (or none) there are no cards and no title.
// One column: notices and time on a card, then a card per group, labels left and
// values right. Two columns: notices, time and GAME across the top; GPU and CPU side
// by side; FRAMES with FPS large at the left, 1% low and frame time at the right, graph last.
// Panel and card spacing follow the overlay's text size; text inside each card its group's.
SIZE LayoutOsd(const OsdMetrics& m, std::vector<OsdDraw>& out, const std::vector<OsdBlockRows>& blocks, bool twoColumns, int minWidth) {
    std::vector<const OsdBlockRows*> all, top;
    const OsdBlockRows *gpu = nullptr, *cpu = nullptr, *frames = nullptr;
    for (const auto& block : blocks) {
        all.push_back(&block);
        if (block.block == OsdBlock::Gpu) gpu = &block;
        else if (block.block == OsdBlock::Cpu) cpu = &block;
        else if (block.block == OsdBlock::Frames) frames = &block;
        else top.push_back(&block);
    }
    const OsdMetrics& fm = frames ? GroupMetrics(m, frames) : m;
    const bool cards = std::any_of(blocks.begin(), blocks.end(), [](const OsdBlockRows& b) { return !b.title.empty(); });
    const int padX = cards ? m.panelPad : m.cardPadH, padY = cards ? m.panelPad : m.cardPadV;   // Panel edge to card, or to text.
    const int inX = cards ? m.cardPadH : 0, inY = cards ? m.cardPadV : 0;                        // Card edge to text.
    const int graphMinW = 8 * fm.em;

    if (!twoColumns || !gpu || !cpu) {
        // Groups: the untitled blocks at the top together, then one per block.
        std::vector<std::vector<const OsdBlockRows*>> groups;
        for (const auto* block : all) {
            if (block->title.empty() && !groups.empty() && groups.back().back()->title.empty() &&
                (block->block == OsdBlock::Status || block->block == OsdBlock::Time)) groups.back().push_back(block);
            else groups.push_back({block});
        }
        // The value column fits what is shown: sizes need room for "3840×2160", GPU and
        // CPU readings for "14001 MHz", frame figures only for "00.0 ms".
        bool sizes = false, sensors = false, largeFps = false;
        for (const auto* block : all) {
            sizes = sizes || block->block == OsdBlock::Game;
            sensors = sensors || block->block == OsdBlock::Gpu || block->block == OsdBlock::Cpu;
            for (const auto& row : block->rows) largeFps = largeFps || (m.largeFps && row.item == static_cast<int>(OsdItem::Fps));
        }
        const wchar_t* reference = sizes ? L"3840×2160" : sensors ? L"14001 MHz" : L"00.0 ms";
        int innerW = std::max({OsdLabelWidth(m, all) + m.gap + std::max(OsdValueColumn(m, all, reference), largeFps ? fm.Width(fm.largeFont, L"000") : 0),
                               OsdTitleWidth(m, all), OsdMergedNeed(m, all, reference), OsdHasGraph(frames) ? graphMinW : 0});
        if (m.bareFps) {
            // FPS only: as wide as the number ("000" at least), wider only for a notice.
            HFONT font = m.largeFps ? fm.largeFont : fm.valueFont;
            innerW = fm.Width(font, L"000");
            for (const auto* block : all) {
                const OsdMetrics& gm = GroupMetrics(m, block);
                for (const auto& row : block->rows)
                    innerW = std::max(innerW, row.item == static_cast<int>(OsdItem::Fps) ? OsdValueWidth(gm, row.value, font)
                                                                                         : std::min(gm.Width(gm.valueFont, row.value), 16 * gm.em));
            }
        }
        innerW = std::max(innerW, minWidth - padX * 2 - inX * 2);
        const int cardW = innerW + inX * 2;
        int y = padY;
        for (size_t i = 0; i < groups.size(); ++i) {
            if (i) y += m.cardGap;
            const int cardTop = y;
            y = LayoutOsdRows(m, out, groups[i], padX + inX, padX + inX + innerW, y + inY) + inY;
            if (cards) out.push_back({OsdDraw::Card, padX, cardTop, cardW, y - cardTop});
        }
        return {cardW + padX * 2, y + padY};
    }

    // Two columns. Each side column is wide enough for its card and its half of FRAMES.
    // Whichever of GPU and CPU comes first in the group order goes left.
    const bool gpuFirst = std::find(all.begin(), all.end(), gpu) < std::find(all.begin(), all.end(), cpu);
    const std::vector<const OsdBlockRows*> left{gpuFirst ? gpu : cpu}, right{gpuFirst ? cpu : gpu};
    const OsdRow *fps = nullptr;
    std::vector<const OsdRow*> stack, grid;   // Beside the big FPS; the 2x2 grid below it.
    bool graph = false;
    if (frames) {
        for (const auto& row : frames->rows) if (row.item == static_cast<int>(OsdItem::Fps)) fps = &row;
        for (const auto& row : frames->rows) {
            if (row.graph) { graph = true; continue; }
            if (&row == fps) continue;
            const bool beside = fps && (row.item == static_cast<int>(OsdItem::Low1) || row.item == static_cast<int>(OsdItem::FrameTime));
            (beside ? stack : grid).push_back(&row);
        }
    }
    auto cellNeed = [&](const OsdRow* row) { return fm.Width(fm.labelFont, row->label) + fm.gap + std::min(OsdValueWidth(fm, row->value), fm.Width(fm.valueFont, L"3840×2160")); };
    int leftIn = std::max({OsdLabelWidth(m, left) + m.gap + OsdValueColumn(m, left, L"14001 MHz"), OsdTitleWidth(m, left), OsdMergedNeed(m, left, L"14001 MHz")});
    int rightIn = std::max({OsdLabelWidth(m, right) + m.gap + OsdValueColumn(m, right, L"14001 MHz"), OsdTitleWidth(m, right), OsdMergedNeed(m, right, L"14001 MHz")});
    // FPS on the left, 1% low and frame time stacked on the right.
    for (const auto* row : stack) rightIn = std::max(rightIn, cellNeed(row));
    for (size_t i = 0; i < grid.size(); ++i) (i % 2 ? rightIn : leftIn) = std::max(i % 2 ? rightIn : leftIn, cellNeed(grid[i]));
    const int heroValueW = fps ? std::max(fm.Width(fm.bigFont, fps->value), fm.Width(fm.bigFont, L"000")) : 0;
    if (fps) leftIn = std::max(leftIn, fm.Width(fm.labelFont, fps->label) + fm.gap + heroValueW);
    if (frames && !frames->title.empty()) leftIn = std::max(leftIn, fm.Width(fm.titleFont, frames->title, true));
    int fullIn = std::max(minWidth - padX * 2 - inX * 2, top.empty() ? 0 : std::max({OsdLabelWidth(m, top) + m.gap + OsdValueColumn(m, top, L"3840×2160"), OsdTitleWidth(m, top), OsdMergedNeed(m, top, L"3840×2160")}));
    if (graph) fullIn = std::max(fullIn, graphMinW);
    const int sidesIn = leftIn + rightIn + inX * 2 + m.cardGap;   // Full width inside a card, from the two columns.
    if (fullIn > sidesIn) { const int extra = fullIn - sidesIn; leftIn += extra / 2; rightIn += extra - extra / 2; }
    fullIn = leftIn + rightIn + inX * 2 + m.cardGap;
    const int fullW = fullIn + inX * 2;
    const int x0 = padX, xL = x0 + inX, xLR = xL + leftIn;                              // Left column's text edges.
    const int xR = x0 + leftIn + inX * 2 + m.cardGap + inX, xRR = xR + rightIn;         // Right column's (= the full right edge).
    int y = padY;
    // Cards in the user's group order: notices and time on one card, GAME on its own,
    // GPU and CPU side by side where the first of them comes, FRAMES on its own.
    bool firstCard = true;
    auto next = [&] { if (!firstCard) y += m.cardGap; firstCard = false; };
    bool pairDone = false;
    auto layoutFrames = [&]() {
        next();
        const int cardTop = y;
        y += inY;
        bool any = false;
        if (!frames->title.empty()) {
            OsdDraw title{OsdDraw::Text, xL, y + fm.titleAscent, 0, 0, fm.titleFont, fm.titleColor, frames->title};
            title.title = true;
            out.push_back(title);
            y += fm.titleH + fm.titleBelow;
        }
        if (fps) {
            if (!frames->title.empty()) y += fm.em * 15 / 100;   // Room between the title and the big digits.
            // FPS spans two rows in the left column: its cap top level with the first
            // row's, its baseline on the second row's, where its label sits. 1% low and
            // frame time take the two rows at the right.
            const int pitch = fm.lineH + fm.rowGap;
            const int baseline = y + fm.ascent + pitch;
            PushOsdValue(fm, out, xLR, baseline, fps->value, fps->color, fm.bigFont);
            out.push_back({OsdDraw::Text, xL, baseline, 0, 0, fm.labelFont, kOsdLabel, fps->label});   // In line with the labels below.
            int sy = y;
            for (const auto* row : stack) sy = LayoutOsdRow(fm, out, *row, xR, xRR, sy) + fm.rowGap;
            y = std::max(y + pitch + fm.lineH, sy - fm.rowGap);
            any = true;
        }
        for (size_t i = 0; i < grid.size(); i += 2) {
            if (any) y += fm.rowGap;
            int bottom = LayoutOsdRow(fm, out, *grid[i], xL, xLR, y);
            if (i + 1 < grid.size()) bottom = std::max(bottom, LayoutOsdRow(fm, out, *grid[i + 1], xR, xRR, y));
            y = bottom;
            any = true;
        }
        if (graph) {
            if (any) y += fm.graphAbove;
            out.push_back({OsdDraw::Graph, xL, y, xRR - xL, fm.graphH});
            y += fm.graphH;
        }
        y += inY;
        if (cards) out.push_back({OsdDraw::Card, x0, cardTop, fullW, y - cardTop});
    };
    for (size_t i = 0; i < all.size(); ++i) {
        const auto* block = all[i];
        if (block == gpu || block == cpu) {
            if (pairDone) continue;
            pairDone = true;
            next();
            // The one that comes first in the order goes left.
            const std::vector<const OsdBlockRows*> l{block}, r{block == gpu ? cpu : gpu};
            const int cardTop = y;
            const int bottom = std::max(LayoutOsdRows(m, out, l, xL, xLR, y + inY), LayoutOsdRows(m, out, r, xR, xRR, y + inY)) + inY;
            out.push_back({OsdDraw::Card, x0, cardTop, leftIn + inX * 2, bottom - cardTop});
            out.push_back({OsdDraw::Card, xR - inX, cardTop, rightIn + inX * 2, bottom - cardTop});
            y = bottom;
        } else if (block == frames) {
            layoutFrames();
        } else {
            // Notices and time together; GAME alone.
            std::vector<const OsdBlockRows*> group{block};
            while (block->title.empty() && i + 1 < all.size() && all[i + 1]->title.empty() &&
                   (all[i + 1]->block == OsdBlock::Status || all[i + 1]->block == OsdBlock::Time)) group.push_back(all[++i]);
            next();
            const int cardTop = y;
            y = LayoutOsdRows(m, out, group, xL, xRR, y + inY) + inY;
            if (cards) out.push_back({OsdDraw::Card, x0, cardTop, fullW, y - cardTop});
        }
    }
    return {fullW + padX * 2, y + padY};
}

// The graph tile's legend: the dashed target line and the amber stutter line, each
// with its frame time, so the lines can be read at a glance in a game.
std::wstring GraphLegendMs(double ms) { return ms > 0 ? FormatNumber(ms, ms >= 100 ? 0 : 1) + L" ms" : L"—"; }

// Tiles (1.15, after the CapFrameX 1.9.2 tile overlay): every reading on a tile of
// its own, label above value, two tiles to a row. FPS is a hero tile two rows tall
// with 1% low and frame time beside it; GPU and CPU get a header with the device
// name over an accent line; the game's rows share one tile; the graph has a tile of
// its own with the target and stutter lines named. Gaps between tiles stay transparent.
// Column widths fit every group; each group's tiles use its own text size.
SIZE LayoutOsdTiles(const OsdMetrics& m, std::vector<OsdDraw>& out, const std::vector<OsdBlockRows>& blocks, int minWidth) {
    const int gap = m.tileGap;
    // One tile: label line, value line.
    auto tileHOf = [](const OsdMetrics& gm) { return gm.tilePadY + gm.tileLabelH + gm.tileLabelGap + gm.lineH + gm.tilePadY; };
    auto labelW = [](const OsdMetrics& gm, const std::wstring& t) { return gm.Width(gm.tileLabelFont, t, true); };
    auto tileValueW = [](const OsdMetrics& gm, const OsdRow& row) { return std::min(OsdValueWidth(gm, row.value), gm.Width(gm.valueFont, L"3840×2160")); };
    auto shownInTiles = [](const OsdBlockRows& block, const OsdRow& row) { return !(block.block == OsdBlock::Game && row.value == L"—"); };

    // FPS only: one snug tile with the number at 1.6x.
    bool fpsOnly = false;
    {
        int fpsRows = 0, others = 0;
        for (const auto& block : blocks)
            for (const auto& row : block.rows) {
                if (block.block == OsdBlock::Status) continue;
                if (block.block == OsdBlock::Frames && row.item == static_cast<int>(OsdItem::Fps)) ++fpsRows; else ++others;
            }
        fpsOnly = fpsRows == 1 && others == 0;
    }

    // Column width: the widest content of any group, at that group's size, plus its padding.
    int colW = 0, fullW = minWidth;
    for (const auto& block : blocks) {
        const OsdMetrics& gm = GroupMetrics(m, &block);
        int colIn = std::max(gm.Width(gm.valueFont, L"00.0 ms"), labelW(gm, L"FRAME TIME"));
        int fullIn = 0;
        for (const auto& row : block.rows) {
            if (row.graph) { fullIn = std::max(fullIn, 9 * gm.em); continue; }
            if (row.wide || !shownInTiles(block, row)) continue;
            if (block.block == OsdBlock::Game) {
                fullIn = std::max(fullIn, gm.Width(gm.labelFont, row.label) + gm.gap + std::min(OsdValueWidth(gm, row.value), gm.Width(gm.valueFont, L"3840×2160 · 3840")));
                continue;
            }
            if (block.block == OsdBlock::Frames && row.item == static_cast<int>(OsdItem::Fps)) {
                HFONT font = fpsOnly ? gm.largeFont : gm.heroFont;
                colIn = std::max(colIn, std::max(OsdValueWidth(gm, row.value, font), gm.Width(font, L"000")));
                continue;
            }
            colIn = std::max({colIn, labelW(gm, row.label), tileValueW(gm, row)});
        }
        if (!block.title.empty() && (block.block == OsdBlock::Gpu || block.block == OsdBlock::Cpu))
            fullIn = std::max(fullIn, gm.Width(gm.titleFont, block.title, true));
        if (block.block == OsdBlock::Status) continue;   // Notices wrap to whatever width the rest needs.
        colW = std::max(colW, colIn + gm.tilePadX * 2);
        fullW = std::max(fullW, fullIn + gm.tilePadX * 2);
    }
    if (colW == 0) colW = m.Width(m.valueFont, L"00.0 ms") + m.tilePadX * 2;
    fullW = fpsOnly ? std::max(colW, fullW) : std::max(colW * 2 + gap, fullW);
    if (!fpsOnly) { colW = (fullW - gap) / 2; fullW = colW * 2 + gap; }
    const int x0 = 0, x1 = colW + gap;

    auto tile = [&](int x, int y, int w, int h, COLORREF fill) {
        OsdDraw card{OsdDraw::Card, x, y, w, h};
        card.fill = fill;
        out.push_back(card);
    };
    auto label = [&](const OsdMetrics& gm, int x, int y, const std::wstring& text, COLORREF color) {
        OsdDraw t{OsdDraw::Text, x, y + gm.tileLabelAscent, 0, 0, gm.tileLabelFont, color, text};
        t.title = true;
        out.push_back(t);
    };
    // A reading tile at (x, y): label, then the value left-aligned under it.
    auto readingTile = [&](const OsdMetrics& gm, const OsdRow& row, int x, int y, int w) {
        const int padX = gm.tilePadX, padY = gm.tilePadY;
        tile(x, y, w, tileHOf(gm), m.tileFill);
        label(gm, x + padX, y + padY, row.label, m.tileLabel);
        const int baseline = y + padY + gm.tileLabelH + gm.tileLabelGap + gm.ascent;
        const int room = w - padX * 2;
        if (OsdValueWidth(gm, row.value) <= room) {
            PushOsdValue(gm, out, x + padX + OsdValueWidth(gm, row.value), baseline, row.value, row.color, nullptr, row.color2);
        } else {
            SelectObject(gm.dc, gm.valueFont);
            const auto lines = WrapOsdText(gm.dc, row.value, room, 1);
            out.push_back({OsdDraw::Text, x + padX, baseline, 0, 0, gm.valueFont, row.color, lines.front()});
        }
    };
    // Tiles two to a row; an odd last tile spans the row.
    auto grid = [&](const OsdMetrics& gm, const std::vector<const OsdRow*>& rows, int y) {
        for (size_t i = 0; i < rows.size(); i += 2) {
            if (i) y += gap;
            if (i + 1 < rows.size()) { readingTile(gm, *rows[i], x0, y, colW); readingTile(gm, *rows[i + 1], x1, y, colW); }
            else readingTile(gm, *rows[i], x0, y, fullW);
            y += tileHOf(gm);
        }
        return y;
    };

    int y = 0;
    bool first = true;
    auto next = [&] { if (!first) y += gap; first = false; };
    for (const auto& block : blocks) {
        if (block.rows.empty()) continue;
        const OsdMetrics& gm = GroupMetrics(m, &block);
        const int padX = gm.tilePadX, padY = gm.tilePadY;
        const int tileH = tileHOf(gm);
        if (block.block == OsdBlock::Status) {
            // Notices and warnings: one tile, a line each.
            next();
            const int top = y;
            y += padY;
            for (size_t i = 0; i < block.rows.size(); ++i) {
                if (i) y += gm.rowGap;
                SelectObject(gm.dc, gm.valueFont);
                for (const auto& line : WrapOsdText(gm.dc, block.rows[i].value, fullW - padX * 2, block.rows[i].maxLines)) {
                    out.push_back({OsdDraw::Text, x0 + padX, y + gm.ascent, 0, 0, gm.valueFont, block.rows[i].color, line});
                    y += gm.lineH;
                }
            }
            y += padY;
            tile(x0, top, fullW, y - top, m.tileFill);
            continue;
        }
        if (block.block == OsdBlock::Game) {
            // The game's rows on one tile, labels left and values right; empty readings left out.
            std::vector<OsdRow> rows;
            for (const auto& row : block.rows) if (shownInTiles(block, row)) {
                rows.push_back(row);
                // One line each; UPSCALER and PRESET may take two so no part is cut.
                rows.back().maxLines = row.item == static_cast<int>(OsdItem::Upscaler) || row.item == kOsdRowPreset ? 2 : 1;
            }
            if (rows.empty()) continue;
            next();
            const int top = y;
            y += padY;
            label(gm, x0 + padX, y, L"GAME", m.tileLabel);
            y += gm.tileLabelH + gm.tileLabelGap;
            for (size_t i = 0; i < rows.size(); ++i) {
                if (i) y += gm.rowGap;
                y = LayoutOsdRow(gm, out, rows[i], x0 + padX, x0 + fullW - padX, y);
            }
            y += padY;
            tile(x0, top, fullW, y - top, m.tileFill);
            continue;
        }
        std::vector<const OsdRow*> rows;
        const OsdRow *fps = nullptr, *graph = nullptr;
        std::vector<const OsdRow*> beside;
        for (const auto& row : block.rows) {
            if (row.graph) { graph = &row; continue; }
            if (block.block == OsdBlock::Frames && row.item == static_cast<int>(OsdItem::Fps)) { fps = &row; continue; }
            rows.push_back(&row);
        }
        if (fps)
            for (auto it = rows.begin(); it != rows.end() && beside.size() < 2;) {
                if ((*it)->item == static_cast<int>(OsdItem::Low1) || (*it)->item == static_cast<int>(OsdItem::FrameTime)) { beside.push_back(*it); it = rows.erase(it); }
                else ++it;
            }
        if ((block.block == OsdBlock::Gpu || block.block == OsdBlock::Cpu) && !block.title.empty()) {
            // Header: the device name in the accent (or vendor) color on a slim tile of
            // its own, so it reads over bright scenes too.
            next();
            const int h = gm.titleH + padY * 2 * 6 / 10;
            tile(x0, y, fullW, h, m.tileFill);
            OsdDraw t{OsdDraw::Text, x0 + padX, y + (h - gm.titleH) / 2 + gm.titleAscent, 0, 0, gm.titleFont, OsdTitleColor(m, &block, m.accent), block.title};
            t.title = true;
            out.push_back(t);
            y += h;
        }
        if (fps) {
            next();
            if (fpsOnly) {
                // FPS only: label over a 1.6x number, snug.
                const int h = padY + gm.tileLabelH + gm.tileLabelGap + gm.lineH * 17 / 10 + padY;
                tile(x0, y, fullW, h, m.heroFill);
                label(gm, x0 + padX, y + padY, fps->label, m.accent);
                const int baseline = y + h - padY - (gm.lineH - gm.ascent) * 17 / 10;
                PushOsdValue(gm, out, x0 + padX + OsdValueWidth(gm, fps->value, gm.largeFont), baseline, fps->value, fps->color, gm.largeFont);
                y += h;
            } else {
                // Hero: FPS two tiles tall (one when nothing sits beside it). The number is
                // centered across the tile and in the space under the label, by its real
                // digit height, so it sits still as the digits change.
                const int h = beside.empty() ? tileH : tileH * 2 + gap;
                const int w = beside.empty() ? fullW : colW;
                tile(x0, y, w, h, m.heroFill);
                label(gm, x0 + padX, y + padY, fps->label, m.accent);
                if (beside.empty()) {
                    const int baseline = y + h - padY - (gm.lineH - gm.ascent);
                    PushOsdValue(gm, out, x0 + padX + OsdValueWidth(gm, fps->value, gm.valueFont), baseline, fps->value, fps->color, gm.valueFont);
                } else {
                    const int below = y + padY + gm.tileLabelH, bottom = y + h - padY;
                    const int baseline = below + (bottom - below + gm.heroCap) / 2;
                    const int valueW = OsdValueWidth(gm, fps->value, gm.heroFont);
                    const int right = x0 + w - std::max(padX, (w - valueW) / 2);
                    PushOsdValue(gm, out, right, baseline, fps->value, fps->color, gm.heroFont);
                }
                int by = y;
                for (size_t i = 0; i < beside.size(); ++i) {
                    if (i) by += gap;
                    readingTile(gm, *beside[i], x1, by, colW);
                    by += tileH;
                }
                y += h;
            }
            if (!rows.empty()) y += gap;
        } else if (!rows.empty()) {
            next();
        }
        if (!rows.empty()) y = grid(gm, rows, y);
        if (graph) {
            next();
            // Legend over the graph: the dashed target line and the amber stutter line,
            // each with its frame time ("TARGET 7.0 ms", "STUTTER 10.4 ms").
            const int top = y;
            y += padY;
            {
                const double target = GraphTargetMs();
                const int right = x0 + fullW - padX, left = x0 + padX;
                const int swatchGap = gm.em * 3 / 10, between = gm.em;
                const int thick = std::max(2, gm.em / 10);
                const int lineW = core::WholeDashesWidth(gm.em * 12 / 10, thick * 2, thick);   // Both swatches.
                std::wstring targetText = L"TARGET " + GraphLegendMs(target), stutterText = L"STUTTER " + GraphLegendMs(target * core::kGraphStutterRatio);
                auto fits = [&] { return lineW * 2 + swatchGap * 2 + between + labelW(gm, targetText) + labelW(gm, stutterText) <= right - left; };
                // Narrower: values without "ms", then the names alone; the target is always named.
                auto bare = [](std::wstring t) { if (t.size() > 3 && t.compare(t.size() - 3, 3, L" ms") == 0) t.resize(t.size() - 3); return t; };
                if (!fits()) { targetText = bare(targetText); stutterText = bare(stutterText); }
                if (!fits()) { targetText = L"TARGET"; stutterText = L"STUTTER"; }
                const int midY = y + gm.tileLabelAscent * 6 / 10 - thick / 2;
                if (!targetText.empty()) {
                    // Target: a dashed swatch in the line's color, then its text, at the left.
                    for (const auto& [from, to] : core::DashBars(left, left + lineW, thick * 2, thick)) {
                        OsdDraw dash{OsdDraw::Card, from, midY, to - from, thick};
                        dash.fill = kOsdGraphTarget; dash.alpha = 255; dash.radius = 0;
                        out.push_back(dash);
                    }
                    label(gm, left + lineW + swatchGap, y, targetText, m.tileLabel);
                }
                // Stutter: an amber swatch and amber text, at the right.
                const int stutterW = labelW(gm, stutterText);
                OsdDraw t{OsdDraw::Text, right - stutterW, y + gm.tileLabelAscent, 0, 0, gm.tileLabelFont, kOsdWarning, stutterText};
                t.title = true;
                out.push_back(t);
                OsdDraw swatch{OsdDraw::Card, right - stutterW - swatchGap - lineW, midY, lineW, thick};
                swatch.fill = kOsdWarning; swatch.alpha = 255; swatch.radius = 0;
                out.push_back(swatch);
            }
            y += gm.tileLabelH + gm.tileLabelGap + gm.em * 15 / 100;
            OsdDraw g{OsdDraw::Graph, x0 + padX, y, fullW - padX * 2, gm.graphH};
            g.tileGraph = true;
            out.push_back(g);
            y += gm.graphH + padY;
            tile(x0, top, fullW, y - top, m.tileFill);
        }
    }
    return {fullW, y};
}

// Coverage of a rounded rectangle at pixel (x, y), 0..256, with a smooth edge.
int RoundRectCoverage(int x, int y, int left, int top, int w, int h, int radius) {
    if (x < left || y < top || x >= left + w || y >= top + h) return 0;
    const int r = std::min({radius, w / 2, h / 2});
    if (r <= 0) return 256;
    const double cx = x < left + r ? left + r - 0.5 : x >= left + w - r ? left + w - r - 0.5 : x;
    const double cy = y < top + r ? top + r - 0.5 : y >= top + h - r ? top + h - r - 0.5 : y;
    if (cx == x || cy == y) return 256;
    const double d = std::hypot(x - cx, y - cy);
    return static_cast<int>(std::clamp(r - d + 0.5, 0.0, 1.0) * 256.0);
}

// The overlay's layers, kept between frames (see RenderOverlay).
struct OsdCanvas {
    int w = 0, h = 0;
    HBITMAP result{}, color{}, mask{};
    uint32_t *pixel{}, *colorPixel{}, *maskPixel{};
    std::vector<uint32_t> background;
    uint64_t backgroundKey = 0;
    std::vector<OsdDraw> drawn;
    POINT position{LONG_MIN, LONG_MIN};
    ULONGLONG topmostAt = 0;
    bool composited = false;   // 1.85: motion clarity draws it inside its picture; this window is hidden.
} g_osdCanvas;

void ReleaseOsdCanvas() {
    auto& c = g_osdCanvas;
    for (HBITMAP b : {c.result, c.color, c.mask}) if (b) DeleteObject(b);
    c = OsdCanvas{};
}

// Draws the overlay into a 32-bit bitmap and hands it to the compositor. Only the
// background takes the opacity setting; text and graph stay fully opaque. Only
// what changed is redrawn: usually the graph and a value or two.
// Flatline's own CPU use by part, sampled every 5 seconds for the report.
struct CpuSample {
    ULONGLONG tick = 0;
    uint64_t process = 0, ui = 0, etw = 0, sensors = 0, overlayQpc = 0;
};
HANDLE g_uiThread{};
uint64_t g_overlayRenderQpc = 0;   // Time spent drawing the overlay (UI thread).
uint64_t g_overlayRenders = 0;
std::deque<CpuSample> g_cpuSamples;

uint64_t FileTime100ns(const FILETIME& t) { return (static_cast<uint64_t>(t.dwHighDateTime) << 32) | t.dwLowDateTime; }

CpuSample TakeCpuSample() {
    CpuSample c;
    c.tick = GetTickCount64();
    FILETIME created{}, exited{}, kernel{}, user{};
    if (GetProcessTimes(GetCurrentProcess(), &created, &exited, &kernel, &user)) c.process = FileTime100ns(kernel) + FileTime100ns(user);
    if (g_uiThread && GetThreadTimes(g_uiThread, &created, &exited, &kernel, &user)) c.ui = FileTime100ns(kernel) + FileTime100ns(user);
    c.etw = spikebuster::PresentationEtwCpuTime();
    c.sensors = spikebuster::sensors::CpuTime();
    c.overlayQpc = g_overlayRenderQpc;
    return c;
}

void SampleCpuUse() {
    const ULONGLONG now = GetTickCount64();
    if (!g_cpuSamples.empty() && now - g_cpuSamples.back().tick < 5000) return;
    g_cpuSamples.push_back(TakeCpuSample());
    while (g_cpuSamples.size() > 13) g_cpuSamples.pop_front();   // One minute.
}

std::wstring CpuUseReport() {
    if (g_cpuSamples.empty()) return L"Not sampled yet.\n";
    const CpuSample now = TakeCpuSample();
    const CpuSample& then = g_cpuSamples.front();
    const double wall100ns = static_cast<double>(now.tick - then.tick) * 10'000.0;
    if (wall100ns <= 0) return L"Not sampled yet.\n";
    SYSTEM_INFO info{};
    GetSystemInfo(&info);
    const double cores = std::max<DWORD>(1, info.dwNumberOfProcessors);
    LARGE_INTEGER frequency{};
    QueryPerformanceFrequency(&frequency);
    const double overlay100ns = frequency.QuadPart ? static_cast<double>(now.overlayQpc - then.overlayQpc) * 10'000'000.0 / static_cast<double>(frequency.QuadPart) : 0;
    auto pct = [&](double used) { return FormatNumber(used / wall100ns / cores * 100.0, 2) + L"% (" + FormatNumber(used / wall100ns * 100.0, 1) + L"% of one thread)"; };
    const double process = static_cast<double>(now.process - then.process);
    const double ui = static_cast<double>(now.ui - then.ui);
    const double etw = static_cast<double>(now.etw - then.etw);
    const double sensors = static_cast<double>(now.sensors - then.sensors);
    std::wstringstream out;
    out << L"Last " << (now.tick - then.tick) / 1000 << L" s, as Task Manager counts it (" << static_cast<int>(cores) << L" logical CPUs):\n";
    out << L"Total: " << pct(process) << L"\n";
    out << L"Frame capture (ETW): " << pct(etw) << L"\n";
    out << L"Window and overlay thread: " << pct(ui) << L", of which overlay drawing " << pct(std::min(overlay100ns, ui)) << L"\n";
    out << L"GPU and CPU readings: " << pct(sensors) << L"\n";
    out << L"Other: " << pct(std::max(0.0, process - ui - etw - sensors)) << L"\n";
    out << L"Overlay redraws so far: " << g_overlayRenders << L", analyzer tick every " << g_analyzerIntervalMs << L" ms\n";
    return out.str();
}

void RenderOverlayNow();

// 1.63: the overlay and motion clarity shortcuts (Alt+F and Alt+M by default) are
// Flatline's only while a game is in front. Alt and a letter opens a menu in most
// apps (Alt+F: File), and a shortcut taken with RegisterHotKey is taken from every
// app, so outside games the keys stay the app's own. The report and Not a game
// shortcuts stay held everywhere: they are needed outside games too.
bool g_gameHotkeysHeld = false;
bool g_motionHotkeyRegistered = false;

// `retry` (once a second): a shortcut that couldn't be taken when the game came
// to the front (another program held the keys just then) is tried again.
void RegisterInGameKeys(bool showError);
void RetryInGameKeys();

void SyncGameHotkeys(bool retry = false) {
    if (!g_settingsWindow) return;
    if (g_gameForeground != g_gameHotkeysHeld) {
        g_gameHotkeysHeld = g_gameForeground;
        RegisterConfiguredHotkey(false);
        RegisterMotionHotkey(false);
        RegisterInGameKeys(false);
    } else if (retry && g_gameHotkeysHeld) {
        if (!g_hotkeyRegistered && !Trim(g_settings.hotkey).empty()) RegisterConfiguredHotkey(false);
        if (!g_motionHotkeyRegistered && MotionClarityAvailable() && !Trim(g_settings.motionHotkey).empty()) RegisterMotionHotkey(false);
        RetryInGameKeys();
    }
}

void RenderOverlay() {
#if FLATLINE_SCREENSHOTS
    // README pictures show the app window only (the overlay draws over a game, in Windows' classic Segoe UI).
    if (ScreenshotDemoTab() >= 0) { if (g_overlayWindow) ShowWindow(g_overlayWindow, SW_HIDE); return; }
#endif
    SyncGameHotkeys();   // Every change of g_gameForeground is followed by a render.
    LARGE_INTEGER start{}, end{};
    QueryPerformanceCounter(&start);
    RenderOverlayNow();
    QueryPerformanceCounter(&end);
    g_overlayRenderQpc += static_cast<uint64_t>(end.QuadPart - start.QuadPart);
    ++g_overlayRenders;
}

// The game sits on its own display plane (independent flip). Taking the overlay
// window away there makes the compositor rebuild the planes, which cost CapFrameX
// 1 to 2 s of displayed frames; emptying it keeps the planes as they are.
bool GameOnOwnPlane() {
    const auto& model = g_snapshot.presentationModel;
    return g_snapshot.valid && model.find(L"Independent") != std::wstring::npos;
}

UINT g_previewDpi = 0;   // --osd-preview: draw at this DPI instead of the monitor's.

// Sizes and fonts for overlay text at `ptTenths` (tenths of a point) on a `dpi` monitor.
void FillOsdMetrics(OsdMetrics& m, HDC dc, UINT dpi, int ptTenths, int opacity) {
    const OsdFonts& f = OverlayFonts(dpi, ptTenths);
    m.dc = dc;
    m.valueFont = f.value; m.labelFont = f.label; m.smallFont = f.smallText; m.titleFont = f.title;
    m.bigFont = f.big; m.largeFont = f.large; m.tileLabelFont = f.tileLabel; m.heroFont = f.hero;
    m.heroPx = f.heroPx; m.heroCap = f.heroCap;
    auto px = [&](int dip) { return MulDiv(dip, static_cast<int>(dpi), 96); };
    SelectObject(dc, f.value);
    TEXTMETRICW value{}; GetTextMetricsW(dc, &value);
    SelectObject(dc, f.big);
    TEXTMETRICW big{}; GetTextMetricsW(dc, &big);
    SelectObject(dc, f.title);
    TEXTMETRICW title{}; GetTextMetricsW(dc, &title);
    const int em = MulDiv(ptTenths, static_cast<int>(dpi), 720);
    m.em = em;
    m.lineH = value.tmHeight; m.ascent = value.tmAscent;
    m.bigH = big.tmHeight; m.bigAscent = big.tmAscent;
    m.titleH = title.tmHeight; m.titleAscent = title.tmAscent;
    {
        SelectObject(dc, f.value);
        GLYPHMETRICS glyph{}; const MAT2 identity{{0, 1}, {0, 0}, {0, 0}, {0, 1}};
        m.capH = GetGlyphOutlineW(dc, L'H', GGO_METRICS, &glyph, 0, nullptr, &identity) != GDI_ERROR && glyph.gmBlackBoxY > 0
            ? static_cast<int>(glyph.gmBlackBoxY) : em * 7 / 10;
    }
    m.rowGap = OsdRowGap(em);
    m.gap = std::max(px(6), em * 6 / 10);   // Label to value: tight but still one row.
    m.titleBelow = em * 35 / 100;
    m.titleAbove = em / 2;
    m.heroGap = em * 3 / 10;
    m.thin = std::max(1, em * 18 / 100);
    m.sepGap = std::max(1, em * 3 / 10);
    m.letterSpace = std::max(1, em * 75 / 1000);   // 0.1em of the title font (0.75x).
    m.graphH = em * 5 / 2;
    m.graphAbove = em * 35 / 100;
    // No background: text runs to the overlay's edges and groups are told apart by space alone.
    m.panelPad = opacity ? em * 35 / 100 : 0;
    m.cardPadH = opacity ? em * 55 / 100 : 0;
    m.cardPadV = opacity ? em * 45 / 100 : 0;
    m.cardGap = opacity ? em * 35 / 100 : em * 8 / 10;
    // Tiles.
    m.tilePadX = em * 55 / 100;
    m.tilePadY = em * 30 / 100;
    m.tileGap = std::max(2, em * 25 / 100);
    m.tileLabelGap = em * 6 / 100;
    SelectObject(dc, f.tileLabel);
    TEXTMETRICW tl{}; GetTextMetricsW(dc, &tl);
    m.tileLabelH = tl.tmHeight; m.tileLabelAscent = tl.tmAscent;
    SelectObject(dc, f.value);
}

// 1.78: a message alone on the overlay (the overlay is off, or no game is in front)
// as one notice block, laid out as wide as its text needs, up to about 28 em.
// Before, it got the narrow width of an empty overlay and was cut after a few
// words: EeK saw only a blue "Motion clarity…" in the corner.
std::vector<OsdBlockRows> OsdNoticeOnly(const std::wstring& text) {
    OsdRow row{L"", text, kOsdNotice};
    row.wide = true;
    row.maxLines = kNoticeLines;
    return {OsdBlockRows{OsdBlock::Status, L"", {row}}};
}

int OsdNoticeMinWidth(const OsdMetrics& m, const std::wstring& text) {
    return std::min(m.Width(m.valueFont, text), 28 * m.em) + 4 * m.em;
}

void RenderOverlayNow() {
    if (!g_overlayWindow) return;
    const bool preview = OverlayPreviewWanted() || g_osdPreviewMode;
    const bool live = g_monitoring && g_gameForeground && g_settings.overlayShown && g_snapshot.valid;
    UpdateSensorRequest(live || preview);
    const bool tiles = g_settings.overlayDesign == static_cast<int>(core::OsdDesign::Tiles);
    const bool twoColumns = !tiles && g_settings.overlayLayout == 1;
    auto blocks = (live || preview) ? BuildOsdBlocks(g_snapshot, g_settings.overlayItems, twoColumns, tiles) : std::vector<OsdBlockRows>{};
    const bool toastOnly = !live && !preview && !g_toast.empty() && GetTickCount64() < g_toastUntil;
    // The overlay is off or no game is in front (it was just marked Not a game): the message alone.
    if (toastOnly) blocks = OsdNoticeOnly(g_toast);
    auto& canvasNow = g_osdCanvas;
    // 1.85: while motion clarity shows, it draws the overlay inside its own picture
    // (core/osd_share.h): a window redrawn over it cost a refresh each time.
    if (blocks.empty() && g_monitoring && g_gameForeground && spikebuster::pacer::ShareOverlay(core::OsdPicture{}, nullptr)) {
        if (IsWindowVisible(g_overlayWindow)) ShowWindow(g_overlayWindow, SW_HIDE);
        ReleaseOsdCanvas();
        g_osdCanvas.composited = true;
        return;
    }
    if (blocks.empty()) {
        // Hidden while the game stays in front (shortcut, Show overlay, no items): over
        // a game on its own plane, empty the window instead of removing it.
        if (g_monitoring && g_gameForeground && GameOnOwnPlane() && IsWindowVisible(g_overlayWindow) && canvasNow.result) {
            if (!canvasNow.drawn.empty()) {
                std::fill(canvasNow.pixel, canvasNow.pixel + static_cast<size_t>(canvasNow.w) * canvasNow.h, 0u);
                HDC screen = GetDC(nullptr);
                HDC dc = CreateCompatibleDC(screen);
                HGDIOBJ oldBitmap = SelectObject(dc, canvasNow.result);
                SIZE size{canvasNow.w, canvasNow.h};
                POINT source{0, 0};
                BLENDFUNCTION blend{AC_SRC_OVER, 0, 255, AC_SRC_ALPHA};
                UpdateLayeredWindow(g_overlayWindow, screen, &canvasNow.position, &size, dc, &source, 0, &blend, ULW_ALPHA);
                SelectObject(dc, oldBitmap);
                DeleteDC(dc);
                ReleaseDC(nullptr, screen);
                canvasNow.drawn.clear();   // The next show redraws everything.
                canvasNow.backgroundKey = 0;
            }
            return;
        }
        if (IsWindowVisible(g_overlayWindow)) ShowWindow(g_overlayWindow, SW_HIDE);
        ReleaseOsdCanvas();
        return;
    }
    HMONITOR monitor = g_snapshot.valid && g_snapshot.monitor ? g_snapshot.monitor : MonitorFromWindow(g_settingsWindow, MONITOR_DEFAULTTOPRIMARY);
    if (toastOnly && g_toastMonitor) monitor = g_toastMonitor;
    const UINT dpi = g_previewDpi ? g_previewDpi : MonitorDpi(monitor);
    EnsureOverlayFonts(dpi);
    auto px = [&](int dip) { return MulDiv(dip, static_cast<int>(dpi), 96); };
    const int opacity = std::clamp(g_settings.overlayOpacityPct, 0, 100);

    HDC screen = GetDC(nullptr);
    HDC dc = CreateCompatibleDC(screen);
    HGDIOBJ oldFont = SelectObject(dc, g_overlayValueFont);
    OsdMetrics m;
    FillOsdMetrics(m, dc, dpi, g_settings.overlayPt * 10, opacity);
    m.largeFps = FpsLargeSetting();
    m.bareFps = core::OsdStyleSlot(g_settings.overlayItems) == 0;   // FPS only: the number alone.
    if (m.bareFps && opacity) { m.cardPadH = m.em * 45 / 100; m.cardPadV = m.em / 4; }   // FPS only: snug around the number.
    m.rightCorner = g_settings.corner == Corner::TopRight || g_settings.corner == Corner::BottomRight;
    {
        // Colors. Tiles use their theme; Classic its own (Original: the 1.14 grays).
        const int themeIndex = tiles ? g_settings.overlayTheme : g_settings.classicTheme - 1;
        auto rgb = [](uint32_t c) { return RGB((c >> 16) & 0xFF, (c >> 8) & 0xFF, c & 0xFF); };
        auto hex = [](COLORREF c) { return (static_cast<uint32_t>(GetRValue(c)) << 16) | (static_cast<uint32_t>(GetGValue(c)) << 8) | GetBValue(c); };
        if (themeIndex >= 0) {
            const auto theme = static_cast<core::OsdTheme>(std::clamp(themeIndex, 0, core::kOsdThemeCount - 1));
            const uint32_t accent = core::OsdThemeAccent(theme);
            const bool mono = theme == core::OsdTheme::Mono, black = core::OsdThemeIsBlack(theme);
            m.accent = rgb(accent);
            m.tileFill = black ? RGB(0, 0, 0) : rgb(core::BlendRgb(hex(kOsdCard), accent, mono ? 0 : 8));
            m.heroFill = black ? RGB(0, 0, 0) : rgb(core::BlendRgb(hex(kOsdCard), accent, mono ? 6 : 20));
            m.tileLabel = rgb(core::BlendRgb(hex(kOsdLabel), accent, mono || black ? 0 : 45));
            m.cardFill = m.tileFill;
            m.panelFill = black ? RGB(0, 0, 0) : kOsdPanel;
            m.titleColor = mono || black ? kOsdTitle : rgb(core::BlendRgb(hex(kOsdTitle), accent, 55));
            m.graphLine = mono ? kOsdMonoGraphLine : m.accent;
            m.mono = mono;
            if (mono) {   // Neutral grays: no blue tint in the cards and the panel either.
                m.tileFill = m.cardFill = MonoColor(m.tileFill);
                m.heroFill = MonoColor(m.heroFill);
                m.panelFill = MonoColor(m.panelFill);
            }
        }
        if (g_settings.brandColors) {
            const auto gpuColor = core::HwVendorColor(core::HwVendorOf(LatestSensors().gpuName));
            const auto cpuColor = core::HwVendorColor(core::HwVendorOf(CpuName()));
            if (gpuColor) m.hwTitleColor[0] = rgb(gpuColor);
            if (cpuColor) m.hwTitleColor[1] = rgb(cpuColor);
        }
    }
    // 1.22: each group at its own text size (a copy of the metrics at that size).
    std::array<OsdMetrics, core::kOsdGroupCount> groupMetrics;
    for (size_t g = 0; g < groupMetrics.size(); ++g) {
        const int scale = std::clamp(g_settings.groupScale[g], core::kOsdGroupScaleMin, core::kOsdGroupScaleMax);
        if (scale == 100) { m.groups[g] = nullptr; continue; }
        groupMetrics[g] = m;
        FillOsdMetrics(groupMetrics[g], dc, dpi, g_settings.overlayPt * scale / 10, opacity);
        m.groups[g] = &groupMetrics[g];
    }
    std::vector<OsdDraw> draws;
    const int noticeW = toastOnly ? OsdNoticeMinWidth(m, g_toast) : 0;
    SIZE size = tiles ? LayoutOsdTiles(m, draws, blocks, noticeW) : LayoutOsd(m, draws, blocks, twoColumns, noticeW);
    // Keep the width steady while values change, so right-corner overlays do not jump.
    // It shrinks back after 5 s without needing the extra width, or when the layout changes.
    static int keptW = 0;
    static uint64_t keptKey = 0;
    static ULONGLONG keptUntil = 0;
    // Anything that changes what is shown or how big it is starts a new layout, so the
    // overlay shrinks at once when an item, compact rows or a size changes.
    uint64_t layoutKey = 1469598103934665603ull;
    {
        auto mix = [&](uint64_t v) { layoutKey = (layoutKey ^ v) * 1099511628211ull; };
        mix(g_settings.overlayItems); mix(dpi); mix(static_cast<uint64_t>(g_settings.overlayPt)); mix(static_cast<uint64_t>(g_settings.corner));
        mix(static_cast<uint64_t>(g_settings.overlayLayout)); mix(opacity ? 1 : 0); mix(static_cast<uint64_t>(g_settings.overlayDesign));
        mix(static_cast<uint64_t>(g_settings.overlayTheme)); mix(static_cast<uint64_t>(g_settings.classicTheme)); mix(g_settings.compactOne ? 1 : 0);
        mix(g_settings.compactTwo ? 1 : 0); mix(FpsLargeSetting() ? 1 : 0); mix(static_cast<uint64_t>(g_settings.hwTitle)); mix(g_settings.cardsOnly ? 1 : 0);
        for (int scale : g_settings.groupScale) mix(static_cast<uint64_t>(scale));
        for (auto group : g_settings.overlayOrder) mix(static_cast<uint64_t>(group));
        mix(toastOnly ? 1 : 0);
    }
    const ULONGLONG nowTick = GetTickCount64();
    if (layoutKey != keptKey || nowTick > keptUntil || size.cx >= keptW) {
        if (size.cx >= keptW || layoutKey != keptKey) keptUntil = nowTick + 5000;
        keptW = size.cx; keptKey = layoutKey;
    }
    if (keptW > size.cx) {
        draws.clear();
        size = tiles ? LayoutOsdTiles(m, draws, blocks, keptW) : LayoutOsd(m, draws, blocks, twoColumns, keptW);
    }
    const int width = size.cx, height = size.cy;
    {
        // Taller than the screen: say so on the Overlay tab.
        MONITORINFO info{sizeof(info)};
        const bool tall = GetMonitorInfoW(monitor, &info) && height + px(g_settings.overlayMargin) * 2 > info.rcMonitor.bottom - info.rcMonitor.top;
        if (tall != g_overlayTooTall && !g_osdPreviewMode) { g_overlayTooTall = tall; LayoutScrollPage(kOverlayTab); }
    }
    auto& canvas = g_osdCanvas;
    bool full = false;
    if (canvas.w != width || canvas.h != height || !canvas.result) {
        // New size: new layers. They stay between frames, so a frame only redraws what changed.
        ReleaseOsdCanvas();
        BITMAPINFO info{};
        info.bmiHeader.biSize = sizeof(info.bmiHeader);
        info.bmiHeader.biWidth = width;
        info.bmiHeader.biHeight = -height;
        info.bmiHeader.biPlanes = 1;
        info.bmiHeader.biBitCount = 32;
        info.bmiHeader.biCompression = BI_RGB;
        // Three layers: the result, the text and graph in color on black, and the same in
        // white on black (its brightness is each pixel's coverage, so edges blend cleanly).
        void* bits = nullptr; void* colorBits = nullptr; void* maskBits = nullptr;
        canvas.result = CreateDIBSection(screen, &info, DIB_RGB_COLORS, &bits, nullptr, 0);
        canvas.color = CreateDIBSection(screen, &info, DIB_RGB_COLORS, &colorBits, nullptr, 0);
        canvas.mask = CreateDIBSection(screen, &info, DIB_RGB_COLORS, &maskBits, nullptr, 0);
        if (!canvas.result || !bits || !canvas.color || !colorBits || !canvas.mask || !maskBits) {
            ReleaseOsdCanvas();
            SelectObject(dc, oldFont); DeleteDC(dc); ReleaseDC(nullptr, screen);
            return;
        }
        canvas.w = width; canvas.h = height;
        canvas.pixel = static_cast<uint32_t*>(bits);
        canvas.colorPixel = static_cast<uint32_t*>(colorBits);
        canvas.maskPixel = static_cast<uint32_t*>(maskBits);
        std::fill(canvas.colorPixel, canvas.colorPixel + static_cast<size_t>(width) * height, 0u);
        std::fill(canvas.maskPixel, canvas.maskPixel + static_cast<size_t>(width) * height, 0u);
        full = true;
    }
    auto* pixel = canvas.pixel;
    auto* colorPixel = canvas.colorPixel;
    auto* maskPixel = canvas.maskPixel;

    // Background: the panel, then the cards, as premultiplied pixels with smooth corners,
    // worked out only when the size, cards or opacity change. At 0% it is transparent.
    const bool anyCard = std::any_of(draws.begin(), draws.end(), [](const OsdDraw& d) { return d.kind == OsdDraw::Card; });
    unsigned panelA = static_cast<unsigned>(opacity * 255 / 100);
    const unsigned cardA = std::min(255u, panelA + panelA / 3);
    if (!anyCard) panelA = cardA;   // One group: the panel as dark as a card would be.
    if (tiles) panelA = 0;          // Tiles: the gaps between tiles show the game.
    if (anyCard && g_settings.cardsOnly) panelA = 0;   // Classic, cards only (1.22): the same.
    auto scale = [](uint32_t p, int coverage) {   // coverage 0..256
        const uint32_t rb = ((p & 0x00FF00FFu) * static_cast<uint32_t>(coverage) >> 8) & 0x00FF00FFu;
        const uint32_t ag = (((p >> 8) & 0x00FF00FFu) * static_cast<uint32_t>(coverage)) & 0xFF00FF00u;
        return rb | ag;
    };
    {
        uint64_t key = 1469598103934665603ull;
        auto mix = [&](int64_t v) { key = (key ^ static_cast<uint64_t>(v)) * 1099511628211ull; };
        mix(width); mix(height); mix(panelA); mix(cardA); mix(m.em); mix(static_cast<int64_t>(m.panelFill)); mix(static_cast<int64_t>(m.cardFill));
        for (const auto& d : draws) if (d.kind == OsdDraw::Card) { mix(d.x); mix(d.y); mix(d.w); mix(d.h); mix(static_cast<int64_t>(d.fill)); mix(d.alpha); mix(d.radius); }
        if (key != canvas.backgroundKey || full) {
            canvas.backgroundKey = key;
            full = true;
            auto premultiply = [](COLORREF color, unsigned a) {
                return (a << 24) | ((GetRValue(color) * a / 255u) << 16) | ((GetGValue(color) * a / 255u) << 8) | (GetBValue(color) * a / 255u);
            };
            const uint32_t panel = premultiply(m.panelFill, panelA), card = premultiply(m.cardFill, cardA);
            const int panelRadius = m.em / 2, cardRadius = m.em * 35 / 100;
            auto& back = canvas.background;
            back.assign(static_cast<size_t>(width) * height, 0u);
            if (panelA)
                for (int y = 0; y < height; ++y)
                    for (int x = 0; x < width; ++x) back[static_cast<size_t>(y) * width + x] = scale(panel, RoundRectCoverage(x, y, 0, 0, width, height, panelRadius));
            // Tiles first, then the solid marks on them (legend swatch).
            std::vector<const OsdDraw*> cardDraws;
            for (const auto& d : draws) if (d.kind == OsdDraw::Card && d.alpha < 0) cardDraws.push_back(&d);
            for (const auto& d : draws) if (d.kind == OsdDraw::Card && d.alpha >= 0) cardDraws.push_back(&d);
            for (const OsdDraw* cardDraw : cardDraws) {
                const OsdDraw& d = *cardDraw;
                const unsigned a = d.alpha >= 0 ? static_cast<unsigned>(d.alpha) : cardA;
                if (!a) continue;
                const uint32_t color = d.fill != CLR_INVALID || d.alpha >= 0 ? premultiply(d.fill != CLR_INVALID ? d.fill : m.cardFill, a) : card;
                const int radius = d.radius >= 0 ? d.radius : cardRadius;
                for (int y = std::max(0, d.y); y < std::min(height, d.y + d.h); ++y)
                    for (int x = std::max(0, d.x); x < std::min(width, d.x + d.w); ++x) {
                        const int c = RoundRectCoverage(x, y, d.x, d.y, d.w, d.h, radius);
                        if (!c) continue;
                        uint32_t& p = back[static_cast<size_t>(y) * width + x];
                        p = scale(color, c) + scale(p, 256 - c);
                    }
            }
        }
    }

    // What changed since the last frame: the graph always, text where it differs.
    const int shadowRadius = std::max(1, m.em * 18 / 100), shadowDrop = std::max(0, m.em * 4 / 100);
    RECT dirty{};
    auto addDirty = [&](RECT r) {
        const int grow = (opacity ? 0 : shadowRadius * 2 + shadowDrop) + std::max(2, m.em / 8);
        InflateRect(&r, grow, grow);
        RECT bounds{0, 0, width, height};
        IntersectRect(&r, &r, &bounds);
        if (IsRectEmpty(&r)) return;
        if (IsRectEmpty(&dirty)) dirty = r; else UnionRect(&dirty, &dirty, &r);
    };
    // A text's box from its own font (1.22: the hero FPS font too, so changing digits
    // never leave parts of the old ones behind).
    std::map<HFONT, std::pair<int, int>> fontExtent;
    auto boundsOf = [&](const OsdDraw& d) -> RECT {
        if (d.kind != OsdDraw::Text) return {d.x, d.y, d.x + d.w, d.y + d.h};
        const int w = m.Width(d.font, d.text, d.title);
        auto it = fontExtent.find(d.font);
        if (it == fontExtent.end()) {
            SelectObject(dc, d.font);
            TEXTMETRICW tm{}; GetTextMetricsW(dc, &tm);
            it = fontExtent.emplace(d.font, std::make_pair(static_cast<int>(tm.tmAscent), static_cast<int>(tm.tmDescent))).first;
        }
        const int overhang = std::max(1, it->second.first / 6);   // Italic-free, but antialiased edges and side bearings.
        const int left = d.rightAlign ? d.x - w : d.x;
        return {left - overhang, d.y - it->second.first, left + w + overhang, d.y + it->second.second};
    };
    auto same = [](const OsdDraw& a, const OsdDraw& b) {
        return a.kind == b.kind && a.x == b.x && a.y == b.y && a.w == b.w && a.h == b.h && a.font == b.font && a.color == b.color &&
               a.text == b.text && a.rightAlign == b.rightAlign && a.title == b.title && a.fill == b.fill && a.alpha == b.alpha && a.radius == b.radius;
    };
    if (full || canvas.drawn.size() != draws.size()) {
        dirty = {0, 0, width, height};
    } else {
        for (size_t i = 0; i < draws.size(); ++i) {
            if (draws[i].kind == OsdDraw::Card) continue;
            if (draws[i].kind == OsdDraw::Graph) { addDirty(boundsOf(draws[i])); continue; }
            if (same(draws[i], canvas.drawn[i])) continue;
            addDirty(boundsOf(canvas.drawn[i]));
            addDirty(boundsOf(draws[i]));
        }
    }
    canvas.drawn = draws;

    MONITORINFO monitorInfo{sizeof(monitorInfo)};
    GetMonitorInfoW(monitor, &monitorInfo);
    const RECT area = monitorInfo.rcMonitor;
    const int margin = px(g_settings.overlayMargin);
    POINT position{area.left + margin, area.top + margin};
    if (m.rightCorner) position.x = area.right - width - margin;
    if (g_settings.corner == Corner::BottomLeft || g_settings.corner == Corner::BottomRight) position.y = area.bottom - height - margin;  // Grows upward.
    if (g_settings.oledShift && !g_osdPreviewMode) {
        // OLED care: a pixel step every 3 minutes, always away from the screen edge.
        const auto shift = core::PixelOrbitOffset(core::kOrbitDefaultSeconds, core::kOrbitDefaultRadius, GetTickCount64());
        position.x += m.rightCorner ? -shift.x : shift.x;
        position.y += (g_settings.corner == Corner::BottomLeft || g_settings.corner == Corner::BottomRight) ? -shift.y : shift.y;
    }
    const bool moved = position.x != canvas.position.x || position.y != canvas.position.y;

    if (!IsRectEmpty(&dirty)) {
        const int dw = dirty.right - dirty.left;
        for (int y = dirty.top; y < dirty.bottom; ++y) {
            const size_t row = static_cast<size_t>(y) * width + dirty.left;
            std::fill(colorPixel + row, colorPixel + row + dw, 0u);
            std::fill(maskPixel + row, maskPixel + row + dw, 0u);
        }
        HRGN clip = CreateRectRgnIndirect(&dirty);
        auto drawLayer = [&](bool mask) {
            SelectClipRgn(dc, clip);
            SetBkMode(dc, TRANSPARENT);
            for (const auto& d : draws) {
                if (d.kind == OsdDraw::Card) continue;
                if (d.kind == OsdDraw::Graph) {
                    RECT graph{d.x, d.y, d.x + d.w, d.y + d.h};
                    RECT overlap{};
                    if (!IntersectRect(&overlap, &graph, &dirty)) continue;
                    GraphStyle style;
                    style.floor = 0.75;   // Frame times sit near the target: keep the line low, without empty space under it.
                    style.line = m.graphLine;
                    if (d.tileGraph) style.stutter = kOsdWarning;
                    if (mask) { style.line = style.slow = style.clip = style.target = style.text = RGB(255, 255, 255); if (d.tileGraph) style.stutter = RGB(255, 255, 255); }
                    else style.target = kOsdGraphTarget;
                    DrawFrameTimeGraph(dc, graph, dpi, g_settings.graphSpan, g_overlaySmallFont, style);
                    SetBkMode(dc, TRANSPARENT);
                    continue;
                }
                SelectObject(dc, d.font);
                SetTextCharacterExtra(dc, d.title ? m.SpacingFor(d.font) : 0);
                SetTextAlign(dc, TA_BASELINE | (d.rightAlign ? TA_RIGHT : TA_LEFT));
                COLORREF color = d.color;
                if (!opacity && color == kOsdLabel) color = RGB(226, 230, 236);   // No background: labels and titles a step brighter.
                if (!opacity && color == kOsdTitle) color = RGB(195, 202, 212);
                if (m.mono && color != m.hwTitleColor[0] && color != m.hwTitleColor[1]) color = MonoColor(color);   // Vendor colors stay when chosen.
                SetTextColor(dc, mask ? RGB(255, 255, 255) : color);
                TextOutW(dc, d.x, d.y, d.text.c_str(), static_cast<int>(d.text.size()));
            }
            SetTextCharacterExtra(dc, 0);
            SetTextAlign(dc, TA_TOP | TA_LEFT);
            SelectClipRgn(dc, nullptr);
            GdiFlush();
        };
        HGDIOBJ oldBitmap = SelectObject(dc, canvas.color);
        drawLayer(false);
        SelectObject(dc, canvas.mask);
        drawLayer(true);
        SelectObject(dc, oldBitmap);
        DeleteObject(clip);

        for (int y = dirty.top; y < dirty.bottom; ++y) {
            const size_t row = static_cast<size_t>(y) * width + dirty.left;
            std::copy(canvas.background.begin() + static_cast<std::ptrdiff_t>(row), canvas.background.begin() + static_cast<std::ptrdiff_t>(row + dw), pixel + row);
        }
        // No background: a soft dark shadow under the text and graph (not an outline), so
        // they read over bright scenes. The coverage blurred by 0.18em, at 60%, 0.04em down.
        if (!opacity) {
            const int reach = shadowRadius * 2 + shadowDrop;
            RECT e = dirty; InflateRect(&e, reach, reach);
            RECT bounds{0, 0, width, height};
            IntersectRect(&e, &e, &bounds);
            const int ew = e.right - e.left, eh = e.bottom - e.top, r = shadowRadius;
            std::vector<int> a(static_cast<size_t>(ew) * eh), b(a.size());
            for (int y = 0; y < eh; ++y)
                for (int x = 0; x < ew; ++x) a[static_cast<size_t>(y) * ew + x] = static_cast<int>(maskPixel[static_cast<size_t>(y + e.top) * width + x + e.left] & 0xFFu);
            for (int pass = 0; pass < 2; ++pass) {   // Two box blurs, each across then down.
                for (int y = 0; y < eh; ++y) {
                    int sum = 0;
                    const int* line = &a[static_cast<size_t>(y) * ew];
                    for (int x = -r; x <= r; ++x) sum += line[std::clamp(x, 0, ew - 1)];
                    for (int x = 0; x < ew; ++x) {
                        b[static_cast<size_t>(y) * ew + x] = sum / (r * 2 + 1);
                        sum += line[std::min(ew - 1, x + r + 1)] - line[std::max(0, x - r)];
                    }
                }
                for (int x = 0; x < ew; ++x) {
                    int sum = 0;
                    for (int y = -r; y <= r; ++y) sum += b[static_cast<size_t>(std::clamp(y, 0, eh - 1)) * ew + x];
                    for (int y = 0; y < eh; ++y) {
                        a[static_cast<size_t>(y) * ew + x] = sum / (r * 2 + 1);
                        sum += b[static_cast<size_t>(std::min(eh - 1, y + r + 1)) * ew + x] - b[static_cast<size_t>(std::max(0, y - r)) * ew + x];
                    }
                }
            }
            for (int y = dirty.top; y < dirty.bottom; ++y)
                for (int x = dirty.left; x < dirty.right; ++x) {
                    const int sy = y - shadowDrop - e.top;
                    const unsigned shade = sy >= 0 ? static_cast<unsigned>(std::min(255, a[static_cast<size_t>(sy) * ew + (x - e.left)] * 2)) * 155u / 255u : 0u;
                    // Black, premultiplied, under any solid mark of the background (the legend swatch).
                    uint32_t& p = pixel[static_cast<size_t>(y) * width + x];
                    p = p + scale(shade << 24, static_cast<int>(256 - (p >> 24)));
                }
        }
        // Text and graph over it: color (already scaled by coverage, as drawn on black) plus
        // the background scaled by what the coverage leaves.
        for (int y = dirty.top; y < dirty.bottom; ++y)
            for (int x = dirty.left; x < dirty.right; ++x) {
                const size_t i = static_cast<size_t>(y) * width + x;
                const uint32_t mk = maskPixel[i] & 0x00FFFFFFu;
                if (!mk) continue;
                const unsigned cov = std::max({mk & 0xFFu, (mk >> 8) & 0xFFu, (mk >> 16) & 0xFFu});
                const uint32_t c = colorPixel[i];
                const unsigned cr = std::min((c >> 16) & 0xFFu, cov), cg = std::min((c >> 8) & 0xFFu, cov), cb = std::min(c & 0xFFu, cov);
                const uint32_t back = scale(pixel[i], static_cast<int>(256 - cov - (cov > 127 ? 1 : 0)));
                pixel[i] = back + ((cov << 24) | (cr << 16) | (cg << 8) | cb);
            }
    }

    const bool wasComposited = canvas.composited;
    canvas.composited = g_monitoring && g_gameForeground &&
                        spikebuster::pacer::ShareOverlay(core::OsdPicture{position.x, position.y, width, height, true}, pixel);
    if (canvas.composited) {
        if (IsWindowVisible(g_overlayWindow)) ShowWindow(g_overlayWindow, SW_HIDE);
    } else if (!IsRectEmpty(&dirty) || moved || wasComposited || !IsWindowVisible(g_overlayWindow)) {
        // Hand only the changed part to the compositor.
        HGDIOBJ oldBitmap = SelectObject(dc, canvas.result);
        SIZE windowSize{width, height};
        POINT source{0, 0};
        BLENDFUNCTION blend{AC_SRC_OVER, 0, 255, AC_SRC_ALPHA};
        UPDATELAYEREDWINDOWINFO update{sizeof(update)};
        update.hdcDst = screen;
        update.pptDst = &position;
        update.psize = &windowSize;
        update.hdcSrc = dc;
        update.pptSrc = &source;
        update.pblend = &blend;
        update.dwFlags = ULW_ALPHA;
        update.prcDirty = (IsRectEmpty(&dirty) || moved || wasComposited) ? nullptr : &dirty;
        if (!UpdateLayeredWindowIndirect(g_overlayWindow, &update)) {
            update.prcDirty = nullptr;
            UpdateLayeredWindowIndirect(g_overlayWindow, &update);
        }
        SelectObject(dc, oldBitmap);
    }
    SelectObject(dc, oldFont);
    DeleteDC(dc);
    ReleaseDC(nullptr, screen);
    // Stay on top of the game: on a move or show, and once a second.
    const ULONGLONG now = GetTickCount64();
    // 1.84: only when something covers it (core::OsdNeedsRaise).
    const bool visible = IsWindowVisible(g_overlayWindow) != FALSE;
    if (!canvas.composited && core::OsdNeedsRaise(moved, visible, GetWindow(g_overlayWindow, GW_HWNDPREV) == nullptr, now - canvas.topmostAt)) {
        SetWindowPos(g_overlayWindow, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | (visible ? 0u : SWP_SHOWWINDOW));
        canvas.topmostAt = now;
    }
    canvas.position = position;
}

void SetSamplingTimer(UINT milliseconds) {
    KillTimer(g_settingsWindow, kSampleTimer);
    SetTimer(g_settingsWindow, kSampleTimer, milliseconds, nullptr);
}

bool IsProcessAlive(DWORD processId) {
    if (!processId) return false;
    HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, processId);
    // Do not declare protected processes closed from an access failure; an id nobody has any more is closed (1.93).
    if (!process) return GetLastError() != ERROR_INVALID_PARAMETER;
    DWORD exitCode = 0;
    const bool alive = GetExitCodeProcess(process, &exitCode) && exitCode == STILL_ACTIVE;
    CloseHandle(process);
    return alive;
}

void MaybeHintNewGame(DWORD pid, HMONITOR monitor);

void SampleForeground() {
    HWND foreground = GetForegroundWindow();
    if (foreground) {
        HWND root = GetAncestor(foreground, GA_ROOT);
        if (root) foreground = root;
    }
    if (!IsEligibleWindow(foreground)) {
        g_candidateWindow = nullptr;
        g_candidateSamples = 0;
        g_gameForeground = false;
        RenderOverlay();
        if (++g_ineligibleSamples >= 2 && g_snapshot.valid && !IsProcessAlive(g_snapshot.processId)) {
            spikebuster::SetPresentationEtwTarget(0);
            ResetOverlayWatch();
            g_snapshot = {};
            UpdateHeader();
        }
        SetSamplingTimer(kIdleSampleMs);
        UpdateAnalyzerRate();
        return;
    }
    g_ineligibleSamples = 0;
    if (foreground != g_candidateWindow) { g_candidateWindow = foreground; g_candidateSamples = 1; SetSamplingTimer(kActiveSampleMs); return; }
    if (g_candidateSamples < 2) { ++g_candidateSamples; SetSamplingTimer(kActiveSampleMs); return; }
    auto next = Measure(foreground);
    if (!next.valid) return;
    g_gameForeground = true;
    const bool newApp = next.processId != g_snapshot.processId || !g_snapshot.valid;
    if (newApp) MaybeHintNewGame(next.processId, next.monitor);
    const bool changed = !Equivalent(next, g_snapshot);
    if (changed) g_snapshot = std::move(next);
    if (changed) { UpdateHeader(); UpdatePresentationPage(); }
    RenderOverlay();
    SetSamplingTimer(kActiveSampleMs);
    UpdateAnalyzerRate();
}

std::wstring ControlText(HWND control) {
    const int length = GetWindowTextLengthW(control);
    std::vector<wchar_t> buffer(static_cast<size_t>(length) + 1);
    GetWindowTextW(control, buffer.data(), length + 1);
    return buffer.data();
}

bool ParseHotkey(const std::wstring& text, UINT& modifiers, UINT& virtualKey) {
    modifiers = MOD_NOREPEAT; virtualKey = 0;
    std::wstringstream stream(text);
    std::wstring token;
    while (std::getline(stream, token, L'+')) {
        token = Lower(Trim(token));
        if (token == L"ctrl" || token == L"control") modifiers |= MOD_CONTROL;
        else if (token == L"alt") modifiers |= MOD_ALT;
        else if (token == L"shift") modifiers |= MOD_SHIFT;
        else if (token == L"win" || token == L"windows") modifiers |= MOD_WIN;
        else if (token.size() == 1 && ((token[0] >= L'a' && token[0] <= L'z') || (token[0] >= L'0' && token[0] <= L'9')))
            virtualKey = static_cast<UINT>(towupper(token[0]));
        else if (token == L"plus") virtualKey = VK_OEM_PLUS;     // 1.81: the = / + key (cap up).
        else if (token == L"minus") virtualKey = VK_OEM_MINUS;
        else if (const int number = core::FunctionKeyNumber(token)) virtualKey = VK_F1 + number - 1;
        else return false;
    }
    return virtualKey != 0;
}

// Blank turns the overlay shortcut off. Held only while a game is in front
// (SyncGameHotkeys); without one it is tried and let go, so a shortcut another
// application holds is still refused when it is picked.
bool RegisterConfiguredHotkey(bool showError) {
    if (g_hotkeyRegistered) { UnregisterHotKey(g_settingsWindow, kHotkeyId); g_hotkeyRegistered = false; }
    if (Trim(g_settings.hotkey).empty()) return true;
    UINT modifiers = 0, virtualKey = 0;
    if (!ParseHotkey(g_settings.hotkey, modifiers, virtualKey) ||
        !RegisterHotKey(g_settingsWindow, kHotkeyId, modifiers, virtualKey)) {
        if (showError) spikebuster::dialogs::ThemedMessageBox(g_settingsWindow,
            L"That overlay shortcut is already used by another application. Pick another one.",
            L"Flatline — Shortcut unavailable", MB_OK | MB_ICONWARNING);
        return false;
    }
    if (g_gameHotkeysHeld) g_hotkeyRegistered = true;
    else UnregisterHotKey(g_settingsWindow, kHotkeyId);
    return true;
}

HWND AddControl(const wchar_t* cls, const wchar_t* text, DWORD style, int x, int y, int width, int height, HWND parent, int id) {
    return CreateWindowExW(0, cls, text, WS_CHILD | WS_VISIBLE | style, x, y, width, height, parent,
        reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), g_instance, nullptr);
}

void AddTooltip(HWND control, const wchar_t* text) {
    TOOLINFOW info{sizeof(info)};
    info.uFlags = TTF_IDISHWND | TTF_SUBCLASS; info.hwnd = GetParent(control);
    info.uId = reinterpret_cast<UINT_PTR>(control); info.lpszText = const_cast<wchar_t*>(text);
    SendMessageW(g_tooltip, TTM_ADDTOOLW, 0, reinterpret_cast<LPARAM>(&info));
}

// ---------------------------------------------------------------------------
// App window: sizes, colors and the owner-drawn controls.
// ---------------------------------------------------------------------------

int Ui(int value) { return MulDiv(value, static_cast<int>(g_uiDpi), 96); }

COLORREF PageBg() { return g_settings.darkMode ? RGB(30, 33, 39) : RGB(255, 255, 255); }
COLORREF SurfaceBg() { return g_settings.darkMode ? RGB(40, 44, 52) : RGB(236, 239, 243); }
COLORREF HoverBg() { return g_settings.darkMode ? RGB(50, 55, 65) : RGB(229, 233, 238); }
COLORREF TextColor() { return g_settings.darkMode ? RGB(238, 241, 245) : RGB(28, 31, 36); }
COLORREF MutedColor() { return g_settings.darkMode ? RGB(166, 174, 187) : RGB(88, 94, 104); }
COLORREF DisabledColor() { return g_settings.darkMode ? RGB(110, 117, 128) : RGB(150, 155, 163); }
COLORREF BorderColor() { return g_settings.darkMode ? RGB(118, 127, 141) : RGB(128, 134, 144); }  // 3:1 against page and surface.
COLORREF AccentColor() { return g_settings.darkMode ? RGB(74, 166, 255) : RGB(0, 95, 184); }
COLORREF AccentFill() { return g_settings.darkMode ? RGB(41, 121, 214) : RGB(0, 95, 184); }  // 3:1 to the page; white text on it is readable.

void Fill(HDC dc, const RECT& r, COLORREF color) {
    HBRUSH brush = CreateSolidBrush(color);
    FillRect(dc, &r, brush);
    DeleteObject(brush);
}

void Frame(HDC dc, const RECT& r, COLORREF color, int thickness = 1) {
    HBRUSH brush = CreateSolidBrush(color);
    RECT ring = r;
    for (int i = 0; i < std::max(1, thickness); ++i) { FrameRect(dc, &ring, brush); InflateRect(&ring, -1, -1); }
    DeleteObject(brush);
}

// Tooltips (1.30): dark in dark mode, in the app's own colors and font. They use the
// tooltip control's documented color and margin messages, drawn only while a tip is
// shown, so they cost nothing while Flatline runs or a game plays. High contrast keeps
// Windows' own tooltip.
bool HighContrastOn() {
    HIGHCONTRASTW contrast{sizeof(contrast)};
    return SystemParametersInfoW(SPI_GETHIGHCONTRAST, sizeof(contrast), &contrast, 0) && (contrast.dwFlags & HCF_HIGHCONTRASTON);
}

bool g_darkTooltip = false;

// Tooltip text (1.53): every text passes through here on its way in, so all tips end
// their sentences with a period and wrap evenly at the tooltip's width, whatever set
// them. The text as given is kept, to wrap again when the font or width changes.
std::map<std::tuple<HWND, HWND, UINT_PTR>, std::wstring> g_tipTexts;

std::wstring ShownTipText(HWND tooltip, const std::wstring& raw) {
    const std::wstring text = core::EndSentences(raw);
    const int maxWidth = static_cast<int>(DefSubclassProc(tooltip, TTM_GETMAXTIPWIDTH, 0, 0));
    if (maxWidth <= 0) return text;
    HDC dc = GetDC(tooltip);
    if (!dc) return text;
    HGDIOBJ old = SelectObject(dc, reinterpret_cast<HFONT>(DefSubclassProc(tooltip, WM_GETFONT, 0, 0)));
    const auto measure = [dc](const std::wstring& line) {
        SIZE size{};
        GetTextExtentPoint32W(dc, line.c_str(), static_cast<int>(line.size()), &size);
        return static_cast<int>(size.cx);
    };
    // A little slack, so the control's own wrap never breaks a line again.
    std::wstring shown = core::BalanceWrap(text, maxWidth - std::max(2, Ui(2)), measure);
    SelectObject(dc, old);
    ReleaseDC(tooltip, dc);
    return shown;
}

bool IsTipString(const wchar_t* text) { return text && text != LPSTR_TEXTCALLBACKW && !IS_INTRESOURCE(text); }

void RewrapTips(HWND tooltip) {
    std::vector<std::pair<std::tuple<HWND, HWND, UINT_PTR>, std::wstring>> tips;
    for (const auto& entry : g_tipTexts) if (std::get<0>(entry.first) == tooltip) tips.push_back(entry);
    for (auto& [key, raw] : tips) {
        TOOLINFOW info{sizeof(info)};
        info.hwnd = std::get<1>(key); info.uId = std::get<2>(key);
        info.lpszText = raw.data();
        SendMessageW(tooltip, TTM_UPDATETIPTEXTW, 0, reinterpret_cast<LPARAM>(&info));
    }
}

LRESULT CALLBACK TooltipSubclassProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam, UINT_PTR, DWORD_PTR) {
    switch (message) {
    case TTM_ADDTOOLW:
    case TTM_UPDATETIPTEXTW:
    case TTM_SETTOOLINFOW: {
        const auto* info = reinterpret_cast<const TOOLINFOW*>(lParam);
        if (!info || !IsTipString(info->lpszText)) break;
        std::wstring raw = info->lpszText;
        std::wstring shown = ShownTipText(window, raw);
        g_tipTexts[{window, info->hwnd, info->uId}] = std::move(raw);
        TOOLINFOW copy = *info;
        copy.lpszText = shown.data();
        return DefSubclassProc(window, message, wParam, reinterpret_cast<LPARAM>(&copy));
    }
    case TTM_DELTOOLW:
        if (const auto* info = reinterpret_cast<const TOOLINFOW*>(lParam)) g_tipTexts.erase({window, info->hwnd, info->uId});
        break;
    case WM_SETFONT:
    case TTM_SETMAXTIPWIDTH: {
        const LRESULT result = DefSubclassProc(window, message, wParam, lParam);
        RewrapTips(window);
        return result;
    }
    case WM_NCDESTROY:
        for (auto it = g_tipTexts.begin(); it != g_tipTexts.end();) it = std::get<0>(it->first) == window ? g_tipTexts.erase(it) : std::next(it);
        break;
    }
    if (message == WM_NCPAINT && g_darkTooltip) {
        // The one-pixel frame in the theme's border color instead of black.
        RECT r{}; GetWindowRect(window, &r); OffsetRect(&r, -r.left, -r.top);
        HDC dc = GetWindowDC(window);
        Frame(dc, r, BorderColor());
        ReleaseDC(window, dc);
        return 0;
    }
    return DefSubclassProc(window, message, wParam, lParam);
}

void ApplyTooltipTheme(HWND tooltip) {
    if (!tooltip) return;
    const bool dark = g_settings.darkMode && !HighContrastOn();
    if (dark) {
        SetWindowTheme(tooltip, L"", L"");   // Without visual styles the control uses the colors below.
        SendMessageW(tooltip, TTM_SETTIPBKCOLOR, SurfaceBg(), 0);
        SendMessageW(tooltip, TTM_SETTIPTEXTCOLOR, TextColor(), 0);
        RECT margin{Ui(6), Ui(4), Ui(6), Ui(4)};
        SendMessageW(tooltip, TTM_SETMARGIN, 0, reinterpret_cast<LPARAM>(&margin));
    } else {
        SetWindowTheme(tooltip, nullptr, nullptr);   // Windows' own tooltip.
        RECT margin{};
        SendMessageW(tooltip, TTM_SETMARGIN, 0, reinterpret_cast<LPARAM>(&margin));
    }
    // Windows 11: small rounded corners and a border in the theme's color (ignored on Windows 10).
    constexpr DWORD cornerPreference = 33, borderColor = 34, roundSmall = 3;
    DwmSetWindowAttribute(tooltip, cornerPreference, &roundSmall, sizeof(roundSmall));
    const COLORREF border = dark ? BorderColor() : 0xFFFFFFFF;   // 0xFFFFFFFF: Windows' default border.
    DwmSetWindowAttribute(tooltip, borderColor, &border, sizeof(border));
    if (tooltip == g_tooltip) g_darkTooltip = dark;
    SetWindowSubclass(tooltip, TooltipSubclassProc, 1, 0);
    if (g_uiFont) SendMessageW(tooltip, WM_SETFONT, reinterpret_cast<WPARAM>(g_uiFont), FALSE);
}

void RoundFill(HDC dc, const RECT& r, COLORREF fill, COLORREF border, int radius) {
    HBRUSH brush = CreateSolidBrush(fill);
    HPEN pen = CreatePen(PS_SOLID, std::max(1, Ui(1)), border);
    HGDIOBJ oldBrush = SelectObject(dc, brush), oldPen = SelectObject(dc, pen);
    RoundRect(dc, r.left, r.top, r.right, r.bottom, radius, radius);
    SelectObject(dc, oldBrush); SelectObject(dc, oldPen);
    DeleteObject(brush); DeleteObject(pen);
}

bool FocusVisible(HWND control) {
    return GetFocus() == control && !(SendMessageW(control, WM_QUERYUISTATE, 0, 0) & UISF_HIDEFOCUS);
}

void FocusRing(HDC dc, RECT r, COLORREF color = CLR_INVALID, int inset = 2) {
    InflateRect(&r, -Ui(inset), -Ui(inset));
    Frame(dc, r, color == CLR_INVALID ? AccentColor() : color, std::max(1, Ui(2)));
}

int TextWidth(const std::wstring& text, HFONT font) {
    if (!g_settingsWindow || !font) return Ui(static_cast<int>(text.size()) * 7);
    HDC dc = GetDC(g_settingsWindow);
    HGDIOBJ old = SelectObject(dc, font);
    SIZE size{};
    GetTextExtentPoint32W(dc, text.c_str(), static_cast<int>(text.size()), &size);
    SelectObject(dc, old);
    ReleaseDC(g_settingsWindow, dc);
    return size.cx;
}

int UiTextWidth(const wchar_t* text) { return TextWidth(text, g_uiFont); }

// Settings > About: the support button (text and the page it opens).
constexpr const wchar_t* kSupportText = L"Support me on Ko-fi";
constexpr const wchar_t* kSupportUrl = L"https://ko-fi.com/eek9x";
constexpr const wchar_t* kFeedbackText = L"Send feedback";

int UiTextHeight() {
    if (!g_settingsWindow || !g_uiFont) return Ui(16);
    HDC dc = GetDC(g_settingsWindow);
    HGDIOBJ old = SelectObject(dc, g_uiFont);
    TEXTMETRICW metrics{}; GetTextMetricsW(dc, &metrics);
    SelectObject(dc, old);
    ReleaseDC(g_settingsWindow, dc);
    return metrics.tmHeight + metrics.tmExternalLeading;
}

// Height of text wrapped to `width` pixels in the UI font (or `font`).
int UiWrappedTextHeight(const std::wstring& text, int width, HFONT font = nullptr) {
    if (!font) font = g_uiFont;
    if (!g_settingsWindow || !font || width <= 0) return UiTextHeight() * 2;
    HDC dc = GetDC(g_settingsWindow);
    HGDIOBJ old = SelectObject(dc, font);
    RECT rect{0, 0, width, 0};
    DrawTextW(dc, text.empty() ? L" " : text.c_str(), -1, &rect, DT_CALCRECT | DT_WORDBREAK | DT_NOPREFIX);
    SelectObject(dc, old);
    ReleaseDC(g_settingsWindow, dc);
    return rect.bottom - rect.top;
}

// One grid for the whole app (DIP): 12 padding, 28 rows, gaps of 4, 8 and 16.
int RowH() { return std::max(Ui(28), UiTextHeight() + Ui(10)); }
int ButtonW(const wchar_t* text) { return std::max(Ui(72), UiTextWidth(text) + Ui(24)); }

// Analyzer statistics table: a header row and one row per metric.
int StatsTableHeaderHeight() { return UiTextHeight() * 85 / 100 + Ui(10); }
int StatsTableRowHeight() { return UiTextHeight() + Ui(4); }
int StatsTableHeight() { return StatsTableHeaderHeight() + static_cast<int>(core::kFrameStatsRowCount) * StatsTableRowHeight() + Ui(2); }

constexpr std::array<const wchar_t*, kTabCount> kTabLabels{L"Overview", L"Overlay", L"Analyzer", L"G-SYNC", L"Motion", L"HDR", L"Settings"};
// 1.93: the G-SYNC tab carries the name the card's owner knows.
const wchar_t* TabLabel(int tab) { return tab == kGsyncTab ? core::VrrTabLabel(g_otherGpu.vendor) : kTabLabels[static_cast<size_t>(tab)]; }

int TabIndexForId(int id) { return id >= kIdTabFirst && id < kIdTabFirst + kTabCount ? id - kIdTabFirst : -1; }
bool IsModeId(int id) { return id >= kIdModeFirst && id < kIdModeFirst + 3; }
bool IsEngineId(int id) { return id >= kIdEngineFirst && id < kIdEngineFirst + 3; }
bool IsPacingId(int id) { return id >= kIdPacingFirst && id < kIdPacingFirst + 3; }
bool IsSpanId(int id) { return id >= kIdSpanFirst && id < kIdSpanFirst + 3; }
bool IsLayoutId(int id) { return id >= kIdLayoutFirst && id < kIdLayoutFirst + 2; }
bool IsFpsSizeId(int id) { return id >= kIdFpsSizeFirst && id < kIdFpsSizeFirst + 2; }
bool IsDesignId(int id) { return id >= kIdDesignFirst && id < kIdDesignFirst + core::kOsdDesignCount; }
bool IsRateId(int id) { return id >= kIdRateFirst && id < kIdRateFirst + core::kOsdRateCount; }
bool IsThemeId(int id) { return id >= kIdThemeFirst && id < kIdThemeFirst + 3; }
bool IsCornerId(int id) { return id >= kIdCornerFirst && id < kIdCornerFirst + 4; }
bool IsItemId(int id) { return id >= kIdItemFirst && id < kIdItemFirst + core::kOsdItemCount; }
bool IsLatencyShowId(int id) { return id >= kIdLatencyShowFirst && id <= kIdLatencyShowFirst + core::kLatencyMetricCount; }
bool IsSectionId(int id) { return id >= kIdSectionFirst && id < kIdSectionFirst + kSectionCount; }
bool IsPresetId(int id) { return id >= kIdPresetFirst && id < kIdPresetFirst + core::kOsdPresetCount; }
bool IsGroupAllId(int id) { return id >= kIdGroupAllFirst && id < kIdGroupAllFirst + core::kOsdGroupCount; }
bool IsFlickerAppId(int id) { return id >= kIdFlickerAppFirst && id < kIdFlickerAppFirst + kMaxFlickerApps; }
bool IsCheckId(int id) { return IsFlickerAppId(id) || IsItemId(id) || IsLatencyShowId(id) || IsGroupAllId(id) || id == kIdShowOverlay || id == kIdOledShift || id == kIdCloseToTray || id == kIdCapNewGames || id == kIdGpuCut || id == kIdCompactRows || id == kIdStartWithWindows || id == kIdPowerSound || id == kIdPowerCapGuard || id == kIdPowerClose || id == kIdPowerOverlayAlert || id == kIdLatencyInput ||
    id == kIdCardsOnly || id == kIdBrandColors || id == kIdOverlayLatencyInput || id == kIdMotionCompare ||
    id == kIdHdrFixOn || id == kIdHdrFixBlack || id == kIdHdrFixTonemap || id == kIdHdrFixCompare ||
    id == kIdSdrHdrOn || id == kIdSdrHdrLimit || id == kIdSdrHdrSrgb || id == kIdExpOverlayBlock || id == kIdExpBgApps || id == kIdPresentLayered || id == kIdHdrSwitch || id == kIdExpMotion || id == kIdInGameKeysOn || id == kIdLoadCap || id == kIdAboutAuto || id == kIdAmdCap; }

int OverviewMinHeight();
void SetVisible(HWND control, bool visible);

int GsyncSideBySideWidth();
int ComboWidthForText(int textW);
// 1.90: the load-based cap's row (Experimental build only).
constexpr const wchar_t* kLoadCapText = L"Lower the cap in heavy scenes (experimental)";
std::wstring LoadCapLowText(int fps) { return L"to " + std::to_wstring(fps) + L" fps"; }

bool WindowsHdrOn();   // The HDR tab's switch.

// Smallest client width: the tab row and the widest fixed row of the Overview.
// 1.65: and the G-SYNC tab's lists beside their labels (with the short Alt+F shortcut
// in 1.63 the window got narrow enough to stack them at some sizes, which looked broken).
int MinimumClientWidth() {
    const int limiterRow = std::max({UiTextWidth(L"Limiter"), UiTextWidth(L"Method"), UiTextWidth(L"Cap"), UiTextWidth(L"Pacing")}) + Ui(12) + 3 * std::max({Ui(56), UiTextWidth(L"NVIDIA") + Ui(20), TextWidth(L"Low latency", g_boldFont) + Ui(12), TextWidth(L"Recommended", g_boldFont) + Ui(12)});
    const int bottomRow = Ui(26) + UiTextWidth((L"Show overlay (" + g_settings.hotkey + L")").c_str()) + Ui(4) + Ui(8) + ButtonW(L"Check other apps") + Ui(8) + ButtonW(L"Export report");
    // 1.41: every tab label (bold, as when selected) with a little room around it.
    int tabRow = 0;
    if (g_settingsWindow && g_boldFont)   // Measured once the window has its fonts.
        for (int i = 0; i < kTabCount; ++i) tabRow += TextWidth(TabLabel(i), g_boldFont) + Ui(8);
    // The G-SYNC page: its content stops 16 DIP short of the scroll bar, which always keeps its place.
    const int gsyncRow = g_settingsWindow && g_uiFont ? GsyncSideBySideWidth() + Ui(12) + Ui(16) + GetSystemMetricsForDpi(SM_CXVSCROLL, g_windowDpi) : 0;
    const int loadCapRow = kExperimentalBuild ? Ui(29) + UiTextWidth(kLoadCapText) + Ui(8) + ComboWidthForText(UiTextWidth(LoadCapLowText(160).c_str())) : 0;
    return std::max({Ui(320), limiterRow + Ui(24), bottomRow + Ui(24), loadCapRow + Ui(24), tabRow + Ui(24), gsyncRow});
}

// Smallest client size: that width and the Overview stack (OverviewMinHeight).
SIZE MinimumClientSize() {
    return {MinimumClientWidth(), Ui(12) + RowH() + Ui(12) + OverviewMinHeight() + Ui(16)};
}

using SetPreferredAppModeFn = int (WINAPI*)(int);
using AllowDarkModeForWindowFn = BOOL (WINAPI*)(HWND, BOOL);
SetPreferredAppModeFn g_setPreferredAppMode{};
AllowDarkModeForWindowFn g_allowDarkModeForWindow{};
using FlushMenuThemesFn = void (WINAPI*)();
FlushMenuThemesFn g_flushMenuThemes{};

void InitializeDarkModeSupport() {
    HMODULE theme = LoadLibraryExW(L"uxtheme.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!theme) return;
    g_setPreferredAppMode = reinterpret_cast<SetPreferredAppModeFn>(GetProcAddress(theme, MAKEINTRESOURCEA(135)));
    g_allowDarkModeForWindow = reinterpret_cast<AllowDarkModeForWindowFn>(GetProcAddress(theme, MAKEINTRESOURCEA(133)));
    if (g_setPreferredAppMode) g_setPreferredAppMode(1);
    g_flushMenuThemes = reinterpret_cast<FlushMenuThemesFn>(GetProcAddress(theme, MAKEINTRESOURCEA(136)));
}

// Windows' "Choose your app mode" (Settings > Personalization > Colors).
bool WindowsAppsUseDark() {
    DWORD light = 1, size = sizeof(light);
    if (RegGetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize", L"AppsUseLightTheme",
                     RRF_RT_REG_DWORD, nullptr, &light, &size) != ERROR_SUCCESS) return true;   // Unknown: Flatline's default, dark.
    return light == 0;
}

void SyncUpdateLine();

bool ThemeIsDark() { return g_settings.themeMode == 2 ? WindowsAppsUseDark() : g_settings.themeMode == 0; }

UINT g_fontDpi = 0;   // What the fonts and the controls' own sizes were made for.
void RecreateUiFont() {
    g_fontDpi = g_uiDpi;
    for (HFONT* font : {&g_uiFont, &g_boldFont, &g_tileFont, &g_captionFont, &g_linkFont}) if (*font) { DeleteObject(*font); *font = nullptr; }
    g_uiFont = MakeFont(kUiFontTenths, g_uiDpi, FW_NORMAL, DEFAULT_QUALITY, UiFace());
    g_boldFont = MakeFont(kUiFontTenths, g_uiDpi, FW_SEMIBOLD, DEFAULT_QUALITY, UiFace());
    g_tileFont = MakeFont(135, g_uiDpi, FW_SEMIBOLD, DEFAULT_QUALITY, UiFace());
    g_captionFont = MakeFont(90, g_uiDpi, FW_NORMAL, DEFAULT_QUALITY, UiFace());
    // Links (Not a game): underlined, so they read as something to click.
    g_linkFont = CreateFontW(-MulDiv(kUiFontTenths, static_cast<int>(g_uiDpi), 720), 0, 0, 0, FW_NORMAL, FALSE, TRUE, FALSE, DEFAULT_CHARSET,
        OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, DEFAULT_QUALITY, DEFAULT_PITCH | FF_DONTCARE, UiFace());
    EnumChildWindows(g_settingsWindow, [](HWND child, LPARAM font) -> BOOL {
        SendMessageW(child, WM_SETFONT, font, FALSE); return TRUE;   // Not drawn yet: every caller redraws the window once.
    }, reinterpret_cast<LPARAM>(g_uiFont));
    for (HWND field : {g_controls.hotkey, g_controls.reportHotkey, g_controls.notGameHotkey, g_controls.motionHotkey, g_controls.exclusions, g_controls.allow,
                       g_controls.inGameKeys[0], g_controls.inGameKeys[1], g_controls.inGameKeys[2], g_controls.inGameKeys[3]})
        if (field) SendMessageW(field, EM_SETMARGINS, EC_LEFTMARGIN | EC_RIGHTMARGIN, MAKELONG(Ui(8), Ui(8)));
    ApplyTooltipTheme(g_tooltip);   // The old font is gone: the tooltip takes the new one.
    for (HWND link : g_links) SendMessageW(link, WM_SETFONT, reinterpret_cast<WPARAM>(g_linkFont), FALSE);
    SyncUpdateLine();   // Its link is bold while it names a newer version.
    for (HWND bold : {g_controls.gameName, g_controls.flickerHeader, g_controls.presentHeader, g_controls.amdCapHeader, g_controls.itemsHeader, g_controls.styleHeader, g_controls.presentationGrade, g_controls.exclusionsLabel, g_controls.allowLabel,
                      g_controls.motionGame, g_controls.hdrDisplayHeader, g_controls.hdrGameHeader, g_controls.hdrModsHeader, g_controls.hdrFixHeader, g_controls.sdrHdrHeader})
        if (bold) SendMessageW(bold, WM_SETFONT, reinterpret_cast<WPARAM>(g_boldFont), FALSE);
    // Owner-drawn combo boxes (all of them, 1.22): the closed box and the list rows follow the font.
    EnumChildWindows(g_settingsWindow, [](HWND child, LPARAM) -> BOOL {
        wchar_t cls[32]{};
        GetClassNameW(child, cls, 32);
        if (_wcsicmp(cls, WC_COMBOBOXW) == 0) {
            SendMessageW(child, CB_SETITEMHEIGHT, static_cast<WPARAM>(-1), ComboFieldItemHeight());
            SendMessageW(child, CB_SETITEMHEIGHT, 0, ComboListItemHeight());
        }
        return TRUE;
    }, 0);
    std::vector<HWND> sliders{g_controls.textSizeSlider, g_controls.capSlider, g_controls.marginSlider, g_controls.textSlider, g_controls.bgSlider, g_controls.vrrSlider, g_controls.motionGain};
    sliders.insert(sliders.end(), g_controls.groupScales.begin(), g_controls.groupScales.end());
    for (HWND slider : sliders)
        if (slider) SendMessageW(slider, TBM_SETTHUMBLENGTH, Ui(20), 0);
}

// ---------------------------------------------------------------------------
// Text size and window size (1.36). Everything in the window is drawn at
// g_uiDpi = the window's DPI x g_uiZoom, so the whole window scales like Phosphor's:
// dragging its width changes the size of everything, and taller shows more. The
// window always opens at the text size (Settings > General); a dragged size lasts
// until Flatline closes.

// The window frame around the client area, in pixels.
SIZE FrameExtra(HWND window) {
    RECT frame{0, 0, 100, 100};
    AdjustWindowRectExForDpi(&frame, static_cast<DWORD>(GetWindowLongPtrW(window, GWL_STYLE)), FALSE,
        static_cast<DWORD>(GetWindowLongPtrW(window, GWL_EXSTYLE)), g_windowDpi);
    return {frame.right - frame.left - 100, frame.bottom - frame.top - 100};
}

RECT WorkAreaOf(HWND window) {
    MONITORINFO info{sizeof(info)};
    GetMonitorInfoW(MonitorFromWindow(window, MONITOR_DEFAULTTONEAREST), &info);
    return info.rcWork;
}

// MinimumClientWidth at 100% text size, whatever the size now: measured with the
// 100% fonts. Text doesn't grow by exactly the text size's percent (font hinting),
// so the width measured at 125% and divided by 1.25 is not this number.
int MinimumClientWidthAt100() {
    if (g_uiZoom == 100 || !g_uiFont) return MinimumClientWidth();
    static UINT cachedDpi = 0;
    static std::wstring cachedKeys;
    static bool cachedTabs = false;
    static int cached = 0;
    const bool tabs = g_settingsWindow && g_boldFont;
    if (cached && cachedDpi == g_windowDpi && cachedKeys == g_settings.hotkey && cachedTabs == tabs) return cached;
    const UINT dpi = g_uiDpi;
    HFONT ui = g_uiFont, bold = g_boldFont;
    g_uiDpi = g_windowDpi;
    g_uiFont = MakeFont(kUiFontTenths, g_uiDpi, FW_NORMAL, DEFAULT_QUALITY, UiFace());
    g_boldFont = bold ? MakeFont(kUiFontTenths, g_uiDpi, FW_SEMIBOLD, DEFAULT_QUALITY, UiFace()) : nullptr;
    const int width = MinimumClientWidth();
    if (g_uiFont) DeleteObject(g_uiFont);
    if (g_boldFont) DeleteObject(g_boldFont);
    g_uiDpi = dpi; g_uiFont = ui; g_boldFont = bold;
    cachedDpi = g_windowDpi; cachedKeys = g_settings.hotkey; cachedTabs = tabs; cached = width;
    return width;
}

// Client width at 100%, in pixels at the window's DPI: 372 DIP, or wider when the
// tab row or the Overview's fixed rows need it (a long shortcut name). 1.63: the
// width at 100% counts at every text size, so the window at 125% is at least 125%
// as wide as at 100% (with the short Alt+F shortcut the tab row sets the width,
// and its bold text grows by less than the text size); and wider still where the
// text at this size needs more than that.
int BaseClientWidth() {
    const int at100 = std::max(MulDiv(kBaseClientW, static_cast<int>(g_windowDpi), 96), MinimumClientWidthAt100());
    const int here = MulDiv(std::max(Ui(kBaseClientW), MinimumClientWidth()), 100, g_uiZoom);
    return std::max({1, at100, here});
}

// Height that shows the whole Overview at the current zoom. Shorter windows scroll it.
int FullClientHeight() { return std::max(Ui(kBaseClientH), static_cast<int>(MinimumClientSize().cy)); }

// Shortest the window may get at the current zoom: the tabs and a few rows of the page.
int SmallestClientHeight() { return Ui(12) + RowH() + Ui(12) + Ui(140) + Ui(16); }

// Largest zoom whose width fits the screen the window is on.
int MaxUiZoom(HWND window) {
    const RECT work = WorkAreaOf(window);
    const int fit = MulDiv(static_cast<int>(work.right - work.left) - FrameExtra(window).cx, 100, BaseClientWidth());
    return std::clamp(fit, kMinUiZoom, kMaxUiZoom);
}

// Smallest zoom: 80% for dragging, lower when the text size slider is set lower.
int MinUiZoom() { return std::min(kMinUiZoom, g_settings.textSize); }

int ZoomForClientWidth(HWND window, int clientW) {
    return std::clamp(static_cast<int>(std::lround(clientW * 100.0 / BaseClientWidth())), MinUiZoom(), std::max(MinUiZoom(), MaxUiZoom(window)));
}

// New zoom: fonts, tooltip width and every size follow. The caller lays the window out.
void ApplyUiZoom(int zoom) {
    g_uiZoom = std::clamp(zoom, MinUiZoom(), kMaxUiZoom);
    g_uiDpi = static_cast<UINT>(std::max(24, MulDiv(static_cast<int>(g_windowDpi), g_uiZoom, 100)));
    if (g_uiDpi == g_fontDpi) return;   // The size the window already has, as at start.
    if (g_tooltip) SendMessageW(g_tooltip, TTM_SETMAXTIPWIDTH, 0, Ui(kTooltipWidth));   // Tooltips wrap at the same width at any size.
    RecreateUiFont();
}

// The window at its default size for the text size: the whole Overview, as tall as the
// screen allows. anchorBottomRight keeps the bottom-right corner (the default place);
// otherwise the top-left corner stays. Always inside the work area.
void ApplyDefaultWindowSize(HWND window, bool anchorBottomRight) {
    if (!window || !g_controls.tabs[0]) return;
    ApplyUiZoom(std::min(g_settings.textSize, MaxUiZoom(window)));
    const SIZE extra = FrameExtra(window);
    const RECT work = WorkAreaOf(window);
    const int w = MulDiv(BaseClientWidth(), g_uiZoom, 100) + extra.cx;
    const int h = std::min(FullClientHeight() + static_cast<int>(extra.cy), static_cast<int>(work.bottom - work.top));
    RECT now{}; GetWindowRect(window, &now);
    int x = anchorBottomRight ? now.right - w : now.left;
    int y = anchorBottomRight ? now.bottom - h : now.top;
    x = std::clamp(x, static_cast<int>(work.left), std::max(static_cast<int>(work.left), static_cast<int>(work.right) - w));
    y = std::clamp(y, static_cast<int>(work.top), std::max(static_cast<int>(work.top), static_cast<int>(work.bottom) - h));
    const bool zoomFollowed = g_zoomFollowsWidth;
    g_zoomFollowsWidth = false;   // The size comes from the zoom here, not the other way round.
    SetWindowPos(window, nullptr, x, y, w, h, SWP_NOZORDER | SWP_NOACTIVATE);
    g_zoomFollowsWidth = zoomFollowed;
    LayoutSettingsControls(window);
    RedrawWindow(window, nullptr, nullptr, RDW_INVALIDATE | RDW_ALLCHILDREN | RDW_ERASE | RDW_FRAME);
}

// The resize grip in the bottom-right corner (as in Phosphor): three rows of dots.
RECT SizeGripRect(HWND window) {
    RECT client{}; GetClientRect(window, &client);
    return {client.right - Ui(16), client.bottom - Ui(12), client.right, client.bottom};
}

void PaintSizeGrip(HWND window, HDC dc) {
    const RECT r = SizeGripRect(window);
    POINT cursor{}; GetCursorPos(&cursor); ScreenToClient(window, &cursor);
    const bool hot = PtInRect(&r, cursor) != FALSE;
    HBRUSH brush = CreateSolidBrush(hot ? TextColor() : MutedColor());
    const int dot = std::max(2, Ui(2)), step = Ui(4);
    const int x0 = r.right - Ui(4), y0 = r.bottom - Ui(3);
    for (int row = 0; row < 3; ++row)
        for (int i = 0; i <= row; ++i) {
            const int cx = x0 - (row - i) * step, cy = y0 - i * step;
            RECT d{cx - dot / 2, cy - dot / 2, cx - dot / 2 + dot, cy - dot / 2 + dot};
            FillRect(dc, &d, brush);
        }
    DeleteObject(brush);
}

void PaintTab(const DRAWITEMSTRUCT* draw, int index) {
    const bool active = index == g_activeTab;
    const bool hovered = draw->hwndItem == g_hoverButton;
    Fill(draw->hDC, draw->rcItem, active ? SurfaceBg() : hovered ? HoverBg() : PageBg());
    if (active) {
        RECT bar = draw->rcItem; bar.top = bar.bottom - Ui(2);
        Fill(draw->hDC, bar, AccentColor());
    }
    SetBkMode(draw->hDC, TRANSPARENT);
    SetTextColor(draw->hDC, active || hovered ? TextColor() : MutedColor());
    HGDIOBJ old = SelectObject(draw->hDC, active ? g_boldFont : g_uiFont);
    RECT text = draw->rcItem;
    DrawTextW(draw->hDC, TabLabel(index), -1, &text, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX | DT_END_ELLIPSIS);
    SelectObject(draw->hDC, old);
    if ((draw->itemState & ODS_FOCUS) && !(draw->itemState & ODS_NOFOCUSRECT)) FocusRing(draw->hDC, draw->rcItem);
}

void PaintButton(const DRAWITEMSTRUCT* draw) {
    const bool pressed = (draw->itemState & ODS_SELECTED) != 0;
    const bool disabled = (draw->itemState & ODS_DISABLED) != 0;
    const bool hovered = draw->hwndItem == g_hoverButton && !disabled;
    Fill(draw->hDC, draw->rcItem, PageBg());
    COLORREF fill = hovered ? HoverBg() : SurfaceBg();
    if (pressed) fill = g_settings.darkMode ? RGB(34, 38, 45) : RGB(214, 219, 226);
    RoundFill(draw->hDC, draw->rcItem, fill, disabled ? SurfaceBg() : BorderColor(), Ui(6));
    std::array<wchar_t, 96> text{}; GetWindowTextW(draw->hwndItem, text.data(), static_cast<int>(text.size()));
    SetBkMode(draw->hDC, TRANSPARENT);
    SetTextColor(draw->hDC, disabled ? DisabledColor() : TextColor());
    RECT label = draw->rcItem; InflateRect(&label, -Ui(8), 0);
    DrawTextW(draw->hDC, text.data(), -1, &label, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);
    if ((draw->itemState & ODS_FOCUS) && !(draw->itemState & ODS_NOFOCUSRECT)) FocusRing(draw->hDC, draw->rcItem);
}

// One button of a segmented control: [Off | NVIDIA | Manual]. The group's outer
// corners are square; the selected segment is filled.
void PaintSegment(const DRAWITEMSTRUCT* draw, bool selected) {
    const bool disabled = (draw->itemState & ODS_DISABLED) != 0;
    const bool hovered = draw->hwndItem == g_hoverButton && !disabled;
    const bool pressed = (draw->itemState & ODS_SELECTED) != 0;
    COLORREF fill = selected ? (disabled ? HoverBg() : AccentFill()) : hovered ? HoverBg() : SurfaceBg();   // Disabled: the choice stays visible, a step lighter.
    if (pressed && !selected) fill = g_settings.darkMode ? RGB(34, 38, 45) : RGB(214, 219, 226);
    Fill(draw->hDC, draw->rcItem, fill);
    Frame(draw->hDC, draw->rcItem, selected && !disabled ? AccentFill() : BorderColor(), std::max(1, Ui(1)));
    std::array<wchar_t, 32> text{}; GetWindowTextW(draw->hwndItem, text.data(), static_cast<int>(text.size()));
    SetBkMode(draw->hDC, TRANSPARENT);
    SetTextColor(draw->hDC, selected && !disabled ? RGB(255, 255, 255) : disabled ? (selected ? MutedColor() : DisabledColor()) : TextColor());
    HGDIOBJ old = SelectObject(draw->hDC, selected && !disabled ? g_boldFont : g_uiFont);
    RECT label = draw->rcItem; InflateRect(&label, -Ui(4), 0);
    DrawTextW(draw->hDC, text.data(), -1, &label, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);
    SelectObject(draw->hDC, old);
    if ((draw->itemState & ODS_FOCUS) && !(draw->itemState & ODS_NOFOCUSRECT))
        FocusRing(draw->hDC, draw->rcItem, selected ? RGB(255, 255, 255) : AccentColor(), 3);
}

// A group's "All" box: 1 when every item is on, 2 (a dash) when some are, 0 when none.
int GroupAllState(int group) {
    const core::OsdMask all = core::OsdGroupAllMask(static_cast<core::OsdGroup>(group), kOsdMotionOffered);
    const core::OsdMask on = g_settings.overlayItems & all;
    return on == all ? 1 : on ? 2 : 0;
}

bool FlickerChecked(const std::wstring& exe);
bool InList(const std::wstring& list, const std::wstring& exe);
void SetFlickerFix(const std::wstring& exe, bool on);
void SyncMotionFixedRefresh(bool chosen);
std::wstring FlickerExeAt(int index);
bool FlickerRemovable();

bool LimiterHasGame();
bool g_hdrFixCompare = false;   // 1.42: HDR fixes split screen (until Flatline closes).

// 1.48 Experimental features' settings ("exp." keys, see Settings::experimental), and those of
// features that have moved to Stable (core/moved_settings.h).
constexpr wchar_t kExpOverlayOn[] = L"exp.overlayblock.on";
constexpr wchar_t kExpOverlayIds[] = L"exp.overlayblock.ids";
constexpr wchar_t kExpOverlayFiles[] = L"exp.overlayblock.files";
constexpr wchar_t kExpBgAppsOn[] = L"exp.bgapps.on";
constexpr wchar_t kExpBgAppsNote[] = L"exp.bgapps.state";
constexpr wchar_t kExpCompareSince[] = L"exp.compare.since";
constexpr wchar_t kExpMotionOn[] = L"exp.motion.on";               // 1.60: motion clarity, rebuilt.
constexpr wchar_t kExpAmdFlicker[] = L"exp.amd.flicker";            // 1.93: apps FreeSync goes off for, comma-separated.
constexpr wchar_t kExpAmdCap[] = L"exp.amd.cap";                    // 1.93: Radeon Chill as the driver cap.

// Vulkan/OpenGL present method (1.53): the driver's global value (core::PresentMethod), -1 not read yet.
int g_presentMethod = -1;
bool g_presentBusy = false;          // A change is with the driver.
std::wstring g_presentError;

// 1.93: apps that flicker on an AMD card (the driver has no setting per app): FreeSync goes off on the
// display a listed app is on while that app is in front.
std::wstring g_freeSyncOffOn;        // That display now ("\\\\.\\DISPLAY1"), empty: none.
void SyncFreeSync();

std::wstring ExpValue(const wchar_t* key) {
    const auto it = g_settings.experimental.find(key);
    return it == g_settings.experimental.end() ? std::wstring() : it->second;
}
void SetExpValue(const wchar_t* key, const std::wstring& value) {
    if (value.empty()) g_settings.experimental.erase(key);
    else g_settings.experimental[key] = value;
}
bool ExpOn(const wchar_t* key) { return ExpValue(key) == L"1"; }

// 1.81: in-game shortcuts for the cap and pacing (core/ingame_keys.h). In a key's setting,
// missing means the default and "none" means cleared.
struct InGameKey { const wchar_t* setting; const wchar_t* fallback; const wchar_t* label; bool repeats; };
enum InGameKeySlot : size_t { kCapUpKey, kCapDownKey, kCapToggleKey, kPacingKey };   // Order of kInGameKeys.
constexpr InGameKey kInGameKeys[4]{
    {core::kInGameCapUpSetting, core::kCapUpShortcut, L"Cap up", true},
    {core::kInGameCapDownSetting, core::kCapDownShortcut, L"Cap down", true},
    {core::kInGameCapToggleSetting, core::kCapToggleShortcut, L"Cap on and off", false},
    {core::kInGamePacingSetting, core::kPacingShortcut, L"Pacing", false},
};
bool g_inGameKeyHeld[4]{};
bool InGameKeysOn() { return ExpOn(core::kInGameKeysSetting); }
std::wstring InGameKeyText(size_t i) {
    const auto it = g_settings.experimental.find(kInGameKeys[i].setting);
    if (it == g_settings.experimental.end()) return kInGameKeys[i].fallback;
    return it->second == L"none" ? std::wstring() : it->second;
}
void SetInGameKeyText(size_t i, const std::wstring& text) { SetExpValue(kInGameKeys[i].setting, text.empty() ? L"none" : text); }
int InGameKeyIndex(HWND field) {
    for (int i = 0; i < 4; ++i) if (field && field == g_controls.inGameKeys[i]) return i;
    return -1;
}

// Held only while a game is in front, like the overlay shortcut, and only while
// the setting is on. The cap up and down keys repeat while held.
bool RegisterInGameKey(size_t i, bool showError) {
    const int id = kInGameKeyIdFirst + static_cast<int>(i);
    UnregisterHotKey(g_settingsWindow, id);
    g_inGameKeyHeld[i] = false;
    const std::wstring text = Trim(InGameKeyText(i));
    if (!InGameKeysOn() || text.empty()) return true;
    UINT modifiers = 0, virtualKey = 0;
    if (!ParseHotkey(text, modifiers, virtualKey) ||
        !RegisterHotKey(g_settingsWindow, id, kInGameKeys[i].repeats ? modifiers & ~static_cast<UINT>(MOD_NOREPEAT) : modifiers, virtualKey)) {
        if (showError) spikebuster::dialogs::ThemedMessageBox(g_settingsWindow,
            (std::wstring(L"The ") + kInGameKeys[i].label + L" shortcut (" + text + L") is invalid or already used by another application.\n\nExamples: Alt+P, Ctrl+Shift+F11").c_str(),
            L"Flatline — Shortcut unavailable", MB_OK | MB_ICONWARNING);
        return false;
    }
    if (g_gameHotkeysHeld) g_inGameKeyHeld[i] = true;
    else UnregisterHotKey(g_settingsWindow, id);
    return true;
}
void RegisterInGameKeys(bool showError) {
    for (size_t i = 0; i < std::size(kInGameKeys); ++i)
        if (!RegisterInGameKey(i, showError)) showError = false;   // One message at most.
}
void RetryInGameKeys() {
    for (size_t i = 0; i < std::size(kInGameKeys); ++i)
        if (!g_inGameKeyHeld[i] && InGameKeysOn() && !Trim(InGameKeyText(i)).empty()) RegisterInGameKey(i, false);
}

// Which other Flatline shortcut already uses these keys (nullptr: none).
const wchar_t* ShortcutTakenBy(HWND field, const std::wstring& text) {
    if (text.empty()) return nullptr;
    const auto key = Lower(text);
    auto uses = [&](HWND other, const std::wstring& keys) { return field != other && key == Lower(Trim(keys)); };
    if (uses(g_controls.hotkey, g_settings.hotkey)) return L"That's the overlay shortcut. Pick another.";
    if (uses(g_controls.reportHotkey, g_settings.reportHotkey)) return L"That's the report shortcut. Pick another.";
    if (uses(g_controls.notGameHotkey, g_settings.notGameHotkey)) return L"That's the Not a game shortcut. Pick another.";
    if (kExperimentalBuild && uses(g_controls.motionHotkey, g_settings.motionHotkey)) return L"That's the motion clarity shortcut. Pick another.";
    if (InGameKeysOn())
        for (size_t i = 0; i < std::size(kInGameKeys); ++i)
            if (uses(g_controls.inGameKeys[i], InGameKeyText(i))) return L"That's one of the in-game shortcuts. Pick another.";
    return nullptr;
}

bool CheckState(int id) {
    if (IsFlickerAppId(id)) return FlickerChecked(FlickerExeAt(id - kIdFlickerAppFirst));
    if (IsItemId(id)) return core::OsdShows(g_settings.overlayItems, static_cast<OsdItem>(id - kIdItemFirst));
    if (IsGroupAllId(id)) return GroupAllState(id - kIdGroupAllFirst) == 1;
    if (IsLatencyShowId(id)) { const int i = id - kIdLatencyShowFirst; return i == 0 ? g_settings.latencyShow == 0 : (g_settings.latencyShow & (1 << (i - 1))) != 0; }
    switch (id) {
    case kIdShowOverlay: return g_settings.overlayShown;
    case kIdCloseToTray: return g_settings.closeToTray;
    case kIdStartWithWindows: return g_startWithWindows;
    case kIdAboutAuto: return g_settings.autoUpdateCheck;
    case kIdPowerSound: return g_settings.powerSound;
    case kIdPowerOverlayAlert: return g_settings.powerOverlayAlert;
    case kIdPowerCapGuard: return g_settings.powerCapGuard;
    case kIdPowerClose: return g_settings.powerCloseGuard;
    case kIdCapNewGames: return g_settings.capNewGames;
    case kIdGpuCut: return g_settings.gpuCut;
    case kIdCompactRows: return g_settings.overlayLayout == 1 ? g_settings.compactTwo : g_settings.compactOne;
    case kIdOledShift: return g_settings.oledShift;
    case kIdLatencyInput: case kIdOverlayLatencyInput: return g_settings.latencyInput;
    case kIdCardsOnly: return g_settings.cardsOnly;
    case kIdBrandColors: return g_settings.brandColors;
    case kIdMotionCompare: return g_settings.motionCompare;
    case kIdHdrFixOn: return LimiterHasGame() && RuleFor(g_limiterExe).hdrFix;
    case kIdHdrFixBlack: return LimiterHasGame() && RuleFor(g_limiterExe).hdrBlackFloor;
    case kIdHdrFixTonemap: return LimiterHasGame() && RuleFor(g_limiterExe).hdrTonemap;
    case kIdHdrFixCompare: return g_hdrFixCompare;
    case kIdSdrHdrOn: return LimiterHasGame() && RuleFor(g_limiterExe).sdrHdr;
    case kIdSdrHdrLimit: return LimiterHasGame() && RuleFor(g_limiterExe).sdrHdrLimit;
    case kIdSdrHdrSrgb: return LimiterHasGame() && RuleFor(g_limiterExe).sdrHdrSrgb;
    case kIdExpOverlayBlock: return ExpOn(kExpOverlayOn);
    case kIdExpBgApps: return ExpOn(kExpBgAppsOn);
    case kIdHdrSwitch: return WindowsHdrOn();
    case kIdPresentLayered: return spikebuster::nvidia::PresentMethodChanged();
    case kIdExpMotion: return ExpOn(kExpMotionOn);
    case kIdAmdCap: return ExpOn(kExpAmdCap);
    case kIdInGameKeysOn: return ExpOn(core::kInGameKeysSetting);
    case kIdLoadCap: return LimiterHasGame() && RuleFor(g_limiterExe).loadCap;
    default: return false;
    }
}

// Check box drawn by the app, so its text follows the theme in dark mode too.
void PaintCheck(const DRAWITEMSTRUCT* draw) {
    const int id = static_cast<int>(draw->CtlID);
    const bool partial = IsGroupAllId(id) && GroupAllState(id - kIdGroupAllFirst) == 2;
    const bool checked = CheckState(id);
    // Soft-disabled (1.38): looks unavailable but keeps its tooltip, which says why.
    const bool unavailable = (draw->itemState & ODS_DISABLED) != 0 || IsSoftDisabled(id);
    const bool hovered = draw->hwndItem == g_hoverButton && !IsSoftDisabled(id);
    Fill(draw->hDC, draw->rcItem, PageBg());
    const int box = Ui(16);
    const int top = (draw->rcItem.top + draw->rcItem.bottom - box) / 2;
    RECT square{draw->rcItem.left + Ui(5), top, draw->rcItem.left + Ui(5) + box, top + box};
    // 1.58: a disabled box (ODS_DISABLED too, not only soft-disabled) is never filled.
    const auto look = core::CheckBoxLook(checked, partial, unavailable);
    const bool filled = look.filled;
    RoundFill(draw->hDC, square, filled ? AccentFill() : (hovered && !unavailable ? HoverBg() : PageBg()), filled ? AccentFill() : look.grayed ? DisabledColor() : BorderColor(), Ui(4));
    if (partial) {
        RECT dash{square.left + box / 4, square.top + box / 2 - std::max(1, Ui(1)), square.right - box / 4, square.top + box / 2 + std::max(1, Ui(1))};
        Fill(draw->hDC, dash, filled ? RGB(255, 255, 255) : DisabledColor());
    }
    if (checked) {
        HPEN pen = CreatePen(PS_SOLID, std::max(1, Ui(2)), filled ? RGB(255, 255, 255) : DisabledColor());
        HGDIOBJ old = SelectObject(draw->hDC, pen);
        const POINT tick[3]{{square.left + box * 22 / 100, square.top + box * 52 / 100},
                            {square.left + box * 42 / 100, square.top + box * 72 / 100},
                            {square.left + box * 78 / 100, square.top + box * 30 / 100}};
        Polyline(draw->hDC, tick, 3);
        SelectObject(draw->hDC, old); DeleteObject(pen);
    }
    std::array<wchar_t, 96> text{}; GetWindowTextW(draw->hwndItem, text.data(), static_cast<int>(text.size()));
    SetBkMode(draw->hDC, TRANSPARENT);
    SetTextColor(draw->hDC, unavailable ? DisabledColor() : TextColor());
    HGDIOBJ oldFont = IsGroupAllId(id) ? SelectObject(draw->hDC, g_boldFont) : nullptr;   // Group headers in semibold.
    RECT label = draw->rcItem; label.left = square.right + Ui(8);
    DrawTextW(draw->hDC, text.data(), -1, &label, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);
    if (oldFont) SelectObject(draw->hDC, oldFont);
    if ((draw->itemState & ODS_FOCUS) && !(draw->itemState & ODS_NOFOCUSRECT)) {
        RECT ring = square; InflateRect(&ring, Ui(3), Ui(3));
        Frame(draw->hDC, ring, AccentColor(), std::max(1, Ui(2)));
    }
}

// Settings section header: chevron and title; the whole row toggles the section.
void PaintSection(const DRAWITEMSTRUCT* draw, bool open) {
    const bool hovered = draw->hwndItem == g_hoverButton;
    Fill(draw->hDC, draw->rcItem, hovered ? HoverBg() : SurfaceBg());
    SetBkMode(draw->hDC, TRANSPARENT);
    SetTextColor(draw->hDC, MutedColor());
    RECT chevron = draw->rcItem; chevron.left += Ui(8); chevron.right = chevron.left + Ui(16);
    DrawTextW(draw->hDC, open ? L"▾" : L"▸", -1, &chevron, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
    std::array<wchar_t, 64> text{}; GetWindowTextW(draw->hwndItem, text.data(), static_cast<int>(text.size()));
    SetTextColor(draw->hDC, TextColor());
    HGDIOBJ old = SelectObject(draw->hDC, g_boldFont);
    RECT label = draw->rcItem; label.left = chevron.right + Ui(6); label.right -= Ui(8);
    DrawTextW(draw->hDC, text.data(), -1, &label, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);
    SelectObject(draw->hDC, old);
    if ((draw->itemState & ODS_FOCUS) && !(draw->itemState & ODS_NOFOCUSRECT)) FocusRing(draw->hDC, draw->rcItem);
}

// One cell of the 2x2 corner picker; the dot shows where the overlay goes.
void PaintCorner(const DRAWITEMSTRUCT* draw, int index) {
    const bool selected = static_cast<int>(g_settings.corner) == index;
    const bool hovered = draw->hwndItem == g_hoverButton;
    Fill(draw->hDC, draw->rcItem, PageBg());
    RoundFill(draw->hDC, draw->rcItem, selected ? AccentFill() : hovered ? HoverBg() : SurfaceBg(), selected ? AccentFill() : BorderColor(), Ui(4));
    const int dot = Ui(6), inset = Ui(4);
    RECT mark{};
    mark.left = (index == 0 || index == 2) ? draw->rcItem.left + inset : draw->rcItem.right - inset - dot;
    mark.top = (index == 0 || index == 1) ? draw->rcItem.top + inset : draw->rcItem.bottom - inset - dot;
    mark.right = mark.left + dot; mark.bottom = mark.top + dot;
    Fill(draw->hDC, mark, selected ? RGB(255, 255, 255) : MutedColor());
    if ((draw->itemState & ODS_FOCUS) && !(draw->itemState & ODS_NOFOCUSRECT))
        FocusRing(draw->hDC, draw->rcItem, selected ? RGB(255, 255, 255) : AccentColor(), 2);
}

// Combo boxes (1.22): the closed field as tall as a button row, list rows with room
// above and below the text (32 DIP at 9 pt), at every scaling.
int ComboFieldItemHeight() { return RowH() - Ui(4) - 2 * GetSystemMetricsForDpi(SM_CYFIXEDFRAME, g_windowDpi); }
int ComboListItemHeight() { return std::max(Ui(28), UiTextHeight() + Ui(12)); }

void PaintCombo(const DRAWITEMSTRUCT* draw) {
    const bool selected = (draw->itemState & ODS_SELECTED) != 0 && !(draw->itemState & ODS_COMBOBOXEDIT);
    const bool disabled = (draw->itemState & ODS_DISABLED) != 0;
    const COLORREF background = selected ? (g_settings.darkMode ? RGB(52, 58, 68) : GetSysColor(COLOR_HIGHLIGHT)) : (g_settings.darkMode ? RGB(30, 33, 39) : GetSysColor(COLOR_WINDOW));
    const COLORREF foreground = disabled ? DisabledColor() : g_settings.darkMode ? RGB(238, 241, 245) : (selected ? GetSysColor(COLOR_HIGHLIGHTTEXT) : GetSysColor(COLOR_WINDOWTEXT));
    Fill(draw->hDC, draw->rcItem, background);
    std::array<wchar_t, 128> text{};
    if (draw->itemID != static_cast<UINT>(-1)) SendMessageW(draw->hwndItem, CB_GETLBTEXT, draw->itemID, reinterpret_cast<LPARAM>(text.data()));
    SetBkMode(draw->hDC, TRANSPARENT); SetTextColor(draw->hDC, foreground);
    RECT content = draw->rcItem; content.left += Ui(10); content.right -= Ui(6);
    DrawTextW(draw->hDC, text.data(), -1, &content, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);
    if ((draw->itemState & ODS_FOCUS) && (draw->itemState & ODS_COMBOBOXEDIT) && !(draw->itemState & ODS_NOFOCUSRECT)) FocusRing(draw->hDC, draw->rcItem, CLR_INVALID, 0);
}

// An anti-aliased filled disc (1.76): 4 x 4 samples per pixel, blended over what is already drawn.
void FillDisc(HDC dc, double cx, double cy, double radius, COLORREF color) {
    const int x0 = static_cast<int>(std::floor(cx - radius)) - 1, x1 = static_cast<int>(std::ceil(cx + radius)) + 1;
    const int y0 = static_cast<int>(std::floor(cy - radius)) - 1, y1 = static_cast<int>(std::ceil(cy + radius)) + 1;
    for (int y = y0; y <= y1; ++y) {
        for (int x = x0; x <= x1; ++x) {
            int inside = 0;
            for (int sy = 0; sy < 4; ++sy)
                for (int sx = 0; sx < 4; ++sx) {
                    const double dx = x + (sx + 0.5) / 4 - cx, dy = y + (sy + 0.5) / 4 - cy;
                    if (dx * dx + dy * dy <= radius * radius) ++inside;
                }
            if (inside == 0) continue;
            const COLORREF back = GetPixel(dc, x, y);
            if (back == CLR_INVALID) continue;
            const int a = inside * 255 / 16;
            auto mix = [a](int f, int b) { return (f * a + b * (255 - a) + 127) / 255; };
            SetPixelV(dc, x, y, RGB(mix(GetRValue(color), GetRValue(back)), mix(GetGValue(color), GetGValue(back)), mix(GetBValue(color), GetBValue(back))));
        }
    }
}

// Sliders: a thin track filled up to the thumb, and a round thumb. Same in both themes.
LRESULT CustomDrawSlider(NMCUSTOMDRAW* draw) {
    if (draw->dwDrawStage == CDDS_PREPAINT) return CDRF_NOTIFYITEMDRAW;
    if (draw->dwDrawStage != CDDS_ITEMPREPAINT) return CDRF_DODEFAULT;
    HWND slider = draw->hdr.hwndFrom;
    const bool enabled = IsWindowEnabled(slider) != FALSE;
    if (draw->dwItemSpec == TBCD_TICS) return CDRF_SKIPDEFAULT;
    if (draw->dwItemSpec == TBCD_CHANNEL) {
        RECT client{}; GetClientRect(slider, &client);
        Fill(draw->hdc, client, PageBg());
        RECT thumb{}; SendMessageW(slider, TBM_GETTHUMBRECT, 0, reinterpret_cast<LPARAM>(&thumb));
        const int mid = (draw->rc.top + draw->rc.bottom) / 2;
        const int half = std::max(1, Ui(2));
        RECT track{draw->rc.left, mid - half, draw->rc.right, mid + half};
        Fill(draw->hdc, track, BorderColor());
        RECT done = track; done.right = std::clamp(static_cast<int>((thumb.left + thumb.right) / 2), static_cast<int>(track.left), static_cast<int>(track.right));
        if (enabled) Fill(draw->hdc, done, AccentColor());
        return CDRF_SKIPDEFAULT;
    }
    if (draw->dwItemSpec == TBCD_THUMB) {
        const RECT& r = draw->rc;
        const int size = std::min(Ui(20), static_cast<int>(std::min(r.right - r.left, r.bottom - r.top)) + Ui(4));   // 1.76: a 20 px handle around a 12 px accent center
        const double cx = (r.left + r.right) / 2.0, cy = (r.top + r.bottom) / 2.0;
        const bool focus = FocusVisible(slider);
        const int ring = std::max(1, Ui(focus ? 2 : 1));
        FillDisc(draw->hdc, cx, cy, size / 2.0, focus ? TextColor() : enabled ? BorderColor() : DisabledColor());
        FillDisc(draw->hdc, cx, cy, size / 2.0 - ring, SurfaceBg());
        FillDisc(draw->hdc, cx, cy, size * 0.3, enabled ? AccentColor() : DisabledColor());
        return CDRF_SKIPDEFAULT;
    }
    return CDRF_DODEFAULT;
}

LRESULT CALLBACK ButtonSubclassProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam,
    UINT_PTR, DWORD_PTR) {
    if (message == WM_MOUSEMOVE) {
        if (g_hoverButton != window) {
            if (g_hoverButton) InvalidateRect(g_hoverButton, nullptr, TRUE);
            g_hoverButton = window;
            TRACKMOUSEEVENT track{sizeof(track), TME_LEAVE, window, 0};
            TrackMouseEvent(&track);
            InvalidateRect(window, nullptr, TRUE);
        }
    } else if (message == WM_MOUSELEAVE) {
        if (g_hoverButton == window) g_hoverButton = nullptr;
        InvalidateRect(window, nullptr, TRUE);
    } else if (message == WM_ENABLE || message == WM_SETFOCUS || message == WM_KILLFOCUS) {
        InvalidateRect(window, nullptr, TRUE);
    } else if (message == BM_GETCHECK) {
        // Drawn check boxes keep their state in the settings, not the button: answer with what is drawn, so
        // screen readers and the UI test see the same thing as the user.
        const int id = GetDlgCtrlID(window);
        if (IsCheckId(id)) return CheckState(id) ? BST_CHECKED : BST_UNCHECKED;
    }
    return DefSubclassProc(window, message, wParam, lParam);
}

// Single-line edit fields draw their text at the top. Move the extra height into
// the non-client area, half above and half below, so the text sits in the middle.
LRESULT CALLBACK CenteredEditSubclassProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam, UINT_PTR, DWORD_PTR) {
    auto textHeight = [&] {
        HDC dc = GetDC(window);
        HGDIOBJ old = SelectObject(dc, reinterpret_cast<HFONT>(SendMessageW(window, WM_GETFONT, 0, 0)));
        TEXTMETRICW metrics{}; GetTextMetricsW(dc, &metrics);
        SelectObject(dc, old);
        ReleaseDC(window, dc);
        return static_cast<int>(metrics.tmHeight);
    };
    switch (message) {
    case WM_PAINT: {
        // Dark mode: Windows draws the placeholder ("Press keys") in a fixed dark gray that is
        // hard to read on the dark field, so the app draws it in its muted text color (1.30).
        wchar_t cue[64]{};
        if (!g_settings.darkMode || GetWindowTextLengthW(window) > 0 ||
            !SendMessageW(window, EM_GETCUEBANNER, reinterpret_cast<WPARAM>(cue), static_cast<LPARAM>(std::size(cue))) || !cue[0])
            return DefSubclassProc(window, message, wParam, lParam);
        PAINTSTRUCT paint{};
        HDC dc = BeginPaint(window, &paint);
        RECT client{}; GetClientRect(window, &client);
        HBRUSH brush = reinterpret_cast<HBRUSH>(SendMessageW(GetParent(window), WM_CTLCOLOREDIT, reinterpret_cast<WPARAM>(dc), reinterpret_cast<LPARAM>(window)));
        FillRect(dc, &client, brush ? brush : GetSysColorBrush(COLOR_WINDOW));
        const DWORD margins = static_cast<DWORD>(SendMessageW(window, EM_GETMARGINS, 0, 0));
        RECT text = client; text.left += LOWORD(margins); text.right -= HIWORD(margins);
        HGDIOBJ old = SelectObject(dc, reinterpret_cast<HFONT>(SendMessageW(window, WM_GETFONT, 0, 0)));
        SetBkMode(dc, TRANSPARENT);
        SetTextColor(dc, MutedColor());
        const LONG_PTR style = GetWindowLongPtrW(window, GWL_STYLE);
        DrawTextW(dc, cue, -1, &text, DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX | DT_END_ELLIPSIS | ((style & ES_RIGHT) ? DT_RIGHT : (style & ES_CENTER) ? DT_CENTER : DT_LEFT));
        SelectObject(dc, old);
        EndPaint(window, &paint);
        return 0;
    }
    case WM_NCCALCSIZE: {
        const LRESULT result = DefSubclassProc(window, message, wParam, lParam);
        RECT& client = wParam ? reinterpret_cast<NCCALCSIZE_PARAMS*>(lParam)->rgrc[0] : *reinterpret_cast<RECT*>(lParam);
        const int pad = std::max(0, (static_cast<int>(client.bottom - client.top) - textHeight()) / 2);
        client.top += pad;
        client.bottom -= pad;
        return result;
    }
    case WM_NCPAINT: {
        const LRESULT result = DefSubclassProc(window, message, wParam, lParam);
        RECT windowRect{}; GetWindowRect(window, &windowRect);
        RECT client{}; GetClientRect(window, &client);
        MapWindowPoints(window, nullptr, reinterpret_cast<POINT*>(&client), 2);
        OffsetRect(&client, -windowRect.left, -windowRect.top);
        OffsetRect(&windowRect, -windowRect.left, -windowRect.top);
        const int edge = GetSystemMetricsForDpi(SM_CXEDGE, GetDpiForWindow(window));
        InflateRect(&windowRect, -edge, -edge);
        HDC dc = GetWindowDC(window);
        HBRUSH brush = reinterpret_cast<HBRUSH>(SendMessageW(GetParent(window), WM_CTLCOLOREDIT, reinterpret_cast<WPARAM>(dc), reinterpret_cast<LPARAM>(window)));
        if (!brush) brush = GetSysColorBrush(COLOR_WINDOW);
        RECT top{windowRect.left, windowRect.top, windowRect.right, client.top};
        RECT bottom{windowRect.left, client.bottom, windowRect.right, windowRect.bottom};
        FillRect(dc, &top, brush);
        FillRect(dc, &bottom, brush);
        ReleaseDC(window, dc);
        return result;
    }
    case WM_SETFONT: {
        const LRESULT result = DefSubclassProc(window, message, wParam, lParam);
        SetWindowPos(window, nullptr, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);
        return result;
    }
    default:
        return DefSubclassProc(window, message, wParam, lParam);
    }
}

void CenterEditText(HWND field) {
    SetWindowSubclass(field, CenteredEditSubclassProc, 2, 0);
    SetWindowPos(field, nullptr, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);
}

// Shortcut fields: press the keys instead of typing them. Backspace or Delete clears.
void CommitHotkey(HWND field, const std::wstring& text);

LRESULT CALLBACK HotkeySubclassProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam, UINT_PTR, DWORD_PTR) {
    switch (message) {
    case WM_GETDLGCODE: {
        const auto* msg = reinterpret_cast<const MSG*>(lParam);
        if (msg && msg->message == WM_KEYDOWN && msg->wParam == VK_TAB) return DefSubclassProc(window, message, wParam, lParam);
        return DLGC_WANTALLKEYS;
    }
    case WM_KEYDOWN:
    case WM_SYSKEYDOWN: {
        const UINT key = static_cast<UINT>(wParam);
        if (key == VK_F4 && GetKeyState(VK_MENU) < 0) return DefSubclassProc(window, message, wParam, lParam);  // Alt+F4 still closes.
        if (key == VK_ESCAPE) {
            const int inGame = InGameKeyIndex(window);
            const std::wstring saved = inGame >= 0 ? InGameKeyText(static_cast<size_t>(inGame))
                                     : window == g_controls.reportHotkey ? g_settings.reportHotkey : window == g_controls.notGameHotkey ? g_settings.notGameHotkey :
                                       window == g_controls.motionHotkey ? g_settings.motionHotkey : g_settings.hotkey;
            SetWindowTextW(window, saved.c_str());
            SetFocus(GetParent(window));
            return 0;
        }
        const bool ctrl = GetKeyState(VK_CONTROL) < 0, alt = GetKeyState(VK_MENU) < 0, shift = GetKeyState(VK_SHIFT) < 0;
        const bool win = GetKeyState(VK_LWIN) < 0 || GetKeyState(VK_RWIN) < 0;
        if ((key == VK_BACK || key == VK_DELETE) && !ctrl && !alt && !shift && !win) { CommitHotkey(window, L""); return 0; }
        std::wstring name;
        if (key >= 'A' && key <= 'Z') name = std::wstring(1, static_cast<wchar_t>(key));
        else if (key >= '0' && key <= '9') name = std::wstring(1, static_cast<wchar_t>(key));
        else if (key >= VK_F1 && key <= VK_F24) name = L"F" + std::to_wstring(key - VK_F1 + 1);
        else if (key == VK_OEM_PLUS) name = L"Plus";     // 1.81
        else if (key == VK_OEM_MINUS) name = L"Minus";
        if (name.empty()) return 0;   // Modifiers alone, Esc, arrows: wait for a real key.
        // A bare key other than F13-F24 would take that key away from every game; Win+ keys belong to Windows.
        if ((!ctrl && !alt && !win && !(key >= VK_F13 && key <= VK_F24)) || win || key == VK_F12) { MessageBeep(MB_ICONWARNING); return 0; }
        std::wstring text;
        if (ctrl) text += L"Ctrl+";
        if (alt) text += L"Alt+";
        if (shift) text += L"Shift+";
        if (win) text += L"Win+";
        CommitHotkey(window, text + name);
        return 0;
    }
    case WM_CHAR:
    case WM_SYSCHAR:
    case WM_PASTE:
    case WM_CUT:
    case WM_CLEAR:
    case WM_UNDO:
    case WM_CONTEXTMENU:
        return 0;
    default:
        break;
    }
    return DefSubclassProc(window, message, wParam, lParam);
}

void ScrollPage(int tab, int position);
void CommitCapEdit(bool save);
void BeginCapEdit();
void SwitchToManualCap(int fps);

// Sliders and closed combo boxes: the wheel scrolls the page instead of changing
// the value under the pointer.
LRESULT CALLBACK WheelToPageSubclassProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam, UINT_PTR, DWORD_PTR isSlider) {
    const bool slider = isSlider != 0;
    if (message == WM_MOUSEWHEEL) {
        const bool dropped = !slider && SendMessageW(window, CB_GETDROPPEDSTATE, 0, 0);
        if (!dropped) return SendMessageW(GetParent(window), WM_MOUSEWHEEL, wParam, lParam);
    }
    if (!slider) return DefSubclassProc(window, message, wParam, lParam);
    if (message == WM_ERASEBKGND) return 1;   // The channel pass paints the whole control.
    if (window == g_controls.capSlider) {
        // Typing a number or pressing Enter (or F2) on the cap slider opens the number box.
        if (message == WM_GETDLGCODE) {
            const auto* msg = reinterpret_cast<const MSG*>(lParam);
            LRESULT code = DefSubclassProc(window, message, wParam, lParam) | DLGC_WANTCHARS;
            if (msg && msg->message == WM_KEYDOWN && msg->wParam == VK_RETURN) code |= DLGC_WANTMESSAGE;
            return code;
        }
        if (message == WM_KEYDOWN && (wParam == VK_F2 || wParam == VK_RETURN)) { BeginCapEdit(); return 0; }
        if (message == WM_CHAR && wParam >= L'0' && wParam <= L'9') {
            BeginCapEdit();
            if (IsWindowVisible(g_controls.capEdit)) SendMessageW(g_controls.capEdit, WM_CHAR, wParam, lParam);
            return 0;
        }
        if (message == WM_CHAR && wParam == VK_RETURN) return 0;   // No beep.
    }
    // The round thumb is wider than the area the trackbar repaints when it moves,
    // which left "( )" marks behind. Repaint the whole slider after any mouse or
    // key input. Only input messages are checked: asking the slider for its
    // position from here for every message would call this procedure again.
    const bool input = (message >= WM_KEYFIRST && message <= WM_KEYLAST) || (message >= WM_MOUSEFIRST && message <= WM_MOUSELAST)
        || message == WM_SETFOCUS || message == WM_KILLFOCUS || message == WM_CAPTURECHANGED;
    const LRESULT result = DefSubclassProc(window, message, wParam, lParam);
    if (input && message != WM_MOUSEMOVE) InvalidateRect(window, nullptr, FALSE);
    else if (message == WM_MOUSEMOVE && GetCapture() == window) InvalidateRect(window, nullptr, FALSE);
    else if (message == TBM_SETPOS) InvalidateRect(window, nullptr, FALSE);
    return result;
}

void PaintGroupDragGap(HDC dc);
void GroupAnimTick();
constexpr UINT_PTR kGroupAnimTimerId = 77;

LRESULT CALLBACK PageSubclassProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam, UINT_PTR, DWORD_PTR tabData) {
    const int tab = static_cast<int>(tabData);
    if (message == WM_LBUTTONDOWN) CommitCapEdit(true);   // Clicking elsewhere saves a typed cap.
    if (message == WM_VSCROLL && !lParam) {
        SCROLLINFO info{sizeof(info), SIF_ALL}; GetScrollInfo(window, SB_VERT, &info);
        int next = info.nPos;
        switch (LOWORD(wParam)) {
        case SB_LINEUP: next -= Ui(28); break;
        case SB_LINEDOWN: next += Ui(28); break;
        case SB_PAGEUP: next -= static_cast<int>(info.nPage); break;
        case SB_PAGEDOWN: next += static_cast<int>(info.nPage); break;
        case SB_THUMBTRACK:
        case SB_THUMBPOSITION: next = info.nTrackPos; break;
        case SB_TOP: next = info.nMin; break;
        case SB_BOTTOM: next = info.nMax; break;
        default: break;
        }
        ScrollPage(tab, next);
        return 0;
    }
    if (message == WM_MOUSEWHEEL) {
        const int delta = static_cast<short>(HIWORD(wParam));
        ScrollPage(tab, g_scroll[static_cast<size_t>(tab)] - MulDiv(delta, Ui(28) * 3, WHEEL_DELTA));
        return 0;
    }
    if (message == WM_ERASEBKGND) {
        RECT rect{}; GetClientRect(window, &rect);
        FillRect(reinterpret_cast<HDC>(wParam), &rect, g_pageBrush);
        if (tab == kOverlayTab) PaintGroupDragGap(reinterpret_cast<HDC>(wParam));
        return 1;
    }
    if (message == WM_TIMER && wParam == kGroupAnimTimerId) { GroupAnimTick(); return 0; }
    if (message == WM_COMMAND || message == WM_NOTIFY || message == WM_DRAWITEM || message == WM_HSCROLL ||
        message == WM_MEASUREITEM || (message >= WM_CTLCOLORMSGBOX && message <= WM_CTLCOLORSTATIC))
        return SendMessageW(g_settingsWindow, message, wParam, lParam);
    return DefSubclassProc(window, message, wParam, lParam);
}

void ShowActiveTab() {
    LayoutSettingsControls(g_settingsWindow);   // First: moving controls that don't show costs little and draws nothing.
    for (int i = 0; i < kTabCount; ++i) {
        ShowWindow(g_controls.pages[static_cast<size_t>(i)], i == g_activeTab ? SW_SHOW : SW_HIDE);
        InvalidateRect(g_controls.tabs[static_cast<size_t>(i)], nullptr, TRUE);
    }
    UpdateAnalyzerRate();
}

// Settings > Detection: "Add app" under either list.
void BrowseListedProcess(bool allow) {
    std::array<wchar_t, 32768> path{};
    OPENFILENAMEW dialog{sizeof(dialog)};
    dialog.hwndOwner = g_settingsWindow; dialog.lpstrFilter = L"Applications (*.exe)\0*.exe\0All files (*.*)\0*.*\0\0";
    dialog.lpstrFile = path.data(); dialog.nMaxFile = static_cast<DWORD>(path.size());
    dialog.lpstrTitle = allow ? L"Always treat this app as a game" : L"Never treat this app as a game";
    dialog.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_DONTADDTORECENT;
    if (!GetOpenFileNameW(&dialog)) return;
    const auto executable = std::filesystem::path(path.data()).filename().wstring();
    HWND field = allow ? g_controls.allow : g_controls.exclusions;
    auto text = ControlText(field);
    const auto items = SplitList(text);
    if (std::find(items.begin(), items.end(), Lower(executable)) == items.end()) {
        while (!text.empty() && (std::iswspace(text.back()) || text.back() == L',')) text.pop_back();
        if (!text.empty()) text += L", ";
        text += executable;
        SetWindowTextW(field, text.c_str());
    }
    (allow ? g_settings.alwaysGames : g_settings.exclusions) = text;
    SaveSettings();
    if (g_monitoring) SampleForeground();
}

std::wstring ExclusionsHintText() {
    return L"Flatline stays off in these apps, plus " + std::to_wstring(core::BuiltInBlockCount()) +
           L" common ones and everything in the Windows folder. One per line.";
}

TASKDIALOGCONFIG BuiltInListDialog(std::wstring& content) {
    content = L"Skipped, plus every program in the Windows folder:\n\n" + core::BuiltInListText() +
              L"\nTo measure one anyway, add it under \u201CAlways treat as games\u201D.";
    TASKDIALOGCONFIG config{sizeof(config)};
    config.hwndParent = g_settingsWindow;
    config.dwFlags = TDF_ALLOW_DIALOG_CANCELLATION | TDF_POSITION_RELATIVE_TO_WINDOW;
    config.dwCommonButtons = TDCBF_CLOSE_BUTTON;
    config.pszWindowTitle = L"Flatline";
    config.pszMainInstruction = L"Apps Flatline always skips";
    config.pszContent = content.c_str();
    return config;
}

void ShowBuiltInList() {
    std::wstring content;
    const auto config = BuiltInListDialog(content);
    spikebuster::dialogs::ThemedTaskDialog(&config, nullptr, nullptr, nullptr);
}

// ---------------------------------------------------------------------------
// Analyzer (Phase 1): live frame-time graph, statistics, session log, CSV
// export and the built-in comparison with PresentMon's console tool.
// ---------------------------------------------------------------------------

std::string Utf8(const std::wstring& value) {
    if (value.empty()) return {};
    const int size = WideCharToMultiByte(CP_UTF8, 0, value.c_str(), static_cast<int>(value.size()), nullptr, 0, nullptr, nullptr);
    std::string out(static_cast<size_t>(std::max(0, size)), '\0');
    if (size > 0) WideCharToMultiByte(CP_UTF8, 0, value.c_str(), static_cast<int>(value.size()), out.data(), size, nullptr, nullptr);
    return out;
}

std::wstring Widen(const std::string& value) {
    if (value.empty()) return {};
    const int size = MultiByteToWideChar(CP_UTF8, 0, value.c_str(), static_cast<int>(value.size()), nullptr, 0);
    std::wstring out(static_cast<size_t>(std::max(0, size)), L'\0');
    if (size > 0) MultiByteToWideChar(CP_UTF8, 0, value.c_str(), static_cast<int>(value.size()), out.data(), size);
    return out;
}

std::string LocalTimeText() {
    SYSTEMTIME t{}; GetLocalTime(&t);
    char buffer[32]{};
    snprintf(buffer, sizeof(buffer), "%04u-%02u-%02u %02u:%02u:%02u", t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute, t.wSecond);
    return buffer;
}

std::wstring FileTimeStamp() {
    SYSTEMTIME t{}; GetLocalTime(&t);
    wchar_t buffer[32]{};
    swprintf_s(buffer, L"%04u%02u%02u-%02u%02u%02u", t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute, t.wSecond);
    return buffer;
}

std::wstring SafeFileName(std::wstring name) {
    for (auto& c : name) if (wcschr(L"<>:\"/\\|?*", c) || c < 32) c = L'_';
    return name.empty() ? L"game" : name;
}

std::filesystem::path SessionLogPath() { return DataFolder() / L"sessions.csv"; }

std::filesystem::path ExecutableFolder() {
    std::array<wchar_t, 32768> path{};
    const DWORD length = GetModuleFileNameW(nullptr, path.data(), static_cast<DWORD>(path.size()));
    if (!length || length >= path.size()) return L".";
    return std::filesystem::path(path.data()).parent_path();
}

core::AnalyzerConfig AnalyzerConfigFromSettings() {
    core::AnalyzerConfig config;
    config.vrrMinHz = g_settings.vrrMinHz;
    config.keepSessionStats = true;   // The Analyzer asks for them several times a second.
    return config;
}

void AppendSessionLog(const core::FrameStats& stats) {
    std::error_code ec;
    std::filesystem::create_directories(DataFolder(), ec);
    const auto path = SessionLogPath();
    bool needsHeader = true;
    if (std::filesystem::exists(path, ec)) {
        std::ifstream old(path, std::ios::binary);
        needsHeader = core::SessionLogNeedsHeader(old, core::SessionLogHeader());
    }
    std::ofstream file(path, std::ios::binary | std::ios::app);
    if (!file) return;
    if (needsHeader) file << core::SessionLogHeader();
    core::SessionInfo info{g_sessionStarted, Utf8(g_sessionProcess), g_sessionPid, g_analyzer.Truncated()};
    file << core::SessionLogRow(info, stats, g_frameGenHistory.Summary());
}

// ---------------------------------------------------------------------------
// Latency (1.19): PresentMon's per-frame latencies (core/latency.h), a live
// window for the Analyzer and the overlay, and a before/after comparison. When
// Phosphor filters the game, its status block says whether the filter is on, so
// frames go into "Filter off" and "Filter on" by themselves; otherwise the user
// records 10 seconds of each. Nothing here runs on a timer of its own: it all
// happens on the analyzer tick that already collects the frames.
// ---------------------------------------------------------------------------
struct LatencyState {
    core::LatencyWindow live;
    core::LatencySummary liveSummary;
    std::array<core::LatencyAccumulator, 2> sides;   // 0: before / filter off, 1: after / filter on.
    // Manual recording: side armed (-1 none), waits for the game in front, then runs 10 s of frames.
    int recording = -1;
    uint64_t recordEndQpc = 0;
    uint64_t lastQpc = 0;      // Newest frame counted in the recording.
    uint64_t qpcFrequency = 10'000'000;
    // Phosphor.
    spikebuster::phosphor::StatusReader phosphor;
    spikebuster::phosphor::Status phosphorStatus;
    int phosphorSide = -1;     // Side the last tick's frames went to.
    int settleTicks = 0;       // Ticks to skip after the filter was switched (frames in flight).
    int openTries = 0;         // Tries to open the block after Phosphor's module was seen.
    ULONGLONG nextTryAt = 0;
};
LatencyState g_latency;

const core::LatencySummary& LatencyLive() { return g_latency.liveSummary; }
bool g_latencyPreviewAuto = false;   // --osd-preview: show the Phosphor layout.
bool LatencyAuto() { return g_latency.phosphor.IsOpen() || g_latencyPreviewAuto; }

void ResetLatencyComparison() {
    for (auto& side : g_latency.sides) side.Reset();
    g_latency.recording = -1;
    g_latency.recordEndQpc = 0;
    g_latency.phosphorSide = -1;
    g_latency.settleTicks = 0;
}

void ResetLatencySession() {
    g_latency.live.Reset();
    g_latency.liveSummary = {};
    g_latency.phosphor.Close();
    g_latency.phosphorStatus = {};
    g_latencyOsdChoice = core::LatencyMetric::Count;
    g_latency.openTries = 0;
    g_latency.nextTryAt = 0;
    ResetLatencyComparison();
}

void ShowLatencyNotice(const std::wstring& text, ULONGLONG ms) {
    g_overlayNotice = text;
    g_overlayNoticeUntil = GetTickCount64() + ms;
}

// The analyzer tick's frames: live window, then the comparison.
void LatencyTick(const std::vector<core::LatencySample>& samples, uint64_t qpcFrequency, bool second) {
    auto& L = g_latency;
    if (qpcFrequency) { L.qpcFrequency = qpcFrequency; L.live.SetQpcFrequency(qpcFrequency); }
    for (const auto& sample : samples) L.live.Add(sample);
    L.liveSummary = L.live.Summary();

    // Phosphor's block appears at the game's first filtered present. Look for it
    // only after its module is in the game, once a second, for a minute at most.
    if (!L.phosphor.IsOpen() && g_sessionPid && g_overlays.pid == g_sessionPid && g_overlays.phosphor && second &&
        L.openTries < 60 && GetTickCount64() >= L.nextTryAt) {
        ++L.openTries;
        L.nextTryAt = GetTickCount64() + 1000;
        if (L.phosphor.Open(g_sessionPid)) ResetLatencyComparison();   // Switch to sorting by the filter's state.
    }
    if (L.phosphor.IsOpen()) {
        L.phosphorStatus = L.phosphor.Read();
        if (!L.phosphorStatus.valid) return;
        const int side = L.phosphorStatus.drawing ? 1 : 0;
        // The frames of the tick in which the filter was switched, and of the next
        // one, could be from either side: skip them.
        if (side != L.phosphorSide) { L.phosphorSide = side; L.settleTicks = 2; return; }
        if (L.settleTicks > 0) { --L.settleTicks; return; }
        for (const auto& sample : samples) L.sides[static_cast<size_t>(side)].Add(sample);
        if (side == 1 && !samples.empty() && L.phosphorStatus.gpuMs > 0) L.sides[1].AddFilterGpu(L.phosphorStatus.gpuMs);
        return;
    }
    if (L.recording < 0) return;
    auto& target = L.sides[static_cast<size_t>(L.recording)];
    for (const auto& sample : samples) {
        if (!g_gameForeground) break;   // Only frames played with the game in front.
        if (!L.recordEndQpc) {
            L.recordEndQpc = sample.qpc + static_cast<uint64_t>(core::kLatencyRecordSeconds * static_cast<double>(L.qpcFrequency));
            ShowLatencyNotice(std::wstring(L"Latency: recording ") + (L.recording ? L"after" : L"before") + L" for 10 s", 10000);
        }
        if (sample.qpc > L.recordEndQpc) {
            ShowLatencyNotice(std::wstring(L"Latency: ") + (L.recording ? L"after" : L"before") + L" recorded", 3000);
            L.recording = -1;
            L.recordEndQpc = 0;
            break;
        }
        target.Add(sample);
        L.lastQpc = sample.qpc;
    }
}

// Seconds left in a manual recording; 10 while it waits for the game.
int LatencyRecordSecondsLeft() {
    const auto& L = g_latency;
    if (L.recording < 0) return 0;
    if (!L.recordEndQpc || L.lastQpc >= L.recordEndQpc) return L.recordEndQpc ? 0 : static_cast<int>(core::kLatencyRecordSeconds);
    return static_cast<int>(std::ceil(static_cast<double>(L.recordEndQpc - L.lastQpc) / static_cast<double>(L.qpcFrequency)));
}

void StartLatencyRecording(int side) {
    if (LatencyAuto()) return;
    g_latency.sides[static_cast<size_t>(side)].Reset();
    g_latency.recording = side;
    g_latency.recordEndQpc = 0;
}

void SetLatencyInputTracking(bool on) {
    g_settings.latencyInput = on;
    spikebuster::SetPresentationEtwInputTracking(on);
    // Input values from before the change would mix two kinds of frames.
    g_latency.live.Reset();
    g_latency.liveSummary = {};
    ResetLatencyComparison();
}

// Report section.
std::wstring LatencyReport() {
    std::wstringstream out;
    const auto& L = g_latency;
    out << L"Input latency tracking: " << (g_settings.latencyInput ? L"on" : L"off") << L"\n";
    const bool autoMode = LatencyAuto();
    if (autoMode) out << L"Phosphor " << L.phosphorStatus.version << L" in the game, filter " << (L.phosphorStatus.drawing ? L"drawing" : L"off") << L"\n";
    const auto before = L.sides[0].Summary(), after = L.sides[1].Summary();
    const std::wstring a = autoMode ? L"filter off" : L"before", b = autoMode ? L"filter on" : L"after";
    for (int i = 0; i < core::kLatencyMetricCount; ++i) {
        const auto m = static_cast<core::LatencyMetric>(i);
        out << core::LatencyMetricName(m) << L": now " << core::FormatLatencyMs(L.liveSummary.Value(m))
            << L" · " << a << L" " << core::FormatLatencyMs(before.Value(m)) << L" · " << b << L" " << core::FormatLatencyMs(after.Value(m))
            << L" · change " << core::FormatLatencyDelta(before.Value(m), after.Value(m)) << L"\n";
    }
    out << L"Frames: " << a << L" " << before.frames << L" at " << FormatNumber(before.avgFps, 1) << L" fps · " << b << L" " << after.frames
        << L" at " << FormatNumber(after.avgFps, 1) << L" fps\n";
    if (after.filterReadings) out << L"Filter GPU time: " << FormatNumber(after.filterGpuMs, 2) << L" ms\n";
    const auto note = core::LatencyFairnessNote(before, after);
    if (!note.empty()) out << note << L"\n";
    return out.str();
}

core::TraceLoss g_traceLoss;   // 1.87: frame events Windows dropped in this session.

void EndSession() {
    if (g_sessionPid && g_analyzer.SessionSeconds() >= 5.0) AppendSessionLog(g_analyzer.Stats());
    g_analyzer = core::FrameAnalyzer(AnalyzerConfigFromSettings());
    g_liveStats = {};
    g_fastStats = {};
    g_sessionPid = 0;
    g_sessionProcess.clear();
    g_sessionStarted.clear();
    g_traceLoss = {};
    g_frameGenMeter.Reset();
    g_frameGen = {};
    g_frameGenHistory.Reset();
    ResetLatencySession();
}

void BeginSession(DWORD processId) {
    g_analyzer = core::FrameAnalyzer(AnalyzerConfigFromSettings());
    g_liveStats = {};
    g_fastStats = {};
    ResetLatencySession();
    g_sessionPid = processId;
    g_sessionProcess = (g_snapshot.valid && g_snapshot.processId == processId) ? g_snapshot.processName : ProcessName(processId);
    g_sessionStarted = LocalTimeText();
}

void AbortVerification(const std::wstring& reason) {
    if (!g_verifyProcess) return;
    TerminateProcess(g_verifyProcess, 1);
    CloseHandle(g_verifyProcess);
    g_verifyProcess = nullptr;
    g_analyzerMessage = reason;
}

std::filesystem::path FindVerificationCsv() {
    std::error_code ec;
    if (std::filesystem::exists(g_verifyCsv, ec)) return g_verifyCsv;
    // PresentMon may add a suffix to the file name; take the newest matching file.
    const auto stem = g_verifyCsv.stem().wstring();
    std::filesystem::path best;
    std::filesystem::file_time_type bestTime{};
    for (const auto& entry : std::filesystem::directory_iterator(g_verifyCsv.parent_path(), ec)) {
        const auto name = entry.path().filename().wstring();
        if (name.rfind(stem, 0) != 0 || entry.path().extension() != L".csv") continue;
        const auto time = entry.last_write_time(ec);
        if (best.empty() || time > bestTime) { best = entry.path(); bestTime = time; }
    }
    return best;
}

// A result box: a heading, short body text, file paths folded away under
// "See details", and an optional action button. Returns true when the action
// button was chosen.
bool ShowResultDialog(const wchar_t* title, const std::wstring& heading, const std::wstring& body,
    const std::wstring& details, const wchar_t* action, bool warning = false) {
    constexpr int kActionButton = 100;
    TASKDIALOG_BUTTON buttons[] = {{kActionButton, action ? action : L""}};
    TASKDIALOGCONFIG config{sizeof(config)};
    config.hwndParent = g_settingsWindow;
    config.dwFlags = TDF_ALLOW_DIALOG_CANCELLATION | TDF_POSITION_RELATIVE_TO_WINDOW;
    config.dwCommonButtons = TDCBF_CLOSE_BUTTON;
    config.pszWindowTitle = title;
    config.pszMainIcon = warning ? TD_WARNING_ICON : TD_INFORMATION_ICON;
    config.pszMainInstruction = heading.c_str();
    config.pszContent = body.c_str();
    if (!details.empty()) {
        config.pszExpandedInformation = details.c_str();
        config.pszExpandedControlText = L"Hide details";
        config.pszCollapsedControlText = L"See details";
    }
    if (action) { config.pButtons = buttons; config.cButtons = 1; config.nDefaultButton = kActionButton; }
    int pressed = 0;
    if (SUCCEEDED(spikebuster::dialogs::ThemedTaskDialog(&config, &pressed, nullptr, nullptr))) return pressed == kActionButton;
    spikebuster::dialogs::ThemedMessageBox(g_settingsWindow, (heading + L"\n\n" + body + (details.empty() ? L"" : L"\n\n" + details)).c_str(), title,
        MB_OK | (warning ? MB_ICONWARNING : MB_ICONINFORMATION));
    return false;
}

void ShowPendingVerificationReport() {
    if (!g_verifyReportPending) return;
    g_verifyReportPending = false;
    const size_t split = g_verifyReport.find(L'\n');
    std::wstring heading = split == std::wstring::npos ? g_verifyReport : g_verifyReport.substr(0, split);
    std::wstring body = split == std::wstring::npos ? L"" : g_verifyReport.substr(split + 1);
    const bool matched = heading.rfind(L"MATCH", 0) == 0;
    // The icon already says match or not; the file keeps the prefix.
    for (const wchar_t* prefix : {L"MATCH: ", L"DIFFERENT: "})
        if (heading.rfind(prefix, 0) == 0) heading = heading.substr(wcslen(prefix));
    std::wstring details = g_verifyDetails;
    if (body.rfind(L"Same ", 0) == 0) {
        const size_t end = body.find(L'\n');
        details = body.substr(0, end) + (details.empty() ? L"" : L"\n" + details);
        body = end == std::wstring::npos ? L"" : body.substr(end + 1);
    }
    if (ShowResultDialog(L"Flatline vs PresentMon", heading, body, details,
            g_verifyFolder.empty() ? nullptr : L"Open folder", !matched))
        ShellExecuteW(g_settingsWindow, L"open", g_verifyFolder.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
}

void FinishVerification(DWORD exitCode) {
    g_verifyDetails.clear();
    g_verifyFolder.clear();
    const auto csv = FindVerificationCsv();
    std::wstring report;
    bool matched = false;
    if (csv.empty()) {
        report = L"PresentMon finished (exit code " + std::to_wstring(exitCode) + L") but wrote no CSV file.\n\n"
            L"Make sure the game stayed open for the whole minute, then try again.";
    } else {
        std::ifstream file(csv, std::ios::binary);
        std::vector<core::FrameRecord> frames;
        std::string error;
        if (!core::ParsePresentMonCsv(file, frames, error)) {
            report = L"Could not read PresentMon's results: " + Widen(error);
        } else {
            const auto comparison = core::CompareWithPresentMon(g_analyzer, frames);
            matched = comparison.match;
            report = core::ComparisonReport(comparison);
        }
        const auto reportPath = std::filesystem::path(csv).replace_extension(L".txt");
        std::ofstream out(reportPath, std::ios::binary);
        out << Utf8(report) << "\r\n";
        g_verifyDetails = L"PresentMon data: " + csv.wstring() + L"\nThis report: " + reportPath.wstring();
        g_verifyFolder = csv.parent_path();
    }
    g_verifyReport = report;
    g_verifyReportPending = true;
    g_analyzerMessage = matched ? L"Verification finished: MATCH. Flatline agrees with PresentMon." :
        L"Verification finished. Open Flatline to see the result.";
    if (!g_gameForeground) ShowPendingVerificationReport();
}

void CheckVerification() {
    if (!g_verifyProcess) return;
    if (g_sessionPid != g_verifyPid) { AbortVerification(L"Verification stopped: the game changed or closed."); return; }
    const DWORD wait = WaitForSingleObject(g_verifyProcess, 0);
    const ULONGLONG elapsed = (GetTickCount64() - g_verifyStartTick) / 1000;
    if (wait == WAIT_TIMEOUT) {
        if (elapsed > 120) { AbortVerification(L"Verification stopped: PresentMon did not finish within two minutes."); return; }
        const ULONGLONG left = elapsed < 60 ? 60 - elapsed : 0;
        g_analyzerMessage = left ? L"Verifying against PresentMon: keep playing, " + std::to_wstring(left) + L" s left." :
            L"Verifying against PresentMon: comparing results…";
        return;
    }
    DWORD exitCode = 0;
    GetExitCodeProcess(g_verifyProcess, &exitCode);
    CloseHandle(g_verifyProcess);
    g_verifyProcess = nullptr;
    FinishVerification(exitCode);
}

void StartVerification() {
    if (g_verifyProcess) { spikebuster::dialogs::ThemedMessageBox(g_settingsWindow, L"A verification run is already in progress.", kAppName, MB_OK | MB_ICONINFORMATION); return; }
    if (!g_monitoring || !g_sessionPid || g_analyzer.Frames().empty()) {
        spikebuster::dialogs::ThemedMessageBox(g_settingsWindow, L"Play the game for a few seconds first, so Flatline is measuring it.", kAppName, MB_OK | MB_ICONINFORMATION);
        return;
    }
    std::error_code ec;
    std::filesystem::path presentMon = ExecutableFolder() / L"PresentMon.exe";
    if (!std::filesystem::exists(presentMon, ec)) {
        presentMon.clear();
        for (const auto& entry : std::filesystem::directory_iterator(ExecutableFolder(), ec)) {
            const auto name = Lower(entry.path().filename().wstring());
            if (name.rfind(L"presentmon", 0) == 0 && entry.path().extension() == L".exe") { presentMon = entry.path(); break; }
        }
    }
    if (presentMon.empty()) {
        spikebuster::dialogs::ThemedMessageBox(g_settingsWindow, L"PresentMon.exe was not found next to Flatline.exe.\n\nUnzip the whole download into one folder and start Flatline from there.",
            kAppName, MB_OK | MB_ICONWARNING);
        return;
    }
    const auto folder = DataFolder() / L"Verify";
    std::filesystem::create_directories(folder, ec);
    g_verifyCsv = folder / (L"presentmon-" + SafeFileName(g_sessionProcess) + L"-" + FileTimeStamp() + L".csv");
    std::wstring command = L"\"" + presentMon.wstring() + L"\" --process_id " + std::to_wstring(g_sessionPid) +
        L" --output_file \"" + g_verifyCsv.wstring() + L"\" --qpc_time --timed 60 --terminate_after_timed" +
        L" --no_console_stats --session_name FlatlineVerify --stop_existing_session";
    STARTUPINFOW startup{sizeof(startup)};
    PROCESS_INFORMATION process{};
    if (!CreateProcessW(nullptr, command.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr,
            folder.c_str(), &startup, &process)) {
        const DWORD error = GetLastError();
        spikebuster::dialogs::ThemedMessageBox(g_settingsWindow, (L"PresentMon could not be started (error " + std::to_wstring(error) + L").").c_str(), kAppName, MB_OK | MB_ICONERROR);
        return;
    }
    CloseHandle(process.hThread);
    g_verifyProcess = process.hProcess;
    g_verifyPid = g_sessionPid;
    g_verifyStartTick = GetTickCount64();
    g_analyzerMessage = L"Verifying against PresentMon: switch back to the game and keep playing for 60 seconds.";
    UpdateAnalyzerPage(false);
}

void ExportFramesCsv() {
    if (g_analyzer.Frames().empty()) {
        spikebuster::dialogs::ThemedMessageBox(g_settingsWindow, L"There are no frames to export yet. Play the game for a few seconds first.", kAppName, MB_OK | MB_ICONINFORMATION);
        return;
    }
    std::array<wchar_t, 32768> path{};
    const auto name = L"Flatline-" + SafeFileName(g_sessionProcess) + L"-" + FileTimeStamp() + L".csv";
    wcsncpy_s(path.data(), path.size(), name.c_str(), _TRUNCATE);
    OPENFILENAMEW dialog{sizeof(dialog)};
    dialog.hwndOwner = g_settingsWindow; dialog.lpstrFilter = L"CSV files (*.csv)\0*.csv\0All files (*.*)\0*.*\0\0";
    dialog.lpstrFile = path.data(); dialog.nMaxFile = static_cast<DWORD>(path.size());
    dialog.lpstrDefExt = L"csv"; dialog.lpstrTitle = L"Export frame times";
    dialog.Flags = OFN_OVERWRITEPROMPT | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
    if (!GetSaveFileNameW(&dialog)) return;
    std::ofstream file(std::filesystem::path(path.data()), std::ios::binary | std::ios::trunc);
    if (!file) { spikebuster::dialogs::ThemedMessageBox(g_settingsWindow, L"The file could not be created.", kAppName, MB_OK | MB_ICONERROR); return; }
    core::WriteFramesCsv(file, g_analyzer.Frames(), g_analyzer.QpcFrequency(), Utf8(g_sessionProcess), g_sessionPid, g_frameGenHistory.Samples());
    file.close();
    g_analyzerMessage = L"Exported " + std::to_wstring(g_analyzer.Frames().size()) + L" frames to " + std::wstring(path.data());
    UpdateAnalyzerPage(false);
}

void OpenSessionLogFolder() {
    std::error_code ec;
    std::filesystem::create_directories(DataFolder(), ec);
    const auto log = SessionLogPath();
    if (std::filesystem::exists(log, ec)) {
        const std::wstring args = L"/select,\"" + log.wstring() + L"\"";
        std::array<wchar_t, MAX_PATH> windows{};
        GetSystemWindowsDirectoryW(windows.data(), static_cast<UINT>(windows.size()));
        ShellExecuteW(g_settingsWindow, L"open", (std::filesystem::path(windows.data()) / L"explorer.exe").c_str(), args.c_str(), nullptr, SW_SHOWNORMAL);
    } else {
        ShellExecuteW(g_settingsWindow, L"open", DataFolder().c_str(), nullptr, nullptr, SW_SHOWNORMAL);
    }
}

// A combo box's choice, set only when it differs and never while its list is
// open: an open list's highlight follows the pointer, and setting it back on a
// timer made the highlight jump while the pointer was still (1.28).
void SetComboSelIfChanged(HWND combo, int index) {
    if (!combo || SendMessageW(combo, CB_GETDROPPEDSTATE, 0, 0)) return;
    if (static_cast<int>(SendMessageW(combo, CB_GETCURSEL, 0, 0)) != index) SendMessageW(combo, CB_SETCURSEL, static_cast<WPARAM>(index), 0);
}

void SetTextIfChanged(HWND control, const std::wstring& text) {
    if (!control) return;
    if (ControlText(control) != text) SetWindowTextW(control, text.c_str());
}

// 1.46: Windows draws the text of a disabled STATIC embossed (a light copy one pixel
// down and right, then the gray text over it), whatever WM_CTLCOLORSTATIC sets. On a
// dark page that looks like doubled, blurry text, most of all on a bright HDR desktop.
// So text labels are never disabled: they stay enabled and are only drawn in the
// dimmed color (ColorStatic). Every other control is enabled or disabled as usual.
constexpr wchar_t kDimmedProp[] = L"Flatline.Dimmed";

bool IsStaticControl(HWND control) {
    wchar_t name[16] = {};
    return control && GetClassNameW(control, name, 16) && _wcsicmp(name, L"Static") == 0;
}

// Whether a control is on: enabled and, for a label, not dimmed.
bool ControlEnabled(HWND control) {
    return control && IsWindowEnabled(control) && !GetPropW(control, kDimmedProp);
}

void EnableControl(HWND control, bool on) {
    if (!control || ControlEnabled(control) == on) return;
    if (IsStaticControl(control)) {
        if (!IsWindowEnabled(control)) EnableWindow(control, TRUE);
        if (on) RemovePropW(control, kDimmedProp);
        else SetPropW(control, kDimmedProp, reinterpret_cast<HANDLE>(1));
    } else {
        EnableWindow(control, on);
    }
    InvalidateRect(control, nullptr, FALSE);
}

void UpdateAnalyzerPage(bool includeSession) {
    if (!g_controls.analyzerStatus) return;
    std::wstring status;
    if (!g_monitoring) status = L"Monitoring is paused. Press Resume on the Overview tab.";
    else if (!g_sessionPid) status = L"Waiting for a game. Bring the game to the front.";
    else {
        status = L"Measuring " + g_sessionProcess + L" with PresentMon 2.6.1 timing.";
        if (g_analyzer.Truncated()) status += L" Oldest frames dropped to save memory.";
        if (g_traceLoss.Any()) status += L"\n" + core::TraceLossWarning(g_traceLoss);
    }
    if (!g_analyzerMessage.empty()) status = g_analyzerMessage;
    const bool relayout = ControlText(g_controls.analyzerStatus) != status;
    SetTextIfChanged(g_controls.analyzerStatus, status);
    if (includeSession) g_sessionStats = g_analyzer.Stats();
    InvalidateRect(g_controls.analyzerLive, nullptr, FALSE);
    if (g_controls.analyzerVerify) EnableWindow(g_controls.analyzerVerify, g_verifyProcess == nullptr);
    UpdateLatencyPage();
    if (relayout && g_activeTab == kAnalyzerTab && g_settingsWindow) LayoutSettingsControls(g_settingsWindow);
}

// The page is on screen: its tab is open and no game in front covers the window.
// Pages behind a game are not redrawn (1.22); their numbers catch up when seen.
bool AppShowing(int tab) {
    if (g_activeTab != tab || !g_settingsWindow || !IsWindowVisible(g_settingsWindow) || IsIconic(g_settingsWindow)) return false;
    if (!g_gameForeground || (GetWindowLongPtrW(g_settingsWindow, GWL_EXSTYLE) & WS_EX_TOPMOST)) return true;
    HWND game = GetForegroundWindow();
    RECT gameRect{}, appRect{};
    if (!game || game == g_settingsWindow || !GetWindowRect(game, &gameRect) || !GetWindowRect(g_settingsWindow, &appRect)) return true;
    const bool covered = gameRect.left <= appRect.left && gameRect.top <= appRect.top && gameRect.right >= appRect.right && gameRect.bottom >= appRect.bottom;
    return !covered;
}

// 10 ticks a second while there is a game, a preview or a live page to update;
// one a second otherwise, so Flatline sits near 0% CPU between games.
bool AnalyzerBusy() {
    // Fast ticks only while something shows live values; frames are still all
    // collected at one tick a second.
    const bool overlayLive = g_monitoring && g_gameForeground && g_settings.overlayShown && g_snapshot.valid;
    return overlayLive || g_verifyProcess || OverlayPreviewWanted() || (g_sessionPid && (AppShowing(kOverviewTab) || AppShowing(kAnalyzerTab)));   // Without a game (2.10) the pages have nothing that moves.
}

void UpdateAnalyzerRate() {
    if (!g_monitoring || !g_settingsWindow) return;
    const UINT want = AnalyzerBusy() ? kAnalyzerTickMs : 1000;
    if (want == g_analyzerIntervalMs) return;
    g_analyzerIntervalMs = want;
    SetTimer(g_settingsWindow, kAnalyzerTimer, want, nullptr);
}

// GAME RAM (1.22): the game's working set, the RAM it occupies now. One call a second,
// only while the row shows; the process handle is kept for the game session.
void ReadGameRam() {
    static HANDLE process = nullptr;
    static DWORD processPid = 0;
    const bool wanted = g_monitoring && g_sessionPid && g_settings.overlayShown && core::OsdShows(g_settings.overlayItems, OsdItem::GameRam);
    if (!wanted || processPid != g_sessionPid) {
        if (process) { CloseHandle(process); process = nullptr; }
        processPid = 0;
        g_gameRamGb = -1;
        if (!wanted) return;
    }
    if (!process) {
        process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, g_sessionPid);
        processPid = g_sessionPid;
        if (!process) return;
    }
    PROCESS_MEMORY_COUNTERS counters{};
    counters.cb = sizeof(counters);
    g_gameRamGb = K32GetProcessMemoryInfo(process, &counters, sizeof(counters)) ? static_cast<double>(counters.WorkingSetSize) / (1024.0 * 1024.0 * 1024.0) : -1;
}

// Motion clarity (1.60) shows the game's frames on Flatline's own swap chain in the
// game's process, one present per refresh; PresentMon sees those too. Flatline
// measures the game's own frames (core::DropOverlayPresents), and LFC/low-rate
// flicker isn't rated while the display runs at a fixed refresh under the strobing.
// 1.72: the game's frames go under that window, so their display timing isn't rated either.
void AddMeasuredFrames(DWORD processId, std::vector<core::FrameRecord> frames) {
    const auto live = spikebuster::pacer::Status();
    const bool motion = processId && processId == live.processId && live.state == spikebuster::pacer::HostState::Running &&
                        core::MotionPresenterShows(live.motionState) && live.motionOverlayChain != 0;
    // 1.75: and its present mode is reported apart from the game's.
    spikebuster::SetPresentationEtwOwnChain(motion ? live.motionOverlayChain : 0);
    if (motion) {
        core::DropOverlayPresents(frames, live.motionOverlayChain);
        core::MarkCoveredFrames(frames);   // 1.72: the game's frames weren't shown themselves.
    }
    for (const auto& frame : frames) {
        g_analyzer.Add(frame);
        g_frameGenMeter.AddPresent(frame.presentQpc, frame.swapChain);
    }
    g_analyzer.SetLowRateHz(motion ? 0.0 : core::AnalyzerConfig{}.lowRateHz);
}

// 2.02: what tells the game's own frames from generated ones, and Lossless Scaling's presents while it runs.
void WatchFrameGen(const spikebuster::EtwFrameBatch& batch) {
    DWORD lossless = 0;
    for (const auto& [pid, tool] : g_overlays.processes) if (tool == core::OverlayId::LosslessScaling) lossless = pid;
    g_frameGenMeter.SetQpcFrequency(batch.qpcFrequency);
    for (const auto& event : batch.frameGen) g_frameGenMeter.AddEvent(event);
    spikebuster::SetPresentationEtwCompanion(lossless);
}

void AnalyzerTick() {
    if (g_osdPreviewMode) return;   // --osd-preview: keep the sample session.
    auto batch = spikebuster::TakePresentationFrames();
    if (batch.processId != g_sessionPid) {
        if (g_verifyProcess) AbortVerification(L"Verification stopped: the game changed or closed.");
        EndSession();
        if (batch.processId) BeginSession(batch.processId);
    }
    if (batch.qpcFrequency) g_analyzer.SetQpcFrequency(batch.qpcFrequency);
    // LFC is rated with the driver's own doubling rule for this display (0: refresh unknown).
    g_analyzer.SetLfcModel(g_snapshot.valid && g_snapshot.processId == g_sessionPid ? GsyncDisplayHz() : 0, GsyncFrameSplit());
    g_traceLoss.Add(batch.loss);
    AddMeasuredFrames(batch.processId, batch.frames);
    WatchFrameGen(batch);
    NoteReflexMarkers(batch.processId, batch.reflexMarkers);
    ++g_analyzerTicks;
    const bool slow = g_analyzerIntervalMs >= 1000;   // Nothing to watch: one tick a second does everything.
    const bool values = slow || g_analyzerTicks % kTicksPerValueUpdate == 0;
    const bool second = slow || g_analyzerTicks % kTicksPerSecond == 0;
    LatencyTick(batch.latency, batch.qpcFrequency, second);
    // FPS and frame time follow the last half second (5 updates a second); the
    // 10-second figures (1% low, flatness, flicker) twice a second.
    if (values) {
        g_fastStats = g_analyzer.RecentStats(kFastWindowSeconds);
        g_frameGen = core::OsdShows(g_settings.overlayItems, OsdItem::RealFps) ? g_frameGenMeter.Rates(FrameGenTools()) : core::FrameGenRates{};
    }
    if (slow || g_analyzerTicks % 5 == 0) g_liveStats = g_analyzer.RecentStats(kLiveWindowSeconds);
    // Not before the game's DLLs were looked at: until then nothing says whether frames can be told apart.
    if (second && g_overlays.pid == g_sessionPid) g_frameGenHistory.Add(g_frameGenMeter.NewestPresent(), g_frameGenMeter.Rates(FrameGenTools()), FrameGenTools());
    if (second) { LimiterTick(); HdrTick(); PowerGuardTick(); SampleCpuUse(); ReadGameRam(); }
    CheckVerification();
    if (g_verifyReportPending && !g_gameForeground) ShowPendingVerificationReport();
    // The overlay graph moves every 100 ms; text-only overlays with each value update.
    // Overlay updates (1.15) can thin that out: each redraw is a present the compositor
    // adds to the game's GPU work.
    if ((g_monitoring && g_gameForeground && g_settings.overlayShown) || OverlayPreviewWanted()) {
        const int every = core::OsdRateTicks(g_settings.overlayRate);
        const bool due = slow || every <= 1 ? (values || core::OsdShows(g_settings.overlayItems, OsdItem::Graph)) : g_analyzerTicks % every == 0;
        if (due) RenderOverlay();
    }
    if (AppShowing(kOverviewTab)) {
        InvalidateRect(g_controls.sparkline, nullptr, FALSE);
        if (values) InvalidateRect(g_controls.tiles, nullptr, FALSE);
    }
    if (AppShowing(kAnalyzerTab) && values) {
        InvalidateRect(g_controls.analyzerGraph, nullptr, FALSE);
        UpdateAnalyzerPage(second);
    }
    UpdateAnalyzerRate();
}

COLORREF FlickerRiskColor(core::FlickerRisk risk) {
    switch (risk) {
    case core::FlickerRisk::Low: return RGB(71, 201, 120);
    case core::FlickerRisk::Moderate: return RGB(245, 194, 66);
    case core::FlickerRisk::High: return RGB(239, 99, 99);
    default: return RGB(166, 174, 187);
    }
}

// The same colors, darkened for white backgrounds so they pass 4.5:1.
COLORREF FlickerRiskColorOnPage(core::FlickerRisk risk) {
    if (g_settings.darkMode) return FlickerRiskColor(risk);
    switch (risk) {
    case core::FlickerRisk::Low: return RGB(22, 128, 61);
    case core::FlickerRisk::Moderate: return RGB(146, 94, 0);
    case core::FlickerRisk::High: return RGB(196, 43, 43);
    default: return RGB(88, 94, 104);
    }
}

// ---------------------------------------------------------------------------
// Frame limiter (Layer A): the NVIDIA driver's own frame-rate cap in the
// game's profile. Off, NVIDIA recommended (Reflex: refresh - refresh^2/3600)
// or Manual, remembered per game. The driver reads the cap when the game
// starts, so it stays in the profile until the user turns it off.
// ---------------------------------------------------------------------------

namespace nv = spikebuster::nvidia;

std::filesystem::path LimiterRulesPath() { return DataFolder() / L"limiter.ini"; }
std::filesystem::path DriverBackupPath() { return DataFolder() / L"driver-backup.ini"; }

std::wstring ReadUtf8File(const std::filesystem::path& path) { return Widen(ReadBytes(path)); }

std::map<std::wstring, std::wstring> g_writtenProfiles;   // File name -> text last written, so unchanged games aren't rewritten.

// Per-game rules live in Profiles\Apps\<exe>.ini. The first 1.9 start moves
// them there from 1.8's limiter.ini.
void SaveGameRules();
void LoadGameRules() {
    std::error_code ec;
    const auto folder = AppProfilesFolder();
    {
        for (const auto& entry : std::filesystem::directory_iterator(folder, ec)) {
            if (!entry.is_regular_file(ec) || Lower(entry.path().extension().wstring()) != L".ini") continue;
            const auto text = ReadUtf8File(entry.path());
            std::wstring exe;
            core::GameRule rule;
            if (core::ReadAppProfile(text, exe, rule)) {
                g_gameRules.Set(exe, rule);
                g_writtenProfiles[entry.path().filename().wstring()] = text;
            }
        }
    }
    // 1.8's limiter.ini: moved once every game's profile is written, renamed after.
    if (!g_gameRules.All().empty() || !std::filesystem::exists(LimiterRulesPath(), ec)) return;
    std::wistringstream text(ReadUtf8File(LimiterRulesPath()));
    g_gameRules.Read(text);
    if (g_gameRules.All().empty()) return;
    SaveGameRules();
    bool allWritten = true;
    for (const auto& [exe, rule] : g_gameRules.All())
        allWritten = allWritten && std::filesystem::exists(folder / core::AppProfileFileName(exe), ec);
    if (allWritten) std::filesystem::rename(LimiterRulesPath(), LimiterRulesPath().wstring() + L".migrated", ec);
}

void SaveGameRules() {
    if (g_settingsFrozen) return;
    std::error_code ec;
    const auto folder = AppProfilesFolder();
    std::filesystem::create_directories(folder, ec);
    bool changed = false;
    for (const auto& [exe, rule] : g_gameRules.All()) {
        const auto name = core::AppProfileFileName(exe);
        const auto text = core::WriteAppProfile(exe, rule);
        auto& written = g_writtenProfiles[name];
        if (written == text) continue;
        if (core::WriteWholeFile(folder / name, Utf8(text))) { written = text; changed = true; }
    }
    if (changed) MirrorSettings();
}

bool LimiterHasGame() { return !g_limiterExe.empty(); }

bool g_sampleNvidiaPacing = false;   // --osd-preview: an NVIDIA card.
bool NvidiaDriverHere() { return g_sampleNvidiaPacing || nv::Driver().available; }

// The game's own pacing, or the app-wide one when it has none. NVIDIA without an NVIDIA driver is Low latency.
int EffectivePacing() {
    int pacing = g_settings.pacingPoint;
    if (LimiterHasGame()) {
        const int own = RuleFor(g_limiterExe).pacing;
        if (own >= 0) pacing = own;
    }
    return pacing == core::kPacingNvidia && !NvidiaDriverHere() ? core::kPacingLowLatency : pacing;
}
bool LimiterGameRunning() { return LimiterHasGame() && g_limiterPid != 0; }

// The game's saved rule; a game without one starts at NVIDIA recommended (or Off,
// if the user turned that off in Settings > Limiter).
core::GameRule RuleFor(const std::wstring& exe) {
    const auto& all = g_gameRules.All();
    if (all.count(core::LowerName(exe))) return g_gameRules.Get(exe);
    core::GameRule rule;
    rule.mode = g_settings.capNewGames ? core::LimiterMode::Recommended : core::LimiterMode::Off;
    return rule;
}

core::LimiterMode CurrentLimiterMode() {
    return LimiterHasGame() ? RuleFor(g_limiterExe).mode : core::LimiterMode::Off;
}

bool DriverUnavailable() {
    const auto driver = nv::Driver();
    return driver.checked && !driver.available;
}

// 1.93: an AMD or Intel card and no NVIDIA one.
bool OtherCard() { return g_otherGpu.vendor != core::OtherVendor::None; }
// The Experimental build's switches for AMD cards (EXPERIMENTAL.md, feature 4).
// A second open Flatline leaves them to the first, which holds the driver's old values.
bool g_firstCopy = true;
bool AmdSwitchesAvailable() { return kExperimentalBuild && g_firstCopy && g_otherGpu.vendor == core::OtherVendor::Amd; }
bool AmdCapOn();

int RecommendedFps() { return core::RecommendedCapFps(g_limiterMaxHz); }

// The cap the current mode asks for; 0 for Off or while the display is unknown.
int DesiredCapFps() {
    if (!LimiterHasGame()) return 0;
    const auto rule = RuleFor(g_limiterExe);
    switch (rule.mode) {
    case core::LimiterMode::Recommended: return RecommendedFps();
    case core::LimiterMode::Manual: return rule.manualFps > 0 ? std::clamp(rule.manualFps, 20, 500) : RecommendedFps();
    default: return 0;
    }
}

// The game's own limiter (1.21): does the game hold the target?
core::TargetWatch g_targetWatch;

void ResetLimiterState() {
    g_limiterRequestedFps = 0;
    g_limiterReadDone = false;
    g_driverCapFps = -1;
    g_dlssPresetOverride = -1;
    g_dlssProfile.clear();
    g_dlssRrPresetOverride = -1;
    g_dlssFgPresetOverride = -1;
    g_rtxHdr = -1;
    g_driverSync = {};
    g_dlssDriverMask = 0;
    g_driverCapTick = 0;
    g_limiterProfile.clear();
    g_limiterMessage.clear();
    g_limiterError = false;
    g_limiterNeedsRestart = false;
    g_limiterOverSince = 0;
    g_limiterRecentFps = 0;
    g_capPreviewFps = 0;
    g_targetWatch.Reset();
}

namespace pc = spikebuster::pacer;
bool LiveChosen();
bool UsingLive();
bool UsingGameLimiter();
bool LiveReady(const pc::HostStatus& status);
std::wstring LiveFallbackReason(const pc::HostStatus& status, std::wstring* shortText);
int LiveCapFps();
int LoadCapNow(const pc::HostStatus& live, int cap);
std::wstring LoadCapStatusText(const pc::HostStatus& live, int cap);
// Motion clarity (1.24; the Motion tab's code is further down).
bool MotionWantedNow();
bool HdrFixWantedNow();
bool SdrHdrWantedNow();
void ApplySdrHdrFor(const std::wstring& exe);
core::MotionMode MotionModeFor(const std::wstring& exe);
core::MotionMode MotionRuns(const std::wstring& exe);
pc::MotionRequest MotionRequestFor(const std::wstring& exe);
void ApplyMotion();
void SyncMotionDisplay();
void RestoreMotionDisplay();
bool SwitchMotionDisplay(DWORD pid, const std::wstring& exe);
void SwitchMotionDisplayAtStart(DWORD pid, const std::wstring& exe);
void MotionNoticeTick(const pc::HostStatus& live);
void MotionTick();
bool MotionPaces(const pc::HostStatus& live);
double MotionDisplayHz();
DWORD g_motionCheckedPid = 0;                // Game run checked for a driver cap left from its start.
bool g_motionDriverCapped = false;           // That run started with a driver cap below the refresh rate.

enum class LimiterTone { Neutral, Good, Busy, Bad };

LimiterTone CurrentLimiterTone() {
    const auto mode = CurrentLimiterMode();
    if (mode == core::LimiterMode::Off) return LimiterTone::Neutral;
    if (g_conflictCount) return LimiterTone::Busy;
    if (UsingGameLimiter()) {
        const auto fit = g_targetWatch.Fit();
        return fit == core::TargetFit::Holding ? LimiterTone::Good : fit == core::TargetFit::Above ? LimiterTone::Busy : LimiterTone::Neutral;
    }
    if (UsingLive()) {
        if (!LimiterGameRunning()) return LimiterTone::Neutral;
        return LiveReady(pc::Status()) ? LimiterTone::Good : LimiterTone::Busy;
    }
    if (OtherCard()) return g_amdCapFps > 0 ? LimiterTone::Good : AmdCapOn() && !LimiterGameRunning() ? LimiterTone::Neutral : LimiterTone::Bad;
    if (g_limiterError || DriverUnavailable()) return LimiterTone::Bad;
    if (g_limiterNeedsRestart || g_driverCapFps != DesiredCapFps()) return LimiterTone::Busy;
    return LimiterTone::Good;
}

COLORREF LimiterStateColor(bool onPage) {
    switch (CurrentLimiterTone()) {
    case LimiterTone::Good: return onPage ? FlickerRiskColorOnPage(core::FlickerRisk::Low) : FlickerRiskColor(core::FlickerRisk::Low);
    case LimiterTone::Busy: return onPage ? FlickerRiskColorOnPage(core::FlickerRisk::Moderate) : FlickerRiskColor(core::FlickerRisk::Moderate);
    case LimiterTone::Bad: return onPage ? FlickerRiskColorOnPage(core::FlickerRisk::High) : FlickerRiskColor(core::FlickerRisk::High);
    default: return onPage ? MutedColor() : kOsdLabel;
    }
}

// The overlay's CAP value; empty when the limiter is off for the game.
std::wstring LimiterCapLine() {
    const auto mode = CurrentLimiterMode();
    if (mode == core::LimiterMode::Off) return {};
    if (UsingGameLimiter()) {
        const int target = DesiredCapFps();
        if (target <= 0) return L"waiting for display";
        return std::to_wstring(target) + L" in game" + (g_targetWatch.Fit() == core::TargetFit::Above ? L" · above" : L"");
    }
    if (UsingLive()) {
        const int cap = LiveCapFps();
        if (cap <= 0) return L"waiting for display";
        const auto live = pc::Status();
        if (LiveReady(live) && LoadCapNow(live, cap) < cap) return core::LoadCapText(LoadCapNow(live, cap), cap);
        return LiveReady(live) ? std::to_wstring(cap) + (mode == core::LimiterMode::Recommended ? L" NVIDIA" : L" manual") : L"starting";
    }
    if (OtherCard()) return g_amdCapFps > 0 ? std::to_wstring(g_amdCapFps) + (mode == core::LimiterMode::Recommended ? L" NVIDIA" : L" manual") : L"no driver cap";
    if (DriverUnavailable()) return L"no NVIDIA driver";
    if (g_limiterError) return L"driver write failed";
    const int desired = DesiredCapFps();
    if (desired <= 0) return L"waiting for display";
    if (g_driverCapFps != desired) return L"saving " + std::to_wstring(desired);
    std::wstring line = std::to_wstring(desired) + (mode == core::LimiterMode::Recommended ? L" NVIDIA" : L" manual");
    if (g_limiterNeedsRestart) line += L" · restart game";
    return line;
}

void DriverStatusText(std::wstring& line, std::wstring& tip);

// Closes the conflicting tools Flatline may close (never Afterburner, Steam or
// Discord). Called from the Check overlays dialog's Close button.
void CloseConflictingTools() {
    std::wstring failed;
    for (const auto& tool : g_conflicts) {
        HANDLE process = OpenProcess(PROCESS_TERMINATE, FALSE, tool.pid);
        const bool ok = process && TerminateProcess(process, 0);
        if (process) CloseHandle(process);
        if (!ok && !tool.name.empty() && failed.find(tool.name) == std::wstring::npos) failed += (failed.empty() ? L"" : L", ") + tool.name;
    }
    if (!failed.empty()) spikebuster::dialogs::ThemedMessageBox(g_settingsWindow, (L"Couldn't close " + failed + L". Close it from its tray icon.").c_str(), L"Flatline", MB_OK | MB_ICONWARNING);
    Sleep(200);   // Let them exit before looking again.
    RefreshOverlaysNow();
    g_conflictNoticeUntil = 0;
    RenderOverlay();
    UpdateLimiterUi();
}

// "Check other apps": looks at everything again, then lists what it found with
// plain fixes. Only conflicts get a Close button, and only when closing works.
void ChooseOverlaysFromCheck();   // 1.48 Experimental.

void ShowOverlayCheck() {
    using core::OverlayKind;
    if (!g_overlays.pid || !g_snapshot.valid) {
        TASKDIALOGCONFIG config{sizeof(config)};
        config.hwndParent = g_settingsWindow;
        config.dwFlags = TDF_ALLOW_DIALOG_CANCELLATION | TDF_POSITION_RELATIVE_TO_WINDOW;
        config.pszWindowTitle = L"Flatline";
        config.pszMainIcon = TD_INFORMATION_ICON;
        config.pszMainInstruction = L"Start a game first";
        config.pszContent = L"Flatline checks the overlays and frame tools around the game you're playing.";
        config.dwCommonButtons = TDCBF_OK_BUTTON;
        spikebuster::dialogs::ThemedTaskDialog(&config, nullptr, nullptr, nullptr);
        return;
    }
    RefreshOverlaysNow();
    const auto& findings = g_overlays.findings;
    size_t conflicts = 0, delays = 0;
    for (const auto& f : findings) { conflicts += f.kind == OverlayKind::Conflict; delays += f.kind == OverlayKind::Latency; }
    const std::wstring game = g_snapshot.processName.empty() ? L"this game" : g_snapshot.processName;

    std::wstring heading;
    if (conflicts == 1) heading = g_conflictNames + L" is also limiting this game's frame rate";
    else if (conflicts) heading = std::to_wstring(conflicts) + L" other apps are also limiting this game's frame rate";
    else if (delays) heading = L"Nothing else is limiting the frame rate, but an overlay may add delay";
    else heading = L"Nothing else is limiting this game's frame rate";

    std::wstring content;
    auto section = [&](OverlayKind kind, const wchar_t* title) {
        std::wstring lines;
        for (const auto& f : findings) if (f.kind == kind) lines += L"\u2022 " + f.summary + L"\n";
        if (lines.empty()) return;
        if (!content.empty()) content += L"\n";
        content += std::wstring(title) + L"\n" + lines;
    };
    section(OverlayKind::Conflict, L"Needs fixing:");
    section(OverlayKind::Latency, L"Might add delay:");
    section(OverlayKind::Info, L"Fine to keep:");
    if (!g_overlays.modulesReadable) {
        if (!content.empty()) content += L"\n";
        content += L"Couldn't check what's loaded inside " + game + L": its anti-cheat blocks it. Apps running beside it were still checked.\n";
    }
    if (content.empty()) content = L"Nothing else is limiting, hooking or drawing over " + game + L".\n";
    while (!content.empty() && content.back() == L'\n') content.pop_back();

    std::wstring steps;
    for (const auto& f : findings) {
        if (f.steps.empty()) continue;   // Fine-to-keep items list their steps too (1.47).
        steps += (steps.empty() ? L"" : L"\n\n") + core::OverlayName(f.id) + L": " + f.steps;
    }

    std::wstring closeLabel;
    std::vector<std::wstring> closeNames;
    for (const auto& tool : g_conflicts)
        if (!tool.name.empty() && std::find(closeNames.begin(), closeNames.end(), tool.name) == closeNames.end()) closeNames.push_back(tool.name);
    for (size_t i = 0; i < closeNames.size(); ++i) closeLabel += (i == 0 ? L"Quit " : i + 1 == closeNames.size() ? L" and " : L", ") + closeNames[i];
    closeLabel += L" for me";
    constexpr int kCloseButton = 300, kDoneButton = 301, kBlockButton = 302;
    std::vector<TASKDIALOG_BUTTON> buttons;
    if (!closeNames.empty()) buttons.push_back({kCloseButton, closeLabel.c_str()});
    // 1.48 Experimental: an overlay Flatline can keep out of games.
    if (kExperimentalBuild && std::any_of(findings.begin(), findings.end(), [](const core::OverlayFinding& f) { return core::FindBlockable(f.id) != nullptr; }))
        buttons.push_back({kBlockButton, L"Choose overlays to block…"});
    buttons.push_back({kDoneButton, L"Done"});

    TASKDIALOGCONFIG config{sizeof(config)};
    config.hwndParent = g_settingsWindow;
    config.dwFlags = TDF_ALLOW_DIALOG_CANCELLATION | TDF_POSITION_RELATIVE_TO_WINDOW;
    // Steps open by themselves only when Flatline can't fix it with a button.
    if ((conflicts || delays) && closeNames.empty()) config.dwFlags |= TDF_EXPANDED_BY_DEFAULT;
    config.pszWindowTitle = L"Flatline";
    config.pszMainIcon = conflicts ? TD_WARNING_ICON : TD_INFORMATION_ICON;
    config.pszMainInstruction = heading.c_str();
    config.pszContent = content.c_str();
    if (!steps.empty()) {
        config.pszExpandedInformation = steps.c_str();
        config.pszExpandedControlText = L"Hide steps";
        config.pszCollapsedControlText = L"Show me how to fix it myself";
    }
    config.pButtons = buttons.data();
    config.cButtons = static_cast<UINT>(buttons.size());
    config.nDefaultButton = kDoneButton;
    int pressed = kDoneButton;
    if (FAILED(spikebuster::dialogs::ThemedTaskDialog(&config, &pressed, nullptr, nullptr))) return;
    if (pressed == kBlockButton) ChooseOverlaysFromCheck();
    else if (pressed == kCloseButton) CloseConflictingTools();
}

// The Overview's one-line status, and the longer tooltip behind it.

// Settings hint under GPU power. Numbers follow the chosen alert and shortcut.
std::wstring PowerHintText() {
    std::wstring text;
    if (g_settings.powerYellowW > 0 && g_settings.powerRedW > 0 && g_settings.powerRedW <= g_settings.powerYellowW)
        text += L"Yellow never shows: red is at or below it.\n";
    if (!Trim(g_settings.hotkey).empty()) text += g_settings.hotkey + L" cancels a lowered cap or a pending close.\n";
    text += (text.empty() ? L"" : L"\n") + std::wstring(L"For real protection, also set an 80% power limit in MSI Afterburner.");
    return text;
}

bool PowerWatchWanted() { return g_settings.powerAlertW > 0 && (g_snapshot.valid || LimiterGameRunning()); }

void PowerAlertSound() { if (g_settings.powerSound) MessageBeep(MB_ICONWARNING); }

// Asks the game's windows to close, so it can offer to save.
void CloseGameWindows(DWORD pid) {
    EnumWindows([](HWND window, LPARAM data) -> BOOL {
        DWORD owner = 0;
        GetWindowThreadProcessId(window, &owner);
        if (owner == static_cast<DWORD>(data) && IsWindowVisible(window) && !GetWindow(window, GW_OWNER)) PostMessageW(window, WM_CLOSE, 0, 0);
        return TRUE;
    }, static_cast<LPARAM>(pid));
}

// The overlay shortcut cancels a pending close or a lowered cap first. True when it did.
bool CancelPowerSafeguard() {
    if (g_power.closeAt) { g_power.closeCanceledPid = g_power.closePid; g_power.closeAt = 0; g_power.closePid = 0; RenderOverlay(); return true; }
    if (g_power.capPid) { g_power.capPid = 0; ApplyLiveCap(); RenderOverlay(); return true; }
    return false;
}

// Once a second: GPU power against the alert level (see PowerGuard).
void PowerGuardTick() {
    UpdateSensorRequest(g_monitoring && g_gameForeground && g_settings.overlayShown && g_snapshot.valid);
    auto& p = g_power;
    const ULONGLONG now = GetTickCount64();
    if (p.capPid && !IsProcessAlive(p.capPid)) p.capPid = 0;
    if (p.closePid && !IsProcessAlive(p.closePid)) { p.closePid = 0; p.closeAt = 0; }
    const int alert = g_settings.powerAlertW;
    const int amber = g_settings.powerYellowW, red = g_settings.powerRedW;
    if (alert <= 0) { p.alerting = false; p.alertUntil = 0; p.closeAt = 0; p.closePid = 0; p.aboveAlert = 0; }
    if (amber <= 0 && red <= 0 && p.level) { p.level = 0; RenderOverlay(); }
    const auto v = spikebuster::sensors::Latest();
    const bool fresh = v.tick && now - v.tick < 2500 && v.powerW >= 0;
    if (!fresh || (alert <= 0 && amber <= 0 && red <= 0)) return;
    const int w = static_cast<int>(std::lround(v.powerW));
    p.watts = w;
    // Color: yellow and red levels set independently; 3 readings to rise, 5 to fall (20 W under the level).
    const int target = red > 0 && w >= red ? 2 : amber > 0 && w >= amber ? 1 : 0;
    const int previous = p.level;
    const int levelW = p.level == 2 ? red : amber;
    if (target > p.level) { p.fallCount = 0; if (++p.riseCount >= 3) { p.level = target; p.riseCount = 0; } }
    else if (target < p.level && (levelW <= 0 || w < levelW - 20)) { p.riseCount = 0; if (++p.fallCount >= 5) { p.level = target; p.fallCount = 0; } }
    else { p.riseCount = 0; p.fallCount = 0; }
    if (alert <= 0) { if (p.level != previous) RenderOverlay(); return; }
    // Each step waits its own number of readings at or above the alert (one a second); the alert stays 10 s after it clears.
    p.aboveAlert = w >= alert ? p.aboveAlert + 1 : 0;
    p.belowRearm = w < alert - 20 ? p.belowRearm + 1 : 0;
    if (p.belowRearm >= 30) p.soundArmed = true;
    const bool wasAlerting = p.alerting;
    if (p.aboveAlert >= std::max(1, g_settings.powerAlertDelay)) {
        p.alerting = true;
        if (p.soundArmed && (!p.soundAt || now - p.soundAt >= 60000)) {   // Once per episode, at most once a minute.
            PowerAlertSound();
            p.soundAt = now;
            p.soundArmed = false;
        }
    } else if (p.alerting && w < alert) {
        p.alerting = false;
        p.alertUntil = now + 10000;
    }
    // Safeguards (off by default).
    if (g_settings.powerCapGuard && p.aboveAlert >= std::max(1, g_settings.powerCapDelay) && LimiterGameRunning() && p.capPid != g_limiterPid) {
        p.capPid = g_limiterPid;
        ApplyLiveCap();
    }
    const DWORD closing = core::PowerCloseTarget(g_snapshot.valid ? g_snapshot.processId : 0, LimiterGameRunning() ? g_limiterPid : 0, g_pinnedPid != 0);
    if (g_settings.powerCloseGuard && p.aboveAlert >= std::max(1, g_settings.powerCloseDelay) && closing && !p.closeAt && p.closeCanceledPid != closing) {
        p.closePid = closing;
        p.closeAt = now + static_cast<ULONGLONG>(std::max(0, g_settings.powerCountdown)) * 1000;
        PowerAlertSound();
    }
    if (p.closeAt && now >= p.closeAt) {
        CloseGameWindows(p.closePid);
        p.closeAt = 0;
        p.closeCanceledPid = p.closePid;   // Once per run: the game may be asking to save.
        p.closePid = 0;
    }
    if (p.level != previous || p.alerting != wasAlerting || p.closeAt || p.alertUntil > now - 1000) RenderOverlay();
}

core::LimiterEngine ChosenEngine();

// The game's own limiter (1.21): Flatline sets no cap; the line says what to set
// in the game and whether the game holds it.
void GameLimiterStatusText(std::wstring& line, std::wstring& tip) {
    const int target = DesiredCapFps();
    if (target <= 0) { line = L"Waiting for the display's refresh rate"; tip = L"Bring the game to the front."; return; }
    const auto fps = std::to_wstring(target);
    const std::wstring set = L"Set " + fps + L" fps in game";
    tip = L"Set the game's own frame limit to " + fps + L" fps or just below. Flatline checks that it holds.";
    if (ChosenEngine() == core::LimiterEngine::Live) {
        const auto live = pc::Status();
        tip = (live.antiCheat.empty() ? std::wstring(L"Anti-cheat") : live.antiCheat) + L" found, so Flatline's own limiter can't run.\n" + tip + L"\nClick for options.";
    }
    if (!LimiterGameRunning()) { line = set + L" · when the game runs"; return; }
    switch (g_targetWatch.Fit()) {
    case core::TargetFit::Holding: line = set + L" · holding"; break;
    case core::TargetFit::Above:
        line = set + (g_limiterRecentFps > 0 ? L" · at " + std::to_wstring(static_cast<int>(std::lround(g_limiterRecentFps))) + L", above" : std::wstring(L" · above"));
        tip += L"\nThe game runs above it: check its frame limit.";
        break;
    case core::TargetFit::Below:
        line = set + L" · below target";
        tip += L"\nThe game runs below it, so the limit isn't what holds it back.";
        break;
    default: line = set; break;
    }
}

void LimiterStatusText(std::wstring& line, std::wstring& tip) {
    if (!g_reportMessage.empty() && GetTickCount64() < g_reportMessageUntil) { line = g_reportMessage; tip = line; return; }
    if (!LimiterHasGame()) {
        line = L"Start a game to set its frame cap";
        tip = L"Remembered per game";
        return;
    }
    const auto mode = CurrentLimiterMode();
    if (mode == core::LimiterMode::Off) {
        line = ChosenEngine() != core::LimiterEngine::Driver ? L"Off · drag Cap to set your own" : OtherCard() ? L"Off" : L"Off · NVIDIA profile restored";
        tip = L"Remembered per game";
        if (!g_limiterMessage.empty()) tip = g_limiterMessage;
        return;
    }
    if (g_conflictCount) {
        line = L"⚠ Conflict: " + g_conflictShort + L" · click to fix";
        tip = g_conflictNames + (g_conflictCount == 1 ? L" also limits" : L" also limit") + L" the game's frames, making the cap uneven";
        return;
    }
    if (UsingGameLimiter()) { GameLimiterStatusText(line, tip); return; }
    if (LiveChosen()) {
        const auto live = pc::Status();
        std::wstring brief;
        const auto why = LiveFallbackReason(live, &brief);
        if (why.empty()) {
            const int cap = LiveCapFps();
            if (cap <= 0) { line = L"Waiting for the display's refresh rate"; tip = L"Bring the game to the front."; return; }
            const std::wstring fps = std::to_wstring(cap) + L" fps";
            if (!LimiterGameRunning()) {
                line = L"Flatline · " + fps + L" when the game runs";
                tip = L"Starts with the game.";
                return;
            }
            if (!LiveReady(live)) {
                line = L"Starting Flatline's limiter…";
                tip = L"Checking for anti-cheat.";
                return;
            }
            const int now = LoadCapNow(live, cap);   // 1.90: lower than the cap in a heavy scene.
            line = L"Flatline · " + (now < cap ? core::LoadCapText(now, cap) + L" · cap lowered" : fps);
            if (!live.antiCheat.empty()) line += L" · AC override";
            tip = L"Flatline paces this game itself";
            if (!live.lastHook.empty()) tip += L" (" + live.lastHook + L")";
            const bool lowLatency = EffectivePacing() != core::kPacingSmooth;
            tip += lowLatency ? L", low-latency pacing." : L", smooth pacing.";
            if (live.lateFrames) tip += L" Late frames so far: " + std::to_wstring(live.lateFrames) + L".";
            const bool cutting = lowLatency && live.gpuCutState == core::GpuCutState::Cutting;
            const bool driverPaces = lowLatency && live.driverPacingState == core::DriverPacingState::Active;
            if (driverPaces) line += L" · NVIDIA driver paces";
            if (lowLatency) if (const wchar_t* driver = core::DriverPacingText(live.driverPacingState)) tip += std::wstring(L"\n") + driver;
            if (cutting) {
                // 1.39: the GPU is the bottleneck and frames start just in time (core/low_latency.h).
                line += L" · GPU maxed out, lag cut";
                tip += L"\nThe GPU is maxed out, so each frame starts just in time";
                if (live.gpuFrameUs > 0) tip += L" (GPU " + FormatNumber(live.gpuFrameUs / 1000.0, 1) + L" ms per frame)";
                tip += L".";
            } else if (g_limiterRecentFps > 0 && g_limiterRecentFps < now - 3 && live.antiCheat.empty()) {
                line += L" · game below cap";
                tip += L" The game runs below the cap.";
            }
            if (lowLatency && !cutting && !driverPaces) {
                if (g_settings.gpuCut && CurrentReflex() == core::ReflexSupport::Yes)
                    tip += L"\nThis game has NVIDIA Reflex: turn it on in the game for the lowest lag.";
                else if (!g_settings.gpuCut)
                    tip += L"\nCut extra lag when the GPU is maxed out is off (Settings > Limiter).";
                else if (live.gpuCutState == core::GpuCutState::NoFence)
                    tip += L"\nCutting extra lag when the GPU is maxed out needs DirectX 11 or 12.";
            }
            if (const auto loadCap = LoadCapStatusText(live, cap); !loadCap.empty()) tip += L"\n" + loadCap;
            if (!live.antiCheat.empty()) tip = live.antiCheat + L" found. You chose Flatline's limiter anyway. Click to change";
            return;
        }
        // The NVIDIA driver cap takes over; say why first.
        std::wstring driverLine, driverTip;
        DriverStatusText(driverLine, driverTip);
        if (live.state == pc::HostState::Blocked && !live.antiCheat.empty()) {
            line = (OtherCard() && g_amdCapFps <= 0 ? L"No cap · " : L"Driver cap · ") + live.antiCheat + L" found";
            tip = L"Anti-cheat found. Click for options";
            return;
        }
        if (OtherCard()) { line = driverLine; tip = why + L"\n" + driverTip; return; }
        line = L"Driver cap · " + brief;
        tip = why + L"\nFlatline uses the NVIDIA driver cap instead. " + driverTip;
        return;
    }
    DriverStatusText(line, tip);
}

// 1.93: the driver cap on an AMD card: Radeon Chill with both limits at the cap, for the whole card,
// while the capped game runs. The user's own Chill values are noted first and go back when it ends.
std::wstring g_amdCapError;
int g_amdCapRefused = 0;   // The cap the driver didn't take, so it isn't asked again every tick.

bool AmdCapOn() { return AmdSwitchesAvailable() && ExpOn(kExpAmdCap); }
bool UsingLive();
bool UsingGameLimiter();
bool AmdMotionPaces();

int AmdCapWanted() {
    if (!AmdCapOn() || !g_monitoring || !LimiterGameRunning() || CurrentLimiterMode() == core::LimiterMode::Off) return 0;
    return UsingLive() || UsingGameLimiter() || AmdMotionPaces() ? 0 : DesiredCapFps();
}

// Brings the driver in line; true when something changed.
bool SyncAmdCap() {
    const int wanted = AmdCapWanted();
    if (wanted == g_amdCapFps) {
        const bool stale = !g_amdCapError.empty();
        g_amdCapRefused = 0;
        g_amdCapError.clear();
        return stale;
    }
    if (wanted > 0) {
        if (wanted == g_amdCapRefused) return false;
        if (flatline::othergpu::SetCap(wanted, g_amdCapError)) { g_amdCapFps = wanted; g_amdCapRefused = 0; return true; }
        g_amdCapRefused = wanted;
    }
    if (g_amdCapFps > 0) {
        std::wstring error;
        if (!flatline::othergpu::RestoreCap(error) && g_amdCapError.empty()) g_amdCapError = error;   // Its note stays: tried again when Flatline closes and starts.
    }
    g_amdCapFps = 0;
    return true;
}

// What "Driver cap" means on this PC, after the words "Driver cap: ".
std::wstring DriverCapText() {
    if (!OtherCard()) return L"the NVIDIA driver holds the cap. Safe with anti-cheat.";
    if (AmdCapOn()) return L"Radeon Chill holds the cap (experimental).";
    if (AmdSwitchesAvailable()) return L"Radeon Chill can hold the cap (experimental), once turned on in the FreeSync tab.";
    return L"needs an NVIDIA card.";
}

void OtherCardCapText(std::wstring& line, std::wstring& tip) {
    if (!AmdSwitchesAvailable()) {
        line = L"No driver cap on this card";
        tip = L"Games with anti-cheat don't allow Flatline's own limiter: set the cap in the game";
        tip += g_otherGpu.vendor == core::OtherVendor::Amd ? L", or with Radeon Chill in AMD Software." : L".";
        return;
    }
    if (!AmdCapOn()) { line = L"Driver cap is off · see the FreeSync tab"; tip = L"The FreeSync tab lets Radeon Chill hold the cap (experimental)."; return; }
    if (!g_amdCapError.empty()) { line = L"Couldn't set the AMD cap"; tip = g_amdCapError; return; }
    const int desired = DesiredCapFps();
    if (desired <= 0) { line = L"Waiting for the display's refresh rate"; tip = L"Bring the game to the front."; return; }
    const std::wstring fps = L"Radeon Chill · " + std::to_wstring(desired) + L" fps";
    tip = L"Your own Chill setting comes back when the game closes.";
    if (g_amdCapFps != desired) { line = fps + L" when the game runs"; return; }
    line = fps;
    if (g_limiterRecentFps > desired * 1.03 + 1.0) { line += L" · game above cap"; tip += L" Restart the game if it stays above the cap."; }
}

void DriverStatusText(std::wstring& line, std::wstring& tip) {
    if (OtherCard()) { OtherCardCapText(line, tip); return; }
    const auto driver = nv::Driver();
    if (driver.checked && !driver.available) { line = L"No NVIDIA driver found"; tip = driver.error; return; }
    if (g_limiterError) { line = L"Couldn't write the NVIDIA profile"; tip = g_limiterMessage + L" Pick Off and then your mode again to retry."; return; }
    const int desired = DesiredCapFps();
    if (desired <= 0) { line = L"Waiting for the display's refresh rate"; tip = L"Bring the game to the front."; return; }
    if (g_driverCapFps != desired) { line = L"Saving " + std::to_wstring(desired) + L" fps to the NVIDIA profile…"; tip = line; return; }
    const std::wstring profile = g_limiterProfile.empty() ? L"" : L" (profile “" + g_limiterProfile + L"”)";
    if (!LimiterGameRunning()) {
        line = L"Saved · " + std::to_wstring(desired) + L" fps from the next game start";
        tip = L"Stays in the NVIDIA profile until you pick Off.";
        return;
    }
    if (g_limiterNeedsRestart) {
        line = L"Saved · restart the game to apply";
        tip = L"Restart the game once to apply the cap.";
        return;
    }
    line = L"Active · " + std::to_wstring(desired) + L" fps";
    tip = L"Stays in the NVIDIA profile until you pick Off.";
    if (g_limiterRecentFps > 0 && g_limiterRecentFps < desired - 3) {
        line += L" · game below cap";
        tip += L" The game runs below the cap.";
    }
}

core::LimiterEngine ChosenEngine() {
    const auto fallback = static_cast<core::LimiterEngine>(g_settings.defaultEngine);
    if (!LimiterHasGame()) return fallback;
    const auto engine = RuleFor(g_limiterExe).engine;
    return engine == core::LimiterEngine::Default ? fallback : engine;
}

bool LiveChosen() { return ChosenEngine() == core::LimiterEngine::Live; }

// 1.81: Flatline waits for the game's next swap chain (ReShade or Luma wraps
// them) while the game already shows frames: it made its swap chain before
// Flatline came, so only a restart brings it. While a game joined at start sets
// itself up, nothing renders yet, and that is not a miss.
bool DxgiJoinMissed(const pc::HostStatus& status) {
    return status.state == pc::HostState::Running && status.dxgiJoin == core::kDxgiJoinWaiting && status.presents == 0 && g_limiterRecentFps > 10;
}

// Why the live limiter can't run in this game (empty when it can). `shortText`
// gets a few words for the Overview line.
std::wstring LiveFallbackReason(const pc::HostStatus& status, std::wstring* shortText) {
    auto give = [&](const wchar_t* brief, const std::wstring& full) { if (shortText) *shortText = brief; return full; };
    if (!pc::DllAvailable()) return give(L"limiter file missing", L"FlatlinePacer.dll is missing from Flatline's folder.");
    if (status.state == pc::HostState::Blocked) return give(L"anti-cheat found", status.reason);   // Running with the override is not a fallback.
    if (status.state == pc::HostState::Failed) return give(L"Flatline limiter failed", status.reason);
    // 1.81: ReShade or another tool wraps the game's swap chains; the limiter waits for a new one (a restart).
    if (DxgiJoinMissed(status)) return give(L"restart the game", core::WrapperWaitText(status.dxgiWrapper));
    if (g_liveUnsupported) return give(L"API not supported", L"The game may draw with an older API, such as DirectDraw or Direct3D 8.");
    return {};
}

// Live is chosen and nothing stops it in this game.
bool UsingLive() { return LiveChosen() && LiveFallbackReason(pc::Status(), nullptr).empty(); }

// The game's own limiter: picked for this game, or Flatline's own is picked but
// anti-cheat stops it and Settings > Limiter says anti-cheat games use the game's.
bool UsingGameLimiter() {
    if (!LimiterHasGame()) return false;
    const auto engine = ChosenEngine();
    if (engine == core::LimiterEngine::Game) return true;
    if (engine != core::LimiterEngine::Live || g_settings.antiCheatEngine != static_cast<int>(core::LimiterEngine::Game)) return false;
    const auto live = pc::Status();
    return live.state == pc::HostState::Blocked && !live.antiCheat.empty();
}

bool LiveReady(const pc::HostStatus& status) { return status.state == pc::HostState::Running && status.pacerState == core::PacerState::Ready; }

void ResetLiveState() {
    g_liveDriverCleared = false;
    g_liveUnsupported = false;
    g_liveReadySince = 0;
    g_livePresentsAtReady = 0;
}

bool DriverHasFlatlineCap(const std::wstring& exe) {
    const auto name = core::LowerName(exe);
    for (const auto& game : nv::BackedUpGames()) if (core::LowerName(game) == name) return true;
    return false;
}

// The cap the live limiter should hold now: the slider while it moves, so a drag
// is visible in the game at once.
int LiveCapFps() {
    int fps = CurrentLimiterMode() == core::LimiterMode::Manual && g_capPreviewFps > 0 ? std::clamp(g_capPreviewFps, 20, 500) : DesiredCapFps();
    // GPU power safeguard: a lower cap for the rest of this game run.
    if (g_power.capPid && g_power.capPid == g_limiterPid) fps = fps > 0 ? std::min(fps, g_settings.powerCapFps) : g_settings.powerCapFps;
    return fps;
}

// Low latency's GPU lag cut (1.39): on unless turned off in Settings > Limiter,
// or the game has NVIDIA Reflex of its own (that one is better: turn it on in the game).
bool GpuCutWanted() { return g_settings.gpuCut && CurrentReflex() != core::ReflexSupport::Yes; }
// The cap Flatline's live limiter applies now (0: none).
int LiveCapNow() {
    const bool on = UsingLive() && CurrentLimiterMode() != core::LimiterMode::Off && LimiterGameRunning();
    return on ? LiveCapFps() : 0;
}

// The limited game's own Reflex answer (1.91). CurrentReflex() follows the app in front, which can be
// another one when the game was picked by hand, so the last answer for this game is kept.
core::ReflexSupport LimitedGameReflex() {
    static DWORD pid = 0;
    static core::ReflexSupport known = core::ReflexSupport::Unknown;
    if (pid != g_limiterPid) { pid = g_limiterPid; known = core::ReflexSupport::Unknown; }
    if (pid && g_reflex.pid == pid) known = CurrentReflex();
    return known;
}

// 1.57: with NVIDIA pacing the driver paces the game (core/driver_pacing.h).
core::DriverPacingRequest DriverPacingWanted(int cap) {
    return core::DriverPacingFor(EffectivePacing(), cap, LimitedGameReflex());
}

// 2.11: whether NVIDIA can be picked in the Pacing row for this game.
bool NvidiaPacingPossible() {
    if (g_sampleNvidiaPacing) return true;
    const auto live = pc::Status();
    core::DriverPacingSituation s;
    if (LimiterGameRunning() && live.processId == g_limiterPid && live.state == pc::HostState::Running) {
        s.wow64 = live.wow64;
        s.presentApi = live.presentApi;
    }
    s.reflex = LimitedGameReflex();
    return core::DriverPacingPossible(s);
}

// 1.90, Experimental: why the cap never moves in this game although its box is checked.
core::LoadCapBlock LoadCapBlockNow(int cap) {
    static DWORD pid = 0;
    static unsigned version = 0;
    static bool frameGeneration = false;
    // Only from a list that is already read: the cache holds one process, and the app in front
    // may need it. A game's list is read when it comes to the front.
    if (pid != g_limiterPid) { pid = g_limiterPid; version = 0; frameGeneration = false; }
    if (g_modules.pid == pid && g_modules.version != version) {
        version = g_modules.version;
        frameGeneration = core::DetectUpscaler(g_modules.paths).frameGeneration;
    }
    core::LoadCapSituation s;
    s.antiCheat = !pc::Status().antiCheat.empty();
    s.gameReflex = CurrentReflex() == core::ReflexSupport::Yes;
    s.frameGeneration = frameGeneration;
    s.motionClarity = MotionWantedNow();
    s.driverPacing = DriverPacingWanted(cap) == core::DriverPacingRequest::On;
    s.capFps = cap;
    s.lowFps = RuleFor(g_limiterExe).loadCapLow;
    return core::LoadCapBlocked(s);
}

bool LoadCapChecked() { return kExperimentalBuild && LimiterHasGame() && RuleFor(g_limiterExe).loadCap; }

// The cap in force: the user's, or lower in a heavy scene. Not from the DLL's word alone: it
// says nothing new while something else paces the game (motion clarity, the NVIDIA driver).
int LoadCapNow(const pc::HostStatus& live, int cap) {
    if (!LoadCapChecked() || LoadCapBlockNow(cap) != core::LoadCapBlock::None) return cap;
    if (live.loadCapState != core::LoadCapState::Running || live.loadCapFps <= 0) return cap;
    return std::min(cap, static_cast<int>(std::lround(live.loadCapFps)));
}

// One line for the tooltip and the report; empty while the box is unchecked.
std::wstring LoadCapStatusText(const pc::HostStatus& live, int cap) {
    if (!LoadCapChecked()) return {};
    const auto block = LoadCapBlockNow(cap);
    if (block != core::LoadCapBlock::None) return core::LoadCapBlockText(block);
    if ((live.dllVersion && live.dllVersion < core::kLoadCapDll) || live.loadCapState == core::LoadCapState::LateLoad) return L"Restart the game to let the cap step down in heavy scenes.";
    if (live.loadCapState == core::LoadCapState::NoSignal) return core::LoadCapNoSignalText(live.dllVersion);
    if (LoadCapNow(live, cap) < cap) return L"Lower for now: frames weren't ready in time.";
    return L"Goes down to " + std::to_wstring(RuleFor(g_limiterExe).loadCapLow) + L" fps in heavy scenes.";
}

void ApplyGpuCut() {
    pc::SetGpuCut(GpuCutWanted());
    const int cap = LiveCapNow();
    pc::SetDriverPacing(DriverPacingWanted(cap));
    const bool lowers = LoadCapChecked() && cap > 0 && LoadCapBlockNow(cap) == core::LoadCapBlock::None;
    pc::SetLoadCap(lowers ? RuleFor(g_limiterExe).loadCapLow : 0);
}

void ApplyLiveCap() {
    pc::SetCap(LiveCapNow(), core::PointOf(EffectivePacing()), true);
    ApplyGpuCut();
}

// A game with a saved cap that runs without being in front (started in the
// background, or restarted while another window has focus): its cap applies as
// soon as it has its graphics loaded. Checked every 5 seconds, only while no
// game is being limited and caps are saved.
DWORD RunningCappedGame(std::wstring& exe) {
    static ULONGLONG checkedAt = 0;
    const ULONGLONG now = GetTickCount64();
    if (now - checkedAt < 5000) return 0;
    checkedAt = now;
    std::set<std::wstring> capped;
    for (const auto& [name, rule] : g_gameRules.All())
        if (rule.mode != core::LimiterMode::Off) capped.insert(core::LowerName(name));
    if (capped.empty()) return 0;
    DWORD found = 0;
    HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snapshot == INVALID_HANDLE_VALUE) return 0;
    PROCESSENTRY32W entry{};
    entry.dwSize = sizeof(entry);
    for (BOOL more = Process32FirstW(snapshot, &entry); more && !found; more = Process32NextW(snapshot, &entry)) {
        if (!capped.count(core::LowerName(entry.szExeFile))) continue;
        if (IsExcluded(entry.szExeFile)) continue;   // A rule saved for a desktop app before 1.20.
        // Not before its graphics are loaded: the in-game limiter hooks what is there.
        if (!core::HasGraphicsRuntime(pc::ModulePaths(entry.th32ProcessID))) continue;
        found = entry.th32ProcessID;
        exe = entry.szExeFile;
    }
    CloseHandle(snapshot);
    return found;
}

// ---------------------------------------------------------------------------
// Games with a motion clarity mode: Flatline loads into them as they start
// (1.25), before they set up their graphics. Vulkan needs it; for the other
// APIs it means motion clarity is on from the first frame.
// ---------------------------------------------------------------------------

bool AnyMotionRule() {
    for (const auto& [name, rule] : g_gameRules.All())
        if ((MotionRuns(name) != core::MotionMode::Off) || rule.hdrFix || rule.sdrHdr) return true;   // 1.42: HDR fixes join Vulkan games early too; 1.43: SDR to HDR before the swap chain.
        else if (core::JoinsLiveAtStart(rule, static_cast<core::LimiterEngine>(g_settings.defaultEngine))) return true;   // 1.81: swap chains wrapped (ReShade).
    return false;
}

void SyncGameStartWatch() {
    static ULONGLONG failedAt = 0;   // Windows refused (no administrator rights): try again a minute later.
    const bool want = g_monitoring && AnyMotionRule() && pc::DllAvailable();
    if (want && !flatline::gamestart::Running()) {
        if (failedAt && GetTickCount64() - failedAt < 60000) return;
        failedAt = flatline::gamestart::Start(g_settingsWindow, kGameStartMessage) ? 0 : GetTickCount64();
    } else if (!want && flatline::gamestart::Running()) {
        flatline::gamestart::Stop();
    }
}

// A program started (the watch's message). Cheap for anything that isn't a
// game with a motion mode: one name lookup.
void OnGameStart(DWORD pid) {
    if (!g_monitoring || !pid || pid == GetCurrentProcessId()) return;
    const std::wstring exe = ProcessName(pid);
    if (exe.empty() || IsExcluded(exe) || !pc::DllAvailable()) return;
    // 1.42: fixes for HDR games (Vulkan needs the DLL before the game's swap chain); 1.43: SDR to HDR, likewise.
    const bool hdrFix = RuleFor(exe).hdrFix || RuleFor(exe).sdrHdr;
    // 1.81: and the limiter, in games whose swap chains another tool wraps (ReShade, Luma).
    const bool liveAtStart = core::JoinsLiveAtStart(RuleFor(exe), static_cast<core::LimiterEngine>(g_settings.defaultEngine));
    if (MotionRuns(exe) == core::MotionMode::Off && !hdrFix && !liveAtStart) return;
    // One game at a time: leave a game the limiter is working in alone.
    const DWORD attached = pc::AttachedProcess();
    if (attached && attached != pid && IsProcessAlive(attached)) return;
    const auto request = MotionRequestFor(exe);
    if (request.mode == core::MotionMode::Off && !hdrFix && !liveAtStart) return;
    // 60 fps at 120 Hz: switch the display before the game sets up its own.
    if (request.mode != core::MotionMode::Off) SwitchMotionDisplayAtStart(pid, exe);
    pc::Attach(pid, RuleFor(exe).antiCheatOverride, &request);
    ApplySdrHdrFor(exe);   // Written as the DLL answers, before the game makes its swap chain.
}

// Once a second while monitoring: follow the game in front, keep its driver
// profile on the cap the user chose, or hand the cap to the live limiter.
void LimiterStep() {
    SyncGameStartWatch();
    SyncGameHotkeys(true);   // Also where no overlay render follows a change (monitoring paused).
    SyncMotionDisplay();   // A game Flatline switched the display for may have closed.
    // The limiter works on the app picked on the Overview, or else the focused game.
    if (g_pinnedPid && !IsProcessAlive(g_pinnedPid)) { g_pinnedPid = 0; g_pinnedExe.clear(); UpdateHeader(); }
    DWORD targetPid = g_pinnedPid ? g_pinnedPid : g_sessionPid;
    std::wstring targetExe = g_pinnedPid ? g_pinnedExe : g_sessionProcess;
    if (!targetPid && !(g_limiterPid && IsProcessAlive(g_limiterPid))) targetPid = RunningCappedGame(targetExe);
    if (targetPid && targetPid != g_limiterPid) {
        const std::wstring exe = targetExe;
        if (core::LowerName(exe) != core::LowerName(g_limiterExe)) {
            ResetLimiterState();
            g_limiterExe = exe;
            g_limiterMaxHz = 0;
        }
        // The previous game keeps its cap while it runs in the background (alt-tab).
        // A game Flatline joined as it started (OnGameStart) is kept as it is.
        if (pc::AttachedProcess() != targetPid) pc::Detach(g_limiterPid && IsProcessAlive(g_limiterPid));
        ResetLiveState();
        g_limiterPid = targetPid;
        g_driverCapTick = GetTickCount64();
        g_limiterNeedsRestart = false;
        g_limiterOverSince = 0;
        if (!g_limiterExe.empty()) nv::RequestRead(g_limiterExe, ProcessPath(g_limiterPid));
    } else if (!targetPid && g_limiterPid && !IsProcessAlive(g_limiterPid)) {
        if (pc::AttachedProcess() == g_limiterPid) pc::Detach();   // Not a game that is starting now.
        g_limiterPid = 0;   // The game closed; a driver cap stays in the profile.
        g_limiterNeedsRestart = false;
        g_limiterOverSince = 0;
        ResetLiveState();
    }
    if (g_snapshot.valid && g_snapshot.processId == g_limiterPid && g_snapshot.maxRefreshHz > 0) g_limiterMaxHz = g_snapshot.maxRefreshHz;
    // A picked app that isn't in front: use the display Flatline last measured.
    if (g_limiterMaxHz <= 0 && g_pinnedPid && g_snapshot.maxRefreshHz > 0) g_limiterMaxHz = g_snapshot.maxRefreshHz;
    if (!LimiterHasGame()) { UpdateLimiterUi(); return; }

    const ULONGLONG now = GetTickCount64();
    const int desired = DesiredCapFps();
    const auto mode = CurrentLimiterMode();
    g_limiterRecentFps = 0;
    if (LimiterGameRunning() && g_sessionPid == g_limiterPid) {
        const auto recent = g_analyzer.RecentStats(2.0);
        if (recent.presentIntervals >= 30) g_limiterRecentFps = recent.avgFps;
    }

    // Live limiter: load it into the game once the user wants a cap there.
    const bool liveChosen = LiveChosen();
    const bool acOverride = RuleFor(g_limiterExe).antiCheatOverride;
    // Motion clarity (1.24) loads it too, whatever cap method the game uses.
    const bool motionWanted = MotionWantedNow();
    // 1.42: and the fixes for HDR games.
    if (((liveChosen && mode != core::LimiterMode::Off) || motionWanted || HdrFixWantedNow() || SdrHdrWantedNow()) && LimiterGameRunning() && pc::DllAvailable()) pc::Attach(g_limiterPid, acOverride);
    ApplyMotion();
    SyncMotionDisplay();
    const auto live = pc::Status();
    // 1.83: sets fixed refresh for a game that starts with motion clarity on; undoes it where that is off (Stable
    // build). 2.01: only once the game was checked for anti-cheat, which keeps motion clarity out.
    static DWORD synced = 0;
    if (LimiterGameRunning() && synced != g_limiterPid &&
        (!motionWanted || (live.processId == g_limiterPid && live.state != pc::HostState::Idle && live.state != pc::HostState::Checking))) {
        synced = g_limiterPid;
        SyncMotionFixedRefresh(false);
    }
    // Tell the user once per game when anti-cheat is found.
    if (!live.antiCheat.empty() && live.processId == g_limiterPid && g_antiCheatAlerted.insert(core::LowerName(g_limiterExe)).second) {
        g_antiCheatNotice = acOverride ? L"Anti-cheat found · Flatline limiter on (override)"
                          : g_settings.antiCheatEngine == static_cast<int>(core::LimiterEngine::Game) ? L"Anti-cheat found · set the cap in the game"
                          : OtherCard() && !AmdCapOn() ? L"Anti-cheat found · no cap on this card"
                                                                                                     : L"Anti-cheat found · using driver cap";
        g_antiCheatNoticeUntil = now + 10000;
        RenderOverlay();
    }
    if (LiveReady(live)) {
        // Loaded and hooked, but no frame came through the hooks while the game
        // renders: it uses an API the limiter doesn't hook (DirectDraw, DirectX 8 or older).
        if (!g_liveReadySince) { g_liveReadySince = now; g_livePresentsAtReady = live.presents; }
        else if (!g_liveUnsupported && live.dxgiJoin != core::kDxgiJoinWaiting && live.presents == g_livePresentsAtReady && g_limiterRecentFps > 10 && now - g_liveReadySince >= 4000) g_liveUnsupported = true;
        // 1.81: a DirectX 10-12 game whose swap chains are wrapped (ReShade, Luma): join it as it starts from now on.
        const bool dxgiGame = live.presentApi == core::kMotionApiD3D10 || live.presentApi == core::kMotionApiD3D11 || live.presentApi == core::kMotionApiD3D12;
        const bool wrapped = DxgiJoinMissed(live) || (live.dxgiJoin == core::kDxgiJoinFound && dxgiGame);
        // 1.95: and a Vulkan game with the load-based cap, which has to see the game set up its graphics.
        const bool lateLoadCap = LoadCapChecked() && live.loadCapState == core::LoadCapState::LateLoad;
        if ((wrapped || lateLoadCap) && live.processId == g_limiterPid && !RuleFor(g_limiterExe).joinAtStart) {
            auto rule = RuleFor(g_limiterExe);
            rule.joinAtStart = true;
            g_gameRules.Set(g_limiterExe, rule);
            SaveGameRules();
        }
    }
    const bool useLive = liveChosen && LiveFallbackReason(live, nullptr).empty();
    ApplyLiveCap();
    MotionTick();
    MotionNoticeTick(live);   // Also when it can't run: that is when it matters most.
    if (motionWanted && MotionPaces(live)) {
        // Motion clarity sets the game's pace (each refresh is a present): a driver cap
        // below the refresh rate would hold it back. Flatline removes its own; the
        // driver only drops a cap when the game starts, so say once when that's needed.
        if (g_limiterReadDone && g_motionCheckedPid != g_limiterPid) {
            g_motionCheckedPid = g_limiterPid;
            g_motionDriverCapped = g_driverCapFps > 0 && g_driverCapFps < MotionDisplayHz() - 0.5;
        }
        if (g_limiterReadDone && g_driverCapFps > 0 && !g_liveDriverCleared && DriverHasFlatlineCap(g_limiterExe)) {
            nv::RequestRestore(g_limiterExe);
            g_limiterRequestedFps = 0;
        }
        g_liveDriverCleared = g_liveDriverCleared || (g_limiterReadDone && g_driverCapFps > 0);
        g_limiterOverSince = 0;
        g_limiterNeedsRestart = false;
        UpdateLimiterUi();
        return;
    }
    if (mode != core::LimiterMode::Off && UsingGameLimiter()) {
        // The game's own limiter: remove Flatline's driver cap so it can't hold the game
        // instead; picking another method sets it again.
        if (g_limiterReadDone && g_driverCapFps > 0 && !g_liveDriverCleared && DriverHasFlatlineCap(g_limiterExe)) {
            nv::RequestRestore(g_limiterExe);
            g_limiterRequestedFps = 0;
        }
        g_liveDriverCleared = g_liveDriverCleared || (g_limiterReadDone && g_driverCapFps > 0);
        g_limiterOverSince = 0;
        g_limiterNeedsRestart = false;
        g_targetWatch.Update(g_limiterRecentFps, desired, now);
        UpdateLimiterUi();
        return;
    }
    const bool liveRuns = LiveReady(live) && live.processId == g_limiterPid && live.presents > 0;
    static std::wstring neverRuns;   // The last game Flatline's limiter couldn't run in.
    const auto game = core::LowerName(g_limiterExe);
    if (LimiterGameRunning() && (live.state == pc::HostState::Blocked || g_liveUnsupported)) neverRuns = game;
    else if (liveRuns && neverRuns == game) neverRuns.clear();
    const auto capStep = core::StepForDriverCap(useLive, liveRuns, LimiterGameRunning(), neverRuns == game && !acOverride);
    if (capStep == core::DriverCapStep::Leave) {
        g_limiterOverSince = 0;
        g_limiterNeedsRestart = false;
        UpdateLimiterUi();
        return;
    }
    if (capStep == core::DriverCapStep::Remove) {
        // Remove Flatline's own driver cap so it can't hold the game below the live cap.
        if (g_limiterReadDone && g_driverCapFps > 0 && !g_liveDriverCleared && DriverHasFlatlineCap(g_limiterExe)) {
            nv::RequestRestore(g_limiterExe);
            g_limiterRequestedFps = 0;
        }
        g_liveDriverCleared = g_liveDriverCleared || (g_limiterReadDone && g_driverCapFps > 0);
        g_limiterOverSince = 0;
        g_limiterNeedsRestart = false;
        UpdateLimiterUi();
        return;
    }

    if (g_limiterReadDone && desired > 0 && desired != g_driverCapFps && desired != g_limiterRequestedFps && !DriverUnavailable() && !g_limiterError) {
        nv::RequestApply(g_limiterExe, desired);
        g_limiterRequestedFps = desired;
    }
    // The driver reads the cap when the game starts. Notice when frames still come
    // faster than the cap for a while, and say that a restart applies it.
    if (desired > 0 && g_driverCapFps == desired && g_limiterRecentFps > 0 && now - g_driverCapTick >= 3000) {
        if (g_limiterRecentFps > desired * 1.03 + 1.0) {
            if (!g_limiterOverSince) g_limiterOverSince = now;
            if (now - g_limiterOverSince >= 5000) g_limiterNeedsRestart = true;
        } else if (g_limiterRecentFps <= desired + 1.0) {
            g_limiterOverSince = 0;
            g_limiterNeedsRestart = false;
        }
    } else if (desired <= 0 || g_driverCapFps != desired) {
        g_limiterOverSince = 0;
        g_limiterNeedsRestart = false;
    }
    UpdateLimiterUi();
}

bool AmdMotionPaces() { return MotionWantedNow() && MotionPaces(pc::Status()); }   // Motion clarity sets the pace.

void LimiterTick() {
    LimiterStep();
    if (SyncAmdCap()) UpdateLimiterUi();
}

void HandleFlickerResult(const nv::DrsResult& r);
void HandlePresentResult(const nv::DrsResult& r);

void HandleDrsResults() {
    using Kind = nv::DrsResult::Kind;
    for (auto& r : nv::TakeResults()) {
        const bool current = !g_limiterExe.empty() && core::LowerName(r.exe) == core::LowerName(g_limiterExe);
        switch (r.kind) {
        case Kind::Apply:
            if (!current) break;
            if (r.ok) {
                g_driverCapFps = r.fps;
                g_driverCapTick = GetTickCount64();
                g_limiterProfile = r.profileName;
                g_limiterError = false;
                g_limiterMessage.clear();
                g_limiterNeedsRestart = false;
                g_limiterOverSince = 0;
            } else {
                g_limiterError = true;
                g_limiterMessage = r.message;
                g_limiterRequestedFps = 0;
            }
            break;
        case Kind::Restore:
            if (!current) break;
            g_limiterError = !r.ok;
            g_limiterMessage = r.ok ? L"" : r.message;
            g_limiterRequestedFps = 0;
            nv::RequestRead(g_limiterExe, ProcessPath(g_limiterPid));
            break;
        case Kind::RestoreAll:
            g_limiterError = !r.ok;
            g_limiterMessage = r.message;
            g_limiterRequestedFps = 0;
            if (!g_limiterExe.empty()) nv::RequestRead(g_limiterExe, ProcessPath(g_limiterPid));
            break;
        case Kind::FixedRefresh:
        case Kind::FixedRefreshAll:
            HandleFlickerResult(r);
            break;
        case Kind::PresentMethod:
            HandlePresentResult(r);
            break;
        case Kind::NgxState:
            if (r.pid != g_ngx.pid) break;
            g_ngx.read = r.ngxRead;
            g_ngx.srPreset = r.ngxSrPreset; g_ngx.rrPreset = r.ngxRrPreset; g_ngx.fgPreset = r.ngxFgPreset;
            g_ngx.driverMask = r.ngxDriverMask;
            g_ngx.createdMask = r.ngxCreatedMask;
            break;
        case Kind::Read:
            if (!current) break;
            g_limiterReadDone = true;
            if (r.ok) {
                g_driverCapFps = r.fps;
                g_dlssPresetOverride = r.dlssPresetOverride;
                g_dlssProfile = r.dlssProfile;
                g_dlssRrPresetOverride = r.dlssRrPresetOverride;
                g_dlssDriverMask = r.dlssDriverMask;
                g_dlssFgPresetOverride = r.dlssFgPresetOverride;
                g_rtxHdr = r.rtxHdr;
                g_driverSync.vsync = r.vsync; g_driverSync.vsyncFrom = r.vsyncFrom;
                g_driverSync.gsyncApp = r.gsyncApp; g_driverSync.gsyncAppFrom = r.gsyncAppFrom;
                if (g_gsyncAppPid != g_limiterPid) { g_gsyncAppPid = g_limiterPid; g_gsyncAppAtStart = r.gsyncApp; }
                g_driverSync.gsyncGlobal = r.gsyncGlobal; g_driverSync.gsyncGlobalFrom = r.gsyncGlobalFrom;
                if (!r.profileName.empty()) g_limiterProfile = r.profileName;
            } else {
                g_driverCapFps = 0;
            }
            break;
        }
    }
    if (g_monitoring) LimiterTick(); else UpdateLimiterUi();
    RenderOverlay();
}

void CommitCapEdit(bool save);

void SetLimiterMode(core::LimiterMode mode) {
    if (!LimiterHasGame()) return;
    if (mode != core::LimiterMode::Manual) CommitCapEdit(false);
    auto rule = RuleFor(g_limiterExe);
    if (rule.mode == mode) return;
    rule.mode = mode;
    if (mode == core::LimiterMode::Manual && rule.manualFps <= 0) rule.manualFps = RecommendedFps() > 0 ? RecommendedFps() : 120;
    g_gameRules.Set(g_limiterExe, rule);
    SaveGameRules();
    g_limiterError = false;
    g_limiterMessage.clear();
    g_limiterNeedsRestart = false;
    g_limiterOverSince = 0;
    g_capPreviewFps = 0;
    if (mode == core::LimiterMode::Off) {
        g_limiterRequestedFps = 0;
        nv::RequestRestore(g_limiterExe);
    }
    LimiterTick();
    RenderOverlay();
}

// One-time notice before the live limiter is used for the first time: at the first start, since games use it by default.
bool ConfirmLiveLimiter() {
    if (g_settings.liveConsent) return true;
    TASKDIALOG_BUTTON buttons[]{{IDOK, L"Use Flatline's limiter"}, {IDCANCEL, OtherCard() ? L"Don't use it" : L"Use the driver cap"}};
    TASKDIALOGCONFIG config{sizeof(config)};
    config.hwndParent = g_settingsWindow;
    config.dwFlags = TDF_ALLOW_DIALOG_CANCELLATION | TDF_POSITION_RELATIVE_TO_WINDOW;
    config.pszWindowTitle = L"Flatline";
    config.pszMainInstruction = L"Use Flatline's limiter for single-player games only";
    config.pszContent = L"It loads into the game, so changes apply at once. Some online games kick or ban players for that, so use it offline.\n\nWhere Flatline finds anti-cheat, it uses the driver cap or the game's own limiter instead.";
    config.pButtons = buttons; config.cButtons = 2;
    config.nDefaultButton = IDOK;
    int pressed = IDCANCEL;
    if (FAILED(spikebuster::dialogs::ThemedTaskDialog(&config, &pressed, nullptr, nullptr)) || pressed != IDOK) return false;
    g_settings.liveConsent = true;
    SaveSettings();
    return true;
}

// Apps with a normal window, for the Overview's app picker: pid, exe and title.
struct RunningApp { DWORD pid = 0; std::wstring exe, title; };

std::vector<RunningApp> RunningApps() {
    std::vector<RunningApp> apps;
    EnumWindows([](HWND window, LPARAM data) -> BOOL {
        auto& list = *reinterpret_cast<std::vector<RunningApp>*>(data);
        if (!IsWindowVisible(window) || GetWindow(window, GW_OWNER) || (GetWindowLongPtrW(window, GWL_EXSTYLE) & WS_EX_TOOLWINDOW)) return TRUE;
        BOOL cloaked = FALSE;
        if (SUCCEEDED(DwmGetWindowAttribute(window, DWMWA_CLOAKED, &cloaked, sizeof(cloaked))) && cloaked) return TRUE;
        DWORD pid = 0;
        GetWindowThreadProcessId(window, &pid);
        if (!pid || pid == GetCurrentProcessId()) return TRUE;
        for (const auto& app : list) if (app.pid == pid) return TRUE;
        wchar_t title[256]{};
        if (GetWindowTextW(window, title, static_cast<int>(std::size(title))) <= 0) return TRUE;
        const auto path = ProcessPath(pid);
        if (path.empty() || IsExcluded(path)) return TRUE;
        const auto exe = std::filesystem::path(path).filename().wstring();
        list.push_back({pid, exe, title});
        return TRUE;
    }, reinterpret_cast<LPARAM>(&apps));
    std::sort(apps.begin(), apps.end(), [](const RunningApp& a, const RunningApp& b) { return Lower(a.exe) < Lower(b.exe); });
    return apps;
}

// Click on the game name: pick which running app the limiter settings apply to.
void ShowAppPicker() {
    const auto apps = RunningApps();
    HMENU menu = CreatePopupMenu();
    AppendMenuW(menu, MF_STRING | MF_GRAYED, 0, L"Apply the limiter to:");
    AppendMenuW(menu, MF_STRING | (g_pinnedPid ? 0 : MF_CHECKED), 1, L"Automatic (the game you're playing)");
    if (!apps.empty()) AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    for (size_t i = 0; i < apps.size() && i < 40; ++i) {
        std::wstring title = apps[i].title;
        if (title.size() > 40) title = title.substr(0, 39) + L"…";
        std::wstring text = apps[i].exe + L"\t" + title;
        for (size_t at = text.find(L'&'); at != std::wstring::npos; at = text.find(L'&', at + 2)) text.insert(at, 1, L'&');   // No mnemonics.
        AppendMenuW(menu, MF_STRING | (apps[i].pid == g_pinnedPid ? MF_CHECKED : 0), 100 + i, text.c_str());
    }
    RECT r{}; GetWindowRect(g_controls.gameName, &r);
    const UINT flags = TPM_RETURNCMD | TPM_LEFTALIGN | TPM_TOPALIGN | TPM_NONOTIFY;
    const int chosen = static_cast<int>(TrackPopupMenu(menu, flags, r.left, r.bottom, 0, g_settingsWindow, nullptr));
    DestroyMenu(menu);
    if (chosen == 1) {
        if (!g_pinnedPid) return;
        // Let go of the picked app now, even when no game is in front.
        g_pinnedPid = 0; g_pinnedExe.clear();
        pc::Detach();
        ResetLiveState();
        g_limiterPid = 0;
    }
    else if (chosen >= 100 && static_cast<size_t>(chosen - 100) < apps.size()) {
        g_pinnedPid = apps[static_cast<size_t>(chosen - 100)].pid;
        g_pinnedExe = apps[static_cast<size_t>(chosen - 100)].exe;
    } else return;
    LimiterTick();
    UpdateHeader();
    RenderOverlay();
}

// Anti-cheat found in the game in front: use the driver cap, the game's own limiter
// (1.21), or Flatline's own limiter anyway. Stored per game.
void ShowAntiCheatChoice() {
    if (!LimiterHasGame() || !LiveChosen()) return;
    const auto live = pc::Status();
    if (live.antiCheat.empty() || live.processId != g_limiterPid) return;
    auto rule = RuleFor(g_limiterExe);
    const bool on = rule.antiCheatOverride;
    const bool gameNow = !on && g_settings.antiCheatEngine == static_cast<int>(core::LimiterEngine::Game);
    const std::wstring title = live.antiCheat + L" found in " + g_limiterExe;
    constexpr int kDriver = 300, kGame = 301, kFlatline = 302;
    TASKDIALOG_BUTTON buttons[]{{kDriver, L"Driver cap"}, {kGame, L"Game's limiter"}, {kFlatline, on ? L"Keep Flatline's" : L"Flatline anyway"}};
    TASKDIALOGCONFIG config{sizeof(config)};
    config.hwndParent = g_settingsWindow;
    config.dwFlags = TDF_ALLOW_DIALOG_CANCELLATION | TDF_POSITION_RELATIVE_TO_WINDOW;
    config.pszWindowTitle = L"Flatline";
    config.pszMainIcon = TD_WARNING_ICON;
    config.pszMainInstruction = title.c_str();
    const std::wstring content = L"- Driver cap: " + DriverCapText() + L"\n- Game's limiter: you set the cap in the game, and Flatline checks it holds.\n- Flatline's limiter: loads into the game. Online, that can get you kicked or banned.";
    config.pszContent = content.c_str();
    config.pButtons = buttons;
    config.cButtons = 3;
    config.nDefaultButton = on ? kFlatline : gameNow ? kGame : kDriver;
    int pressed = IDCANCEL;
    if (FAILED(spikebuster::dialogs::ThemedTaskDialog(&config, &pressed, nullptr, nullptr))) return;
    if (pressed == kFlatline) {
        if (on) return;
        rule.AllowLimiterDespiteAntiCheat();
    } else if (pressed == kDriver || pressed == kGame) {
        rule.antiCheatOverride = false;
        rule.engine = pressed == kGame ? core::LimiterEngine::Game : core::LimiterEngine::Driver;
    } else return;
    g_gameRules.Set(g_limiterExe, rule);
    SaveGameRules();
    SyncMotionFixedRefresh(false);   // Motion clarity doesn't run there now, whatever the choice was.
    pc::SetCap(0, core::PointOf(EffectivePacing()), true);
    pc::Detach();
    ResetLiveState();
    g_targetWatch.Reset();
    g_liveDriverCleared = false;
    g_limiterRequestedFps = 0;
    g_antiCheatNotice.clear();
    LimiterTick();
    RenderOverlay();
}

// --- Not a game (1.21) ---------------------------------------------------------

// A short message on the overlay for 5 seconds or more, also when no game is in front.
void ShowToast(std::wstring text, HMONITOR monitor) {
    // Long enough to read it: 5 seconds, or about 17 characters a second.
    const UINT shownMs = std::max(5000u, static_cast<UINT>(text.size()) * 60u);
    g_toast = std::move(text);
    g_toastUntil = GetTickCount64() + shownMs;
    g_toastMonitor = monitor;
    if (g_settingsWindow) SetTimer(g_settingsWindow, kToastTimer, shownMs, nullptr);
    RenderOverlay();
}

// Flatline lets go of an app that is no longer a game: no measuring, no cap.
void ForgetApp(const std::wstring& name) {
    const auto key = core::LowerName(name);
    if (g_snapshot.valid && core::LowerName(g_snapshot.processName) == key) {
        spikebuster::SetPresentationEtwTarget(0);
        ResetOverlayWatch();
        g_snapshot = {};
        g_gameForeground = false;
    }
    if (g_sessionPid && core::LowerName(g_sessionProcess) == key) EndSession();
    if (core::LowerName(g_pinnedExe) == key) { g_pinnedPid = 0; g_pinnedExe.clear(); }
    if (LimiterHasGame() && core::LowerName(g_limiterExe) == key) {
        pc::SetCap(0, core::PointOf(EffectivePacing()), true);
        pc::Detach();
        ResetLiveState();
        if (DriverHasFlatlineCap(g_limiterExe)) nv::RequestRestore(g_limiterExe);   // Its NVIDIA profile goes back as it was.
        g_limiterPid = 0;
        g_limiterExe.clear();
        ResetLimiterState();
    }
}

// Adds the app to "Never treat as games", or takes it off again: the shortcut is a
// toggle, so pressing it twice undoes it. `path` is the full path when known.
void ToggleNotAGame(const std::wstring& path, HMONITOR monitor) {
    const auto name = std::filesystem::path(path).filename().wstring();
    if (name.empty()) return;
    const auto verdict = AppVerdictFor(path);
    const auto keys = Trim(g_settings.notGameHotkey);
    const std::wstring undo = keys.empty() ? std::wstring() : L" · " + keys + L" undoes";
    std::wstring message;
    if (verdict == core::AppVerdict::BuiltIn || verdict == core::AppVerdict::WindowsFolder) {
        message = name + L" is never treated as a game";
    } else if (verdict == core::AppVerdict::UserBlocked) {
        core::ToggleListItem(g_settings.exclusions, name);
        message = name + L": a game again" + undo;
    } else {
        if (verdict == core::AppVerdict::UserAllowed) core::ToggleListItem(g_settings.alwaysGames, name);
        core::ToggleListItem(g_settings.exclusions, name);
        message = name + L": not a game" + undo;
        ForgetApp(name);
    }
    if (g_controls.exclusions) SetWindowTextW(g_controls.exclusions, g_settings.exclusions.c_str());
    if (g_controls.allow) SetWindowTextW(g_controls.allow, g_settings.alwaysGames.c_str());
    SaveSettings();
    if (g_monitoring) SampleForeground();
    ShowToast(message, monitor);
    UpdateHeader();
    UpdateLimiterUi();
}

// The shortcut: the app in front, game or not (so it can also undo).
void ToggleNotAGameInFront() {
    HWND window = GetForegroundWindow();
    if (window) { HWND root = GetAncestor(window, GA_ROOT); if (root) window = root; }
    DWORD pid = 0;
    if (window) GetWindowThreadProcessId(window, &pid);
    if (!pid || pid == GetCurrentProcessId()) return;
    const auto path = ProcessPath(pid);
    if (path.empty()) return;
    ToggleNotAGame(path, MonitorFromWindow(window, MONITOR_DEFAULTTONEAREST));
}

// The Overview link and the tray item: the game Flatline shows now, or the last one.
std::wstring NotAGameTarget() {
    if (g_snapshot.valid) {
        const auto path = ProcessPath(g_snapshot.processId);
        return path.empty() ? g_snapshot.processName : path;
    }
    return LimiterHasGame() ? g_limiterExe : std::wstring();
}

void NotAGameFromApp() {
    const auto target = NotAGameTarget();
    if (target.empty()) return;
    HMONITOR monitor = g_snapshot.valid ? g_snapshot.monitor : nullptr;
    ToggleNotAGame(target, monitor);
}

// One-time hint for an app Flatline isn't sure about (full screen, or only weak
// signs of a game): how to say it isn't one. Never for store or engine games.
void MaybeHintNewGame(DWORD pid, HMONITOR monitor) {
    const auto keys = Trim(g_settings.notGameHotkey);
    if (keys.empty()) return;
    const auto path = ProcessPath(pid);
    if (path.empty()) return;
    const auto name = std::filesystem::path(path).filename().wstring();
    if (AppVerdictFor(path) != core::AppVerdict::Unlisted || g_gameRules.All().count(core::LowerName(name))) return;
    if (core::FindGameSignals(path, GameModules(pid).paths).evidence == core::GameEvidence::Strong) return;
    for (const auto& seen : SplitList(g_settings.hintedGames)) if (seen == core::LowerName(name)) return;
    core::ToggleListItem(g_settings.hintedGames, core::LowerName(name));
    ScheduleSave();
    ShowToast(L"New game: " + name + L" · " + keys + L" if it isn't one", monitor);
}

void SetLimiterEngine(core::LimiterEngine engine) {
    if (!LimiterHasGame()) return;
    if (engine == ChosenEngine()) return;
    if (engine == core::LimiterEngine::Live && !ConfirmLiveLimiter()) { UpdateLimiterUi(); return; }
    auto rule = RuleFor(g_limiterExe);
    rule.engine = engine;
    g_gameRules.Set(g_limiterExe, rule);
    SaveGameRules();
    // New games start with the method picked last (not the game's own limiter: most games need a cap from Flatline).
    if (engine != core::LimiterEngine::Game) {
        g_settings.defaultEngine = static_cast<int>(engine);
        ScheduleSave();
    }
    g_targetWatch.Reset();
    g_liveDriverCleared = false;
    g_limiterError = false;
    g_limiterMessage.clear();
    g_limiterNeedsRestart = false;
    g_limiterOverSince = 0;
    g_limiterRequestedFps = 0;
    if (engine == core::LimiterEngine::Driver) pc::SetCap(0, core::PointOf(EffectivePacing()), true);
    if (engine == core::LimiterEngine::Game) { pc::Detach(); ResetLiveState(); }
    LimiterTick();
    RenderOverlay();
}

void SetPacingPoint(int point) {
    if (EffectivePacing() == point) return;
    g_settings.pacingPoint = point;   // New games start with the pacing picked last.
    if (LimiterHasGame()) {
        auto rule = RuleFor(g_limiterExe);
        rule.pacing = point;
        g_gameRules.Set(g_limiterExe, rule);
        SaveGameRules();
    }
    for (HWND segment : g_controls.pacings) InvalidateRect(segment, nullptr, FALSE);
    ScheduleSave();
    ApplyLiveCap();
    UpdateLimiterUi();
}

void CommitManualCap(int fps) {
    KillTimer(g_settingsWindow, kCapCommitTimer);
    g_capPreviewFps = 0;
    if (!LimiterHasGame()) return;
    auto rule = RuleFor(g_limiterExe);
    if (rule.mode != core::LimiterMode::Manual || fps <= 0 || fps == rule.manualFps) { UpdateLimiterUi(); return; }
    rule.manualFps = std::clamp(fps, 20, 500);
    g_gameRules.Set(g_limiterExe, rule);
    SaveGameRules();
    g_limiterNeedsRestart = false;
    g_limiterOverSince = 0;
    LimiterTick();
}

// Removes every cap Flatline wrote and turns the limiter Off for all games.
void RestoreDriverSettings() {
    TASKDIALOG_BUTTON buttons[]{{IDOK, L"Remove caps"}};
    TASKDIALOGCONFIG config{sizeof(config)};
    config.hwndParent = g_settingsWindow;
    config.dwFlags = TDF_ALLOW_DIALOG_CANCELLATION | TDF_POSITION_RELATIVE_TO_WINDOW;
    config.pszWindowTitle = L"Flatline";
    config.pszMainInstruction = L"Remove all Flatline caps?";
    config.pszContent = L"NVIDIA profiles go back to their earlier settings and the limiter turns off for every game. A running game keeps its cap until it restarts.";
    config.pButtons = buttons; config.cButtons = 1;
    config.dwCommonButtons = TDCBF_CANCEL_BUTTON;
    config.nDefaultButton = IDCANCEL;
    int pressed = IDCANCEL;
    if (FAILED(spikebuster::dialogs::ThemedTaskDialog(&config, &pressed, nullptr, nullptr)) || pressed != IDOK) return;
    for (const auto& [exe, rule] : g_gameRules.All()) {
        if (rule.mode == core::LimiterMode::Off) continue;
        auto off = rule;
        off.mode = core::LimiterMode::Off;
        g_gameRules.Set(exe, off);
    }
    SaveGameRules();
    g_limiterRequestedFps = 0;
    g_limiterNeedsRestart = false;
    pc::UncapKept();   // Games in the background; the next tick frees the one in front.
    nv::RequestRestoreAll();
    UpdateLimiterUi();
}

std::wstring MotionReportLines(const pc::HostStatus& live);

std::wstring LimiterReport() {
    std::wstringstream out;
    const auto driver = nv::Driver();
    out << L"NVIDIA driver: " << (!driver.checked ? L"not checked" : driver.available ? L"version " + driver.version : L"unavailable: " + driver.error) << L"\n";
    if (!LimiterHasGame()) out << L"Game: none\n";
    else {
        const auto rule = RuleFor(g_limiterExe);
        out << L"Game: " << g_limiterExe << (LimiterGameRunning() ? L" (running)" : L" (closed)") << L", mode " << core::LimiterModeName(rule.mode);
        if (rule.mode == core::LimiterMode::Manual) out << L" " << rule.manualFps << L" fps";
        out << L"\n";
        out << L"Display: highest refresh " << g_limiterMaxHz << L" Hz, NVIDIA recommended cap " << RecommendedFps() << L" fps\n";
        out << L"Cap: wanted " << DesiredCapFps() << L" fps, last request " << g_limiterRequestedFps << L" fps, in driver profile "
            << (g_driverCapFps < 0 ? std::wstring(L"unknown") : std::to_wstring(g_driverCapFps)) << L", profile \"" << g_limiterProfile << L"\"\n";
        out << L"Game fps (last 2 s): " << FormatNumber(g_limiterRecentFps, 1) << (g_limiterNeedsRestart ? L", ABOVE THE CAP: restart the game to apply" : L"") << L"\n";
    }
    out << L"Method: " << core::LimiterEngineName(ChosenEngine()) << (UsingLive() || !LiveChosen() ? L"" : L" (driver cap used instead)") << L"\n";
    {
        const auto live = pc::Status();
        static const wchar_t* kHostStates[]{L"not loaded", L"checking the game", L"running", L"blocked", L"failed"};
        out << L"Flatline limiter: " << kHostStates[static_cast<int>(live.state)];
        if (!live.reason.empty()) out << L" (" << live.reason << L")";
        if (live.state == pc::HostState::Running) {
            out << L", hooks " << ((live.apis & core::kPacerApiDxgi) ? L"DXGI " : L"") << ((live.apis & core::kPacerApiD3D9) ? L"D3D9 " : L"")
                << ((live.apis & core::kPacerApiOpenGl) ? L"OpenGL " : L"") << ((live.apis & core::kPacerApiVulkan) ? L"Vulkan " : L"")
                << L", last present via " << (live.lastHook.empty() ? std::wstring(L"none yet") : live.lastHook)
                << L", presents " << live.presents << L", paced " << live.pacedFrames << L", late " << live.lateFrames
                << L", interval " << FormatNumber(live.appliedIntervalUs / 1000.0, 3) << L" ms, average wait " << FormatNumber(live.avgWaitUs / 1000.0, 3) << L" ms";
            if (live.apis & core::kPacerApiDxgi) out << L", DXGI " << core::DxgiJoinText(live.dxgiJoin, live.dxgiWrapper);
        }
        out << L", pacing " << (EffectivePacing() == core::kPacingSmooth ? L"smooth" : EffectivePacing() == core::kPacingLowLatency ? L"low latency" : L"NVIDIA") << L"\n";
        if (EffectivePacing() != core::kPacingSmooth && live.state == pc::HostState::Running) {
            static const wchar_t* kCutStates[]{L"off", L"no GPU fence for this API", L"ready (the GPU keeps up)", L"cutting (the GPU is maxed out)"};
            const int cut = std::clamp(static_cast<int>(live.gpuCutState), 0, 3);
            out << L"Low latency: lead " << FormatNumber(live.leadUs / 1000.0, 2) << L" ms, GPU lag cut " << kCutStates[cut]
                << L" (setting " << (g_settings.gpuCut ? L"on" : L"off") << L", game Reflex " << ReflexStatusText() << L")"
                << L", GPU per frame " << FormatNumber(live.gpuFrameUs / 1000.0, 2) << L" ms, frames waiting for the GPU "
                << (live.gpuQueuedMilli < 0 ? std::wstring(L"unknown") : FormatNumber(live.gpuQueuedMilli / 1000.0, 2))
                << L", extra wait " << FormatNumber(live.gpuCutWaitUs / 1000.0, 2) << L" ms, frames cut " << live.gpuCutFrames << L"\n";
            const wchar_t* driverPacing = core::DriverPacingText(live.driverPacingState);
            out << L"NVIDIA driver pacing: "
                << (driverPacing ? driverPacing : L"off.") << L" Driver interval " << FormatNumber(live.driverIntervalUs / 1000.0, 3) << L" ms\n";
        }
        if (LoadCapChecked()) {
            const auto rule = RuleFor(g_limiterExe);
            out << L"Lower the cap in heavy scenes (experimental): on, lowest " << rule.loadCapLow << L" fps, now "
                << LoadCapNow(live, LiveCapFps()) << L" of " << LiveCapFps() << L" fps, went down " << live.loadCapDrops << L" and up " << live.loadCapRaises
                << L" times, frames not ready in time " << live.loadCapMissed << L" of " << live.loadCapFrames
                << L", frame work " << FormatNumber(live.loadCapWorkUs / 1000.0, 2) << L" ms. " << LoadCapStatusText(live, LiveCapFps()) << L"\n";
        }
        // 1.63: with any pacing, and without a game. (1.60 wrote it only with Low
        // latency pacing, so the first report from a real PC had no motion line.)
        if (kExperimentalBuild) out << MotionReportLines(live);
    }
    std::wstring line, tip;
    LimiterStatusText(line, tip);
    out << L"Status: " << line << L"\n";
    out << L"In-game shortcuts: ";
    if (!InGameKeysOn()) out << L"off\n";
    else for (size_t i = 0; i < std::size(kInGameKeys); ++i)
        out << kInGameKeys[i].label << L" " << (InGameKeyText(i).empty() ? std::wstring(L"none") : InGameKeyText(i)) << (g_inGameKeyHeld[i] ? L" (held)" : L"")
            << (i + 1 < std::size(kInGameKeys) ? L", " : L"\n");
    {
        const auto advice = GsyncCapAdvice(DesiredCapFps());
        if (!advice.empty()) out << L"Frame doubling: " << advice << L"\n";
    }
    if (!g_limiterMessage.empty()) out << L"Last driver message: " << g_limiterMessage << L"\n";
    const auto backedUp = nv::BackedUpGames();
    out << L"Driver profiles changed by Flatline: ";
    if (backedUp.empty()) out << L"none";
    for (size_t i = 0; i < backedUp.size(); ++i) out << (i ? L", " : L"") << backedUp[i];
    out << L"\n";
    out << L"Per-game profiles (" << AppProfilesFolder().wstring() << L"):\n";
    for (const auto& [exe, rule] : g_gameRules.All()) out << L"  " << exe << L": " << core::LimiterModeName(rule.mode) << L", " << rule.manualFps << L" fps, " << core::LimiterEngineName(rule.engine) << (rule.antiCheatOverride ? L", anti-cheat override" : L"") << (rule.pacing == core::kPacingNvidia ? L", NVIDIA" : rule.pacing == 1 ? L", low latency" : rule.pacing == 0 ? L", smooth" : L"") << L"\n";
    return out.str();
}

void PaintFrameGraph(HWND window, HDC target) {
    RECT client{}; GetClientRect(window, &client);
    const int width = client.right, height = client.bottom;
    if (width <= 0 || height <= 0) return;
    HDC dc = CreateCompatibleDC(target);
    HBITMAP bitmap = CreateCompatibleBitmap(target, width, height);
    HGDIOBJ oldBitmap = SelectObject(dc, bitmap);
    const bool dark = g_settings.darkMode;
    const COLORREF background = dark ? RGB(18, 20, 24) : RGB(250, 251, 252);
    const COLORREF gridColor = dark ? RGB(62, 68, 78) : RGB(214, 218, 224);
    const COLORREF presentColor = dark ? RGB(150, 156, 166) : RGB(130, 136, 146);
    const COLORREF textColor = dark ? RGB(174, 182, 193) : RGB(82, 88, 98);
    HBRUSH bg = CreateSolidBrush(background); FillRect(dc, &client, bg); DeleteObject(bg);
    HFONT oldFont = g_uiFont ? static_cast<HFONT>(SelectObject(dc, g_uiFont)) : nullptr;
    SetBkMode(dc, TRANSPARENT);
    TEXTMETRICW metrics{}; GetTextMetricsW(dc, &metrics);
    const int lineH = metrics.tmHeight;
    const int left = Ui(52), right = width - Ui(8), top = lineH + Ui(8), bottom = height - Ui(6);

    const auto frames = g_analyzer.RecentFrames(kLiveWindowSeconds);
    SetTextColor(dc, textColor);
    if (frames.empty()) {
        RECT legend{Ui(8), Ui(3), width - Ui(8), top};
        DrawTextW(dc, L"Waiting for frames", -1, &legend, DT_LEFT | DT_TOP | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);
    } else {
        // Legend: a color sample before each name, so it fits at any width.
        int x = left;
        const int midY = Ui(3) + lineH / 2;
        auto item = [&](COLORREF color, bool dot, const wchar_t* name, int thickness) {
            if (dot) {
                const int r = std::max(2, Ui(3));
                HBRUSH brush = CreateSolidBrush(color);
                RECT sample{x + Ui(4) - r, midY - r, x + Ui(4) + r + 1, midY + r + 1};
                FillRect(dc, &sample, brush); DeleteObject(brush);
                x += Ui(8) + Ui(6);
            } else {
                HPEN pen = CreatePen(PS_SOLID, std::max(1, Ui(thickness)), color);
                HGDIOBJ previous = SelectObject(dc, pen);
                MoveToEx(dc, x, midY, nullptr); LineTo(dc, x + Ui(14), midY);
                SelectObject(dc, previous); DeleteObject(pen);
                x += Ui(14) + Ui(6);
            }
            SIZE size{}; GetTextExtentPoint32W(dc, name, static_cast<int>(wcslen(name)), &size);
            RECT label{x, Ui(3), std::min(width - Ui(8), x + static_cast<int>(size.cx) + Ui(2)), top};
            DrawTextW(dc, name, -1, &label, DT_LEFT | DT_TOP | DT_SINGLELINE | DT_NOPREFIX);
            x += size.cx + Ui(16);
        };
        item(RGB(71, 201, 120), false, L"Display", 2);
        item(presentColor, false, L"Present", 1);
        item(RGB(239, 99, 99), true, L"Spike", 0);
    }

    if (right > left && bottom > top) {
        double median = g_liveStats.medianDisplayIntervalMs > 0 ? g_liveStats.medianDisplayIntervalMs : g_liveStats.p50FrameTimeMs;
        if (median <= 0) median = 1000.0 / 60.0;
        double yMax = std::max(median * 2.0, 10.0);
        for (const auto& f : frames) yMax = std::max(yMax, std::min(static_cast<double>(std::max(f.msBetweenDisplayChange, f.msBetweenPresents)) * 1.1, median * 5.0));
        yMax = std::ceil(yMax / 5.0) * 5.0;
        auto yOf = [&](double ms) { return bottom - static_cast<int>(std::lround(std::clamp(ms / yMax, 0.0, 1.0) * (bottom - top))); };

        HPEN grid = CreatePen(PS_SOLID, std::max(1, Ui(1)), gridColor);
        HGDIOBJ oldPen = SelectObject(dc, grid);
        const double step = yMax <= 20 ? 5 : yMax <= 50 ? 10 : 20;
        for (double v = 0; v <= yMax + 0.01; v += step) {
            const int y = yOf(v);
            MoveToEx(dc, left, y, nullptr); LineTo(dc, right, y);
            RECT label{0, y - lineH / 2, left - Ui(6), y + lineH / 2};
            DrawTextW(dc, (std::to_wstring(static_cast<int>(v)) + L" ms").c_str(), -1, &label, DT_RIGHT | DT_SINGLELINE | DT_NOPREFIX);
        }
        SelectObject(dc, oldPen); DeleteObject(grid);

        auto dashed = [&](double ms, COLORREF color, const std::wstring& text) {
            if (ms <= 0 || ms > yMax) return;
            SetBkMode(dc, TRANSPARENT);
            const int y = yOf(ms);
            DashedLine(dc, left, right, y, std::max(2, Ui(4)), std::max(2, Ui(3)), std::max(1, Ui(1)), color);
            SetTextColor(dc, color);
            RECT label{left + Ui(4), y - lineH - Ui(1), right - Ui(4), y};
            DrawTextW(dc, text.c_str(), -1, &label, DT_RIGHT | DT_SINGLELINE | DT_NOPREFIX);
        };
        {
            // Where the driver really starts doubling frames (52.5 FPS at 144 Hz by default), else the VRR minimum.
            const auto& config = g_analyzer.Config();
            const auto doubling = config.lfcMaxHz > 0 ? core::LfcDoubling(config.lfcMaxHz, config.vrrMinHz, config.lfcFrameSplit) : core::LfcThresholds{};
            if (doubling.onFps > 0) dashed(1000.0 / doubling.onFps, RGB(239, 99, 99), L"LFC below " + core::FormatFps(doubling.onFps) + L" FPS");
            else dashed(1000.0 / std::max(1, g_settings.vrrMinHz), RGB(239, 99, 99), L"LFC below " + std::to_wstring(g_settings.vrrMinHz) + L" Hz");
        }
        dashed(1000.0 / 80.0, RGB(245, 194, 66), L"80 Hz");

        if (frames.size() >= 2 && g_analyzer.QpcFrequency()) {
            uint64_t newest = 0;
            for (const auto& f : frames) newest = std::max(newest, f.presentQpc);
            const double frequency = static_cast<double>(g_analyzer.QpcFrequency());
            auto xOf = [&](uint64_t qpc) {
                const double age = static_cast<double>(newest - std::min(newest, qpc)) / frequency;
                return right - static_cast<int>(std::lround(std::clamp(age / kLiveWindowSeconds, 0.0, 1.0) * (right - left)));
            };
            std::vector<POINT> presents, displays;
            presents.reserve(frames.size()); displays.reserve(frames.size());
            for (const auto& f : frames) {
                if (f.msBetweenPresents > 0) presents.push_back({xOf(f.presentQpc), yOf(f.msBetweenPresents)});
                if (f.msBetweenDisplayChange > 0) displays.push_back({xOf(f.presentQpc), yOf(f.msBetweenDisplayChange)});
            }
            HPEN presentPen = CreatePen(PS_SOLID, std::max(1, Ui(1)), presentColor);
            HPEN displayPen = CreatePen(PS_SOLID, std::max(1, Ui(2)), RGB(71, 201, 120));
            HGDIOBJ previous = SelectObject(dc, presentPen);
            if (presents.size() >= 2) Polyline(dc, presents.data(), static_cast<int>(presents.size()));
            SelectObject(dc, displayPen);
            if (displays.size() >= 2) Polyline(dc, displays.data(), static_cast<int>(displays.size()));
            SelectObject(dc, previous); DeleteObject(presentPen); DeleteObject(displayPen);
            HBRUSH spikeBrush = CreateSolidBrush(RGB(239, 99, 99));
            const int r = std::max(2, Ui(3));
            for (const auto& f : frames) {
                if (!(f.flags & (core::kFrameSpike | core::kFrameLfcEntry))) continue;
                const int x = xOf(f.presentQpc), y = yOf(f.msBetweenDisplayChange);
                RECT dot{x - r, y - r, x + r + 1, y + r + 1};
                FillRect(dc, &dot, spikeBrush);
            }
            DeleteObject(spikeBrush);
        }
    }
    if (oldFont) SelectObject(dc, oldFont);
    BitBlt(target, 0, 0, width, height, dc, 0, 0, SRCCOPY);
    SelectObject(dc, oldBitmap); DeleteObject(bitmap); DeleteDC(dc);
}

LRESULT CALLBACK FrameGraphSubclassProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam, UINT_PTR, DWORD_PTR) {
    if (message == WM_ERASEBKGND) return 1;
    if (message == WM_PAINT) {
        PAINTSTRUCT ps{};
        HDC dc = BeginPaint(window, &ps);
        PaintFrameGraph(window, dc);
        EndPaint(window, &ps);
        return 0;
    }
    return DefSubclassProc(window, message, wParam, lParam);
}

void PaintStatsTable(HWND window, HDC target) {
    RECT client{}; GetClientRect(window, &client);
    const int width = client.right, height = client.bottom;
    if (width <= 0 || height <= 0) return;
    HDC dc = CreateCompatibleDC(target);
    HBITMAP bitmap = CreateCompatibleBitmap(target, width, height);
    HGDIOBJ oldBitmap = SelectObject(dc, bitmap);
    const bool dark = g_settings.darkMode;
    const COLORREF background = dark ? RGB(30, 33, 39) : GetSysColor(COLOR_WINDOW);
    const COLORREF stripe = dark ? RGB(38, 42, 50) : RGB(240, 242, 245);
    const COLORREF muted = dark ? RGB(166, 174, 187) : RGB(88, 94, 104);
    const COLORREF neutral = dark ? RGB(238, 241, 245) : GetSysColor(COLOR_WINDOWTEXT);
    const COLORREF rule = dark ? RGB(62, 68, 78) : RGB(214, 218, 224);
    HBRUSH bg = CreateSolidBrush(background); FillRect(dc, &client, bg); DeleteObject(bg);
    SetBkMode(dc, TRANSPARENT);
    HFONT oldFont = g_uiFont ? static_cast<HFONT>(SelectObject(dc, g_uiFont)) : nullptr;

    const auto live = core::FrameStatsRows(g_liveStats, g_frameGenHistory.Recent(kLiveWindowSeconds, g_analyzer.QpcFrequency()));
    const auto session = core::FrameStatsRows(g_sessionStats, g_frameGenHistory.Summary());
    int labelW = 0;
    for (const auto& row : live) {
        SIZE size{}; GetTextExtentPoint32W(dc, row.label, static_cast<int>(wcslen(row.label)), &size);
        labelW = std::max(labelW, static_cast<int>(size.cx));
    }
    labelW = std::min(labelW + Ui(16), width * 44 / 100);
    const int valueW = (width - labelW) / 2;
    const int headerH = StatsTableHeaderHeight(), rowH = StatsTableRowHeight(), cell = Ui(8);

    HFONT headerFont = CreateFontW(-MulDiv(kUiFontTenths, static_cast<int>(g_uiDpi), 720), 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE,
        DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, DEFAULT_QUALITY, DEFAULT_PITCH | FF_DONTCARE, UiFace());
    HGDIOBJ previous = SelectObject(dc, headerFont);
    SetTextColor(dc, muted);
    RECT h0{cell, 0, labelW, headerH - Ui(3)};
    RECT h1{labelW, 0, labelW + valueW - cell, headerH - Ui(3)};
    RECT h2{labelW + valueW, 0, width - cell, headerH - Ui(3)};
    DrawTextW(dc, L"Metric", -1, &h0, DT_LEFT | DT_BOTTOM | DT_SINGLELINE | DT_NOPREFIX);
    DrawTextW(dc, L"Last 10 s", -1, &h1, DT_RIGHT | DT_BOTTOM | DT_SINGLELINE | DT_NOPREFIX);
    DrawTextW(dc, L"Whole session", -1, &h2, DT_RIGHT | DT_BOTTOM | DT_SINGLELINE | DT_NOPREFIX);
    SelectObject(dc, previous); DeleteObject(headerFont);
    HBRUSH ruleBrush = CreateSolidBrush(rule);
    RECT ruleRect{0, headerH - Ui(1), width, headerH}; FillRect(dc, &ruleRect, ruleBrush); DeleteObject(ruleBrush);

    HBRUSH stripeBrush = CreateSolidBrush(stripe);
    for (size_t i = 0; i < live.size(); ++i) {
        const int y = headerH + static_cast<int>(i) * rowH;
        if (i % 2 == 1) { RECT band{0, y, width, y + rowH}; FillRect(dc, &band, stripeBrush); }
        RECT label{cell, y, labelW, y + rowH};
        RECT a{labelW, y, labelW + valueW - cell, y + rowH};
        RECT b{labelW + valueW, y, width - cell, y + rowH};
        SetTextColor(dc, muted);
        DrawTextW(dc, live[i].label, -1, &label, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);
        const bool risk = i + 1 == live.size();
        SetTextColor(dc, risk && g_liveStats.displayIntervals ? FlickerRiskColorOnPage(g_liveStats.flickerRisk) : neutral);
        DrawTextW(dc, live[i].value.c_str(), -1, &a, DT_RIGHT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);
        SetTextColor(dc, risk && g_sessionStats.displayIntervals ? FlickerRiskColorOnPage(g_sessionStats.flickerRisk) : neutral);
        DrawTextW(dc, session[i].value.c_str(), -1, &b, DT_RIGHT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);
    }
    DeleteObject(stripeBrush);
    if (oldFont) SelectObject(dc, oldFont);
    BitBlt(target, 0, 0, width, height, dc, 0, 0, SRCCOPY);
    SelectObject(dc, oldBitmap); DeleteObject(bitmap); DeleteDC(dc);
}

// ---------------------------------------------------------------------------
// Analyzer > Latency table: one row per metric, columns Now, the two sides of the
// comparison and the change. Each row has its own tooltip (TTM tools by row).
// ---------------------------------------------------------------------------
int LatencyTableRows() { return core::kLatencyMetricCount + (LatencyAuto() ? 1 : 0); }
int LatencyTableHeight() { return StatsTableHeaderHeight() + LatencyTableRows() * StatsTableRowHeight() + Ui(2); }
constexpr UINT_PTR kLatencyTipBase = 0x4C00;
constexpr wchar_t kFilterGpuTip[] = L"GPU time of Phosphor's CRT pass per frame. When the GPU is the limit, it adds about this much lag.";
constexpr wchar_t kChangeTip[] = L"On minus off: a plus means more delay. Under 1 ms is hard to feel.";
int g_latencyTipRows = 0;

// Adds or moves one tooltip per row; called after the table is placed.
void UpdateLatencyTips() {
    HWND table = g_controls.latencyTable;
    if (!table || !g_tooltip) return;
    RECT client{}; GetClientRect(table, &client);
    const int rows = LatencyTableRows();
    for (int i = 0; i < std::max(rows, g_latencyTipRows); ++i) {
        TOOLINFOW info{sizeof(info)};
        info.hwnd = table; info.uId = kLatencyTipBase + static_cast<UINT_PTR>(i);
        if (i >= rows) { SendMessageW(g_tooltip, TTM_DELTOOLW, 0, reinterpret_cast<LPARAM>(&info)); continue; }
        const int top = StatsTableHeaderHeight() + i * StatsTableRowHeight();
        info.rect = {0, top, client.right, top + StatsTableRowHeight()};
        info.uFlags = TTF_SUBCLASS;
        info.lpszText = const_cast<wchar_t*>(i < core::kLatencyMetricCount ? core::LatencyMetricTip(static_cast<core::LatencyMetric>(i)) : kFilterGpuTip);
        if (i >= g_latencyTipRows) SendMessageW(g_tooltip, TTM_ADDTOOLW, 0, reinterpret_cast<LPARAM>(&info));
        else { SendMessageW(g_tooltip, TTM_NEWTOOLRECTW, 0, reinterpret_cast<LPARAM>(&info)); SendMessageW(g_tooltip, TTM_UPDATETIPTEXTW, 0, reinterpret_cast<LPARAM>(&info)); }
    }
    // The Change header: what the sign means.
    TOOLINFOW head{sizeof(head)};
    head.hwnd = table; head.uId = kLatencyTipBase + 0xFF; head.uFlags = TTF_SUBCLASS;
    head.rect = {client.right * 80 / 100, 0, client.right, StatsTableHeaderHeight()};
    head.lpszText = const_cast<wchar_t*>(kChangeTip);
    if (!g_latencyTipRows) SendMessageW(g_tooltip, TTM_ADDTOOLW, 0, reinterpret_cast<LPARAM>(&head));
    else SendMessageW(g_tooltip, TTM_NEWTOOLRECTW, 0, reinterpret_cast<LPARAM>(&head));
    g_latencyTipRows = rows;
}

// A table cell: the number without the unit (the header says ms), or "—".
std::wstring LatencyCell(double ms) { return ms > 0 ? FormatNumber(ms, 1) : std::wstring(L"—"); }
std::wstring LatencyChangeCell(double before, double after) {
    auto text = core::FormatLatencyDelta(before, after);
    const auto unit = text.rfind(L" ms");
    if (unit != std::wstring::npos) text.erase(unit);
    return text;
}

void PaintLatencyTable(HWND window, HDC target) {
    RECT client{}; GetClientRect(window, &client);
    const int width = client.right, height = client.bottom;
    if (width <= 0 || height <= 0) return;
    HDC dc = CreateCompatibleDC(target);
    HBITMAP bitmap = CreateCompatibleBitmap(target, width, height);
    HGDIOBJ oldBitmap = SelectObject(dc, bitmap);
    const bool dark = g_settings.darkMode;
    const COLORREF background = dark ? RGB(30, 33, 39) : GetSysColor(COLOR_WINDOW);
    const COLORREF stripe = dark ? RGB(38, 42, 50) : RGB(240, 242, 245);
    const COLORREF muted = dark ? RGB(166, 174, 187) : RGB(88, 94, 104);
    const COLORREF neutral = dark ? RGB(238, 241, 245) : GetSysColor(COLOR_WINDOWTEXT);
    const COLORREF rule = dark ? RGB(62, 68, 78) : RGB(214, 218, 224);
    const COLORREF worse = FlickerRiskColorOnPage(core::FlickerRisk::Moderate);
    const COLORREF better = FlickerRiskColorOnPage(core::FlickerRisk::Low);
    HBRUSH bg = CreateSolidBrush(background); FillRect(dc, &client, bg); DeleteObject(bg);
    SetBkMode(dc, TRANSPARENT);
    HFONT oldFont = g_uiFont ? static_cast<HFONT>(SelectObject(dc, g_uiFont)) : nullptr;

    const auto& L = g_latency;
    const bool autoMode = LatencyAuto();
    const auto before = L.sides[0].Summary(), after = L.sides[1].Summary();
    const int rows = LatencyTableRows();
    int labelW = 0;
    for (int i = 0; i < rows; ++i) {
        const wchar_t* label = i < core::kLatencyMetricCount ? core::LatencyMetricName(static_cast<core::LatencyMetric>(i)) : L"Filter GPU time";
        SIZE size{}; GetTextExtentPoint32W(dc, label, static_cast<int>(wcslen(label)), &size);
        labelW = std::max(labelW, static_cast<int>(size.cx));
    }
    const int cell = Ui(8);
    labelW = std::min(labelW + cell * 2, width * 40 / 100);
    const int valueW = (width - labelW) / 4;
    auto column = [&](int index, int top, int bottom) {
        const int left = labelW + valueW * index;
        return RECT{left, top, index == 3 ? width - cell : left + valueW - Ui(2), bottom};
    };
    const int headerH = StatsTableHeaderHeight(), rowH = StatsTableRowHeight();

    HFONT headerFont = CreateFontW(-MulDiv(kUiFontTenths, static_cast<int>(g_uiDpi), 720), 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE,
        DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, DEFAULT_QUALITY, DEFAULT_PITCH | FF_DONTCARE, UiFace());
    HGDIOBJ previous = SelectObject(dc, headerFont);
    SetTextColor(dc, muted);
    RECT h0{cell, 0, labelW, headerH - Ui(3)};
    DrawTextW(dc, autoMode ? L"Phosphor filter, ms" : L"Comparison, ms", -1, &h0, DT_LEFT | DT_BOTTOM | DT_SINGLELINE | DT_NOPREFIX | DT_END_ELLIPSIS);
    const std::array<const wchar_t*, 4> heads{L"Now", autoMode ? L"Off" : L"Before", autoMode ? L"On" : L"After", L"Change"};
    // The side being filled right now is marked in the accent color.
    const int activeSide = autoMode ? (L.phosphorStatus.valid ? (L.phosphorStatus.drawing ? 1 : 0) : -1) : L.recording;
    for (int i = 0; i < 4; ++i) {
        RECT r = column(i, 0, headerH - Ui(3));
        const bool active = i - 1 == activeSide && activeSide >= 0;
        SetTextColor(dc, active ? AccentColor() : muted);
        std::wstring head = active ? std::wstring(L"\u25CF ") + heads[static_cast<size_t>(i)] : std::wstring(heads[static_cast<size_t>(i)]);
        DrawTextW(dc, head.c_str(), -1, &r, DT_RIGHT | DT_BOTTOM | DT_SINGLELINE | DT_NOPREFIX | DT_END_ELLIPSIS);
    }
    SelectObject(dc, previous); DeleteObject(headerFont);
    HBRUSH ruleBrush = CreateSolidBrush(rule);
    RECT ruleRect{0, headerH - Ui(1), width, headerH}; FillRect(dc, &ruleRect, ruleBrush); DeleteObject(ruleBrush);

    HBRUSH stripeBrush = CreateSolidBrush(stripe);
    const UINT right = DT_RIGHT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX;
    for (int i = 0; i < rows; ++i) {
        const int y = headerH + i * rowH;
        if (i % 2 == 1) { RECT band{0, y, width, y + rowH}; FillRect(dc, &band, stripeBrush); }
        RECT label{cell, y, labelW, y + rowH};
        SetTextColor(dc, muted);
        if (i == core::kLatencyMetricCount) {
            // A cost, not a latency: set apart by a rule.
            HBRUSH line = CreateSolidBrush(rule);
            RECT top{0, y, width, y + std::max(1, Ui(1))}; FillRect(dc, &top, line); DeleteObject(line);
            DrawTextW(dc, L"Filter GPU cost", -1, &label, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);
            SetTextColor(dc, neutral);
            RECT now = column(0, y, y + rowH), on = column(2, y, y + rowH);
            const bool drawing = L.phosphorStatus.valid && L.phosphorStatus.drawing && L.phosphorStatus.gpuMs > 0;
            DrawTextW(dc, drawing ? FormatNumber(L.phosphorStatus.gpuMs, 2).c_str() : L"—", -1, &now, right);
            DrawTextW(dc, after.filterReadings ? FormatNumber(after.filterGpuMs, 2).c_str() : L"—", -1, &on, right);
            continue;
        }
        const auto m = static_cast<core::LatencyMetric>(i);
        DrawTextW(dc, core::LatencyMetricName(m), -1, &label, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);
        if (m == core::LatencyMetric::Pc && L.liveSummary.Value(m) <= 0 && before.Value(m) <= 0 && after.Value(m) <= 0 &&
            CurrentReflex() != core::ReflexSupport::Yes) {
            // 1.38: what Flatline knows about Reflex in this game, across the row.
            RECT across{labelW, y, width - cell, y + rowH};
            DrawTextW(dc, !g_reflex.pid ? L"No game running" : ReflexMissing() ? L"Not in this game" : L"Checking…", -1, &across, right);
            continue;
        }
        if (core::LatencyNeedsInputTracking(m) && !g_settings.latencyInput) {
            // Not measured: say so once, across the row.
            RECT across{labelW, y, width - cell, y + rowH};
            DrawTextW(dc, L"Off", -1, &across, right);
            continue;
        }
        if (m == core::LatencyMetric::Pc && L.liveSummary.Value(m) <= 0 && before.Value(m) <= 0 && after.Value(m) <= 0) {
            RECT across{labelW, y, width - cell, y + rowH};
            DrawTextW(dc, L"Waiting for data", -1, &across, right);
            continue;
        }
        const double a = before.Value(m), b = after.Value(m);
        SetTextColor(dc, neutral);
        RECT r0 = column(0, y, y + rowH), r1 = column(1, y, y + rowH), r2 = column(2, y, y + rowH), r3 = column(3, y, y + rowH);
        DrawTextW(dc, LatencyCell(L.liveSummary.Value(m)).c_str(), -1, &r0, right);
        DrawTextW(dc, LatencyCell(a).c_str(), -1, &r1, right);
        DrawTextW(dc, LatencyCell(b).c_str(), -1, &r2, right);
        const bool matters = core::LatencyChangeMatters(a, b);
        SetTextColor(dc, !matters ? neutral : b > a ? worse : better);
        HGDIOBJ regular = g_boldFont ? SelectObject(dc, g_boldFont) : nullptr;   // The answer the user came for.
        DrawTextW(dc, LatencyChangeCell(a, b).c_str(), -1, &r3, right);
        if (regular) SelectObject(dc, regular);
    }
    DeleteObject(stripeBrush);
    if (oldFont) SelectObject(dc, oldFont);
    BitBlt(target, 0, 0, width, height, dc, 0, 0, SRCCOPY);
    SelectObject(dc, oldBitmap); DeleteObject(bitmap); DeleteDC(dc);
}

LRESULT CALLBACK LatencyTableSubclassProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam, UINT_PTR, DWORD_PTR) {
    if (message == WM_ERASEBKGND) return 1;
    if (message == WM_PAINT) {
        PAINTSTRUCT ps{};
        HDC dc = BeginPaint(window, &ps);
        PaintLatencyTable(window, dc);
        EndPaint(window, &ps);
        return 0;
    }
    return DefSubclassProc(window, message, wParam, lParam);
}

// The line under the table: what to do next, or what is happening now.
std::wstring LatencyHintText() {
    const auto& L = g_latency;
    std::wstring text;
    const auto before = L.sides[0].Summary(), after = L.sides[1].Summary();
    if (!g_monitoring) return L"Monitoring is paused.";
    if (!g_sessionPid && !g_osdPreviewMode) return L"Waiting for a game. Point at a row to see what it measures.";
    if (LatencyAuto()) {
        const std::wstring version = L.phosphorStatus.version.empty() ? L"" : L" " + L.phosphorStatus.version;
        text = L"Phosphor" + version + L" found. Play a few seconds with the filter off and on (Ctrl+F10).";
    } else if (L.recording >= 0) {
        const wchar_t* side = L.recording ? L"After" : L"Before";
        text = L.recordEndQpc
            ? std::wstring(L"Recording ") + Lower(side) + L": " + std::to_wstring(LatencyRecordSecondsLeft()) + L" s left. Keep playing; move the mouse for input lag."
            : std::wstring(side) + L" starts recording when the game is in front. Switch to the game now.";
    } else if (!before.frames && !after.frames) {
        text = L"Press Record before, turn an overlay or filter on, then press Record after. Each records 10 seconds of play.";
    } else if (!after.frames) {
        text = L"Before is recorded. Turn the overlay or filter on, then press Record after.";
    } else if (!before.frames) {
        text = L"After is recorded. Turn the overlay or filter off, then press Record before.";
    } else {
        text = L"Both are recorded. Change shows what the overlay or filter added.";
    }
    const auto note = core::LatencyFairnessNote(before, after);
    if (!note.empty()) text += L"\n\n" + note;
    if (text.size() < 90) text += L" Point at a row to see what it measures.";
    return text;
}

// Text and buttons; called with the Analyzer's own updates (a few times a second while it shows).
void UpdateLatencyPage() {
    auto& c = g_controls;
    if (!c.latencyHint) return;
    const auto hint = LatencyHintText();
    bool relayout = ControlText(c.latencyHint) != hint;
    SetTextIfChanged(c.latencyHint, hint);
    const bool busy = g_latency.recording >= 0;
    const auto counting = [&](int side, const wchar_t* idle) {
        if (g_latency.recording != side) return std::wstring(idle);
        return g_latency.recordEndQpc ? L"Recording… " + std::to_wstring(LatencyRecordSecondsLeft()) + L" s" : std::wstring(L"Waiting for game…");
    };
    const auto beforeText = counting(0, L"Record before"), afterText = counting(1, L"Record after");
    relayout = relayout || ControlText(c.latencyBefore) != beforeText || ControlText(c.latencyAfter) != afterText;
    SetTextIfChanged(c.latencyBefore, beforeText);
    SetTextIfChanged(c.latencyAfter, afterText);
    EnableWindow(c.latencyBefore, !busy);
    EnableWindow(c.latencyAfter, !busy);
    SetTextIfChanged(c.latencyClear, busy ? L"Cancel" : L"Clear results");
    static bool wasAuto = false;
    if (LatencyAuto() != wasAuto) { wasAuto = LatencyAuto(); relayout = true; }
    InvalidateRect(c.latencyTable, nullptr, FALSE);
    if (relayout && g_activeTab == kAnalyzerTab && g_settingsWindow) LayoutSettingsControls(g_settingsWindow);
}

LRESULT CALLBACK StatsTableSubclassProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam, UINT_PTR, DWORD_PTR) {
    if (message == WM_ERASEBKGND) return 1;
    if (message == WM_PAINT) {
        PAINTSTRUCT ps{};
        HDC dc = BeginPaint(window, &ps);
        PaintStatsTable(window, dc);
        EndPaint(window, &ps);
        return 0;
    }
    return DefSubclassProc(window, message, wParam, lParam);
}

// ---------------------------------------------------------------------------
// Overview: live tiles, the 10-second sparkline and the header badge.
// ---------------------------------------------------------------------------

template <typename Painter>
void PaintBuffered(HWND window, HDC target, Painter paint) {
    RECT client{}; GetClientRect(window, &client);
    if (client.right <= 0 || client.bottom <= 0) return;
    HDC dc = CreateCompatibleDC(target);
    HBITMAP bitmap = CreateCompatibleBitmap(target, client.right, client.bottom);
    HGDIOBJ oldBitmap = SelectObject(dc, bitmap);
    Fill(dc, client, PageBg());
    SetBkMode(dc, TRANSPARENT);
    paint(dc, client);
    BitBlt(target, 0, 0, client.right, client.bottom, dc, 0, 0, SRCCOPY);
    SelectObject(dc, oldBitmap); DeleteObject(bitmap); DeleteDC(dc);
}

void PaintTiles(HDC dc, const RECT& client) {
    const bool frames = g_sessionPid && g_liveStats.frames > 0;
    const std::array<const wchar_t*, 3> captions{L"FPS", L"1% LOW", L"FRAME TIME"};
    const std::array<std::wstring, 3> values{
        frames && g_fastStats.presentIntervals ? FormatNumber(g_fastStats.avgFps, 0) : L"—",
        frames && g_liveStats.low1Fps > 0 ? FormatNumber(g_liveStats.low1Fps, 0) : L"—",
        frames && g_fastStats.presentIntervals ? FormatNumber(g_fastStats.avgFrameTimeMs, 1) + L" ms" : L"—"};
    const int gap = Ui(4);
    const int tileW = (client.right - gap * 2) / 3;
    for (int i = 0; i < 3; ++i) {
        RECT tile{i * (tileW + gap), 0, i == 2 ? client.right : i * (tileW + gap) + tileW, client.bottom};
        RoundFill(dc, tile, SurfaceBg(), SurfaceBg(), Ui(6));
        RECT caption{tile.left + Ui(8), tile.top + Ui(3), tile.right - Ui(6), tile.top + Ui(16)};
        SelectObject(dc, g_captionFont);
        SetTextColor(dc, MutedColor());
        DrawTextW(dc, captions[static_cast<size_t>(i)], -1, &caption, DT_LEFT | DT_TOP | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);
        RECT value{tile.left + Ui(8), tile.top + Ui(14), tile.right - Ui(6), tile.bottom - Ui(1)};
        SelectObject(dc, g_tileFont);
        SetTextColor(dc, frames ? TextColor() : MutedColor());
        DrawTextW(dc, values[static_cast<size_t>(i)].c_str(), -1, &value, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);
    }
}

// Caption row above the plot: "Frame time" left, the dashed target and its value right,
// so nothing covers the line.
void PaintSparkline(HDC dc, const RECT& client) {
    RoundFill(dc, client, SurfaceBg(), SurfaceBg(), Ui(6));
    HGDIOBJ old = SelectObject(dc, g_captionFont);
    TEXTMETRICW metrics{}; GetTextMetricsW(dc, &metrics);
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, MutedColor());
    RECT caption{client.left + Ui(8), client.top + Ui(4), client.right - Ui(8), client.top + Ui(4) + metrics.tmHeight};
    DrawTextW(dc, L"Frame time", -1, &caption, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
    const std::wstring target = L"Target " + FormatNumber(GraphTargetMs(), 1) + L" ms";
    SIZE textSize{}; GetTextExtentPoint32W(dc, target.c_str(), static_cast<int>(target.size()), &textSize);
    DrawTextW(dc, target.c_str(), -1, &caption, DT_RIGHT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
    {
        // Swatch: three whole dashes, as drawn on the plot.
        const int dash = std::max(2, Ui(4)), gap = std::max(2, Ui(3));
        const int swatchR = caption.right - textSize.cx - Ui(6);
        DashedLine(dc, swatchR - core::DashedWidth(3, dash, gap), swatchR, (caption.top + caption.bottom) / 2, dash, gap, std::max(1, Ui(1)), MutedColor());
    }
    RECT graph{client.left + Ui(6), caption.bottom + Ui(4), client.right - Ui(6), client.bottom - Ui(4)};
    GraphStyle style;
    style.line = AccentColor();
    style.target = MutedColor();
    style.text = MutedColor();
    if (!g_settings.darkMode) { style.slow = RGB(176, 112, 0); style.clip = RGB(196, 43, 43); }
    DrawFrameTimeGraph(dc, graph, g_uiDpi, kLiveWindowSeconds, g_captionFont, style);
    SelectObject(dc, old);
}

void PaintLiveBadge(HDC dc, const RECT& client) {
    const bool live = g_monitoring && g_sessionPid;
    const wchar_t* text = !g_monitoring ? L"Paused" : live ? L"Live" : L"Idle";
    const COLORREF dot = !g_monitoring ? FlickerRiskColorOnPage(core::FlickerRisk::Moderate) : live ? FlickerRiskColorOnPage(core::FlickerRisk::Low) : MutedColor();
    const int size = Ui(8);
    const int cy = (client.top + client.bottom) / 2;
    HBRUSH brush = CreateSolidBrush(dot);
    HPEN pen = CreatePen(PS_SOLID, 1, dot);
    HGDIOBJ oldBrush = SelectObject(dc, brush), oldPen = SelectObject(dc, pen);
    Ellipse(dc, client.left + Ui(2), cy - size / 2, client.left + Ui(2) + size, cy + size / 2);
    SelectObject(dc, oldBrush); SelectObject(dc, oldPen);
    DeleteObject(brush); DeleteObject(pen);
    SelectObject(dc, g_uiFont);
    SetTextColor(dc, MutedColor());
    RECT label = client; label.left += Ui(2) + size + Ui(6);
    DrawTextW(dc, text, -1, &label, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
}

LRESULT CALLBACK CustomPaintSubclassProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam, UINT_PTR, DWORD_PTR) {
    if (message == WM_ERASEBKGND) return 1;
    if (message == WM_PAINT) {
        PAINTSTRUCT ps{};
        HDC dc = BeginPaint(window, &ps);
        const int id = GetDlgCtrlID(window);
        PaintBuffered(window, dc, [&](HDC memory, const RECT& client) {
            if (id == kIdTiles) PaintTiles(memory, client);
            else if (id == kIdSparkline) PaintSparkline(memory, client);
            else if (id == kIdLiveBadge) PaintLiveBadge(memory, client);
        });
        EndPaint(window, &ps);
        return 0;
    }
    return DefSubclassProc(window, message, wParam, lParam);
}

void UpdateHeader() {
    if (!g_controls.gameName) return;
    std::wstring name;
    if (g_pinnedPid) name = g_pinnedExe + L" · picked";
    else if (g_snapshot.valid) name = g_snapshot.title.empty() ? g_snapshot.processName : g_snapshot.title;
    else if (LimiterHasGame()) name = g_limiterExe + (LimiterGameRunning() ? L"" : L" · closed");
    else name = L"No game yet";
    // Click to pick another running app. Shorten the name, never the ▾.
    {
        RECT r{}; GetClientRect(g_controls.gameName, &r);
        const int room = r.right - TextWidth(L"  ▾", g_uiFont);
        if (r.right > 0 && TextWidth(name.c_str(), g_uiFont) > room) {
            while (name.size() > 1 && TextWidth((name + L"…").c_str(), g_uiFont) > room) name.pop_back();
            name += L"…";
        }
    }
    name += L"  ▾";
    SetTextIfChanged(g_controls.gameName, name);
    if (g_controls.notGame) {
        const bool can = !NotAGameTarget().empty() && !g_pinnedPid;
        EnableControl(g_controls.notGame, can);
    }
    SetTextIfChanged(g_controls.pause, g_monitoring ? L"Pause" : L"Resume");
    InvalidateRect(g_controls.pause, nullptr, FALSE);
    InvalidateRect(g_controls.liveBadge, nullptr, FALSE);
    const std::wstring overlay = Trim(g_settings.hotkey).empty() ? std::wstring(L"Show overlay") : L"Show overlay (" + g_settings.hotkey + L")";
    SetTextIfChanged(g_controls.showOverlay, overlay);
    InvalidateRect(g_controls.showOverlay, nullptr, FALSE);
}

const wchar_t* OffTooltip() {
    return ChosenEngine() != core::LimiterEngine::Driver ? L"No cap."
                                                         : L"No cap.\nApplies on the next game start.";
}

// 1.90: the lowest cap's list. A value typed in the game's profile file gets a row of its own.
void SyncLoadCapLow(int fps) {
    HWND combo = g_controls.loadCapLow;
    if (SendMessageW(combo, CB_GETDROPPEDSTATE, 0, 0)) return;
    const int at = static_cast<int>(SendMessageW(combo, CB_GETCURSEL, 0, 0));
    if (at >= 0 && SendMessageW(combo, CB_GETITEMDATA, static_cast<WPARAM>(at), 0) == fps) return;
    std::set<int> values{40, 50, 60, 70, 80, 90, 100, 110, 120, 140, 160};
    values.insert(fps);
    SendMessageW(combo, CB_RESETCONTENT, 0, 0);
    for (int value : values) {
        const auto row = SendMessageW(combo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(LoadCapLowText(value).c_str()));
        SendMessageW(combo, CB_SETITEMDATA, static_cast<WPARAM>(row), value);
        if (value == fps) SendMessageW(combo, CB_SETCURSEL, static_cast<WPARAM>(row), 0);
    }
    InvalidateRect(combo, nullptr, TRUE);
}

void SaveLoadCapRule(const std::function<void(core::GameRule&)>& change) {
    if (!LimiterHasGame()) return;
    auto rule = RuleFor(g_limiterExe);
    change(rule);
    g_gameRules.Set(g_limiterExe, rule);
    SaveGameRules();
    ApplyGpuCut();
    UpdateLimiterUi();
    RenderOverlay();
}

void UpdateLimiterUi() {
    if (!g_controls.limiterStatus) return;
    {
        static const wchar_t* shownOffTip = nullptr;
        const wchar_t* offTip = OffTooltip();
        if (g_tooltip && offTip != shownOffTip) {
            shownOffTip = offTip;
            TOOLINFOW info{sizeof(info)};
            info.hwnd = GetParent(g_controls.modes[0]);
            info.uId = reinterpret_cast<UINT_PTR>(g_controls.modes[0]);
            info.lpszText = const_cast<wchar_t*>(offTip);
            SendMessageW(g_tooltip, TTM_UPDATETIPTEXTW, 0, reinterpret_cast<LPARAM>(&info));
        }
    }
    const bool haveGame = LimiterHasGame();
    const auto rule = haveGame ? RuleFor(g_limiterExe) : core::GameRule{};
    const int selected = rule.mode == core::LimiterMode::Recommended ? 1 : rule.mode == core::LimiterMode::Manual ? 2 : 0;
    for (int i = 0; i < 3; ++i) {
        HWND segment = g_controls.modes[static_cast<size_t>(i)];
        const bool wasSelected = GetWindowLongPtrW(segment, GWLP_USERDATA) != 0;
        SetWindowLongPtrW(segment, GWLP_USERDATA, i == selected ? 1 : 0);
        if (IsWindowEnabled(segment) != (haveGame ? TRUE : FALSE)) EnableWindow(segment, haveGame);
        else if (wasSelected != (i == selected)) InvalidateRect(segment, nullptr, FALSE);
    }
    const auto chosen = ChosenEngine();
    const int engine = chosen == core::LimiterEngine::Live ? 0 : chosen == core::LimiterEngine::Game ? 2 : 1;
    SetTextIfChanged(g_controls.capLabel, haveGame && UsingGameLimiter() ? L"Target" : L"Cap");
    for (int i = 0; i < 3; ++i) {
        HWND segment = g_controls.engines[static_cast<size_t>(i)];
        const bool wasSelected = GetWindowLongPtrW(segment, GWLP_USERDATA) != 0;
        SetWindowLongPtrW(segment, GWLP_USERDATA, i == engine ? 1 : 0);
        const bool enable = haveGame && rule.mode != core::LimiterMode::Off;
        if (IsWindowEnabled(segment) != (enable ? TRUE : FALSE)) EnableWindow(segment, enable);
        else if (wasSelected != (i == engine)) InvalidateRect(segment, nullptr, FALSE);
    }
    const bool pacingOn = haveGame && rule.mode != core::LimiterMode::Off && engine == 0 && UsingLive();
    const int pacing = EffectivePacing();
    InvalidateRect(g_controls.pacingLabel, nullptr, TRUE);   // Its color follows the row (ColorStatic).
    for (int i = 0; i < 3; ++i) {
        HWND segment = g_controls.pacings[static_cast<size_t>(i)];
        const bool enable = pacingOn && (i != core::kPacingNvidia || pacing == core::kPacingNvidia || NvidiaPacingPossible());
        if (IsWindowEnabled(segment) != (enable ? TRUE : FALSE)) EnableWindow(segment, enable);
    }
    // Laid out again once the NVIDIA driver has answered: the row gets its third choice.
    if (HWND third = g_controls.pacings[core::kPacingNvidia]; NvidiaDriverHere() != ((GetWindowLongPtrW(third, GWL_STYLE) & WS_VISIBLE) != 0)) {
        SetVisible(third, NvidiaDriverHere());
        if (g_settingsWindow) LayoutSettingsControls(g_settingsWindow);
    }
    if (g_controls.loadCap) {
        for (HWND control : {g_controls.loadCap, g_controls.loadCapLow})
            if (IsWindowEnabled(control) != (pacingOn ? TRUE : FALSE)) EnableWindow(control, pacingOn);
        static bool shownLoadCap = false;
        if (shownLoadCap != rule.loadCap) { shownLoadCap = rule.loadCap; InvalidateRect(g_controls.loadCap, nullptr, FALSE); }
        SyncLoadCapLow(rule.loadCapLow);
    }
    static int shownPacing = -1;
    if (shownPacing != pacing) {
        shownPacing = pacing;
        for (HWND segment : g_controls.pacings) InvalidateRect(segment, nullptr, FALSE);
    }
    const int high = std::max(g_limiterMaxHz, 240);
    if (static_cast<int>(SendMessageW(g_controls.capSlider, TBM_GETRANGEMAX, 0, 0)) != high) SendMessageW(g_controls.capSlider, TBM_SETRANGEMAX, TRUE, high);
    const bool manual = haveGame && rule.mode == core::LimiterMode::Manual;
    int shown = 0;
    if (manual) shown = g_capPreviewFps > 0 ? g_capPreviewFps : DesiredCapFps();
    else if (haveGame && rule.mode == core::LimiterMode::Recommended) shown = RecommendedFps();
    // 1.38: the slider works in every mode while there is a game; moving it switches to
    // Manual (HandleSlider). Off: the thumb rests on the last manual cap.
    const bool off = haveGame && rule.mode == core::LimiterMode::Off;
    const int thumb = shown > 0 ? shown : off ? (rule.manualFps > 0 ? rule.manualFps : RecommendedFps()) : 0;
    if (GetCapture() != g_controls.capSlider && thumb > 0) SendMessageW(g_controls.capSlider, TBM_SETPOS, TRUE, std::clamp(thumb, 30, high));
    if ((IsWindowEnabled(g_controls.capSlider) != FALSE) != haveGame) EnableWindow(g_controls.capSlider, haveGame);
    SetTextIfChanged(g_controls.capReadout, shown > 0 ? std::to_wstring(shown) + L" fps" : off ? L"Off" : L"—");
    InvalidateRect(g_controls.capReadout, nullptr, TRUE);
    std::wstring line, tip;
    LimiterStatusText(line, tip);
    if (shown > 0 && !g_conflictCount) {
        // A cap where the NVIDIA driver doubles frames (or can flip between 1x and 2x).
        const auto advice = GsyncCapAdvice(shown);
        if (!advice.empty()) { line += L" · frame doubling"; tip = advice; }
    }
    SetTextIfChanged(g_controls.limiterStatus, line);
    if (tip != g_limiterStatusTip) {
        g_limiterStatusTip = tip;
        TOOLINFOW info{sizeof(info)};
        info.hwnd = GetParent(g_controls.limiterStatus);
        info.uId = reinterpret_cast<UINT_PTR>(g_controls.limiterStatus);
        info.lpszText = const_cast<wchar_t*>(g_limiterStatusTip.c_str());
        SendMessageW(g_tooltip, TTM_UPDATETIPTEXTW, 0, reinterpret_cast<LPARAM>(&info));
    }
    InvalidateRect(g_controls.limiterStatus, nullptr, TRUE);
    UpdateHeader();
}

void UpdatePresentationPage() {
    if (!g_controls.presentationGrade) return;
    SetTextIfChanged(g_controls.presentationGrade, PresentationHeading(g_snapshot));
    SetTextIfChanged(g_controls.presentationSummary, PresentationSummary(g_snapshot));
    const std::wstring model = PresentationModelDisplay(g_snapshot);
    const std::wstring runtime = g_snapshot.presentRuntime.empty() ? L"Unavailable" : g_snapshot.presentRuntime;
    const std::wstring mpo = g_snapshot.mpoReported ? (g_snapshot.mpoActive ? L"Active" : L"Inactive") : L"Unavailable";
    const std::wstring policy = g_snapshot.mpo.policy == spikebuster::MpoPolicy::Unknown ? std::wstring(L"Unknown") :
        core::MpoPolicyText(g_snapshot.mpo.offSetting, g_snapshot.mpoReported && g_snapshot.mpoActive);
    std::wstring collector;
    if (g_snapshot.etwState == spikebuster::EtwCollectorState::Running) collector = L"ETW running";
    else if (g_snapshot.etwState == spikebuster::EtwCollectorState::AccessDenied) collector = L"Access denied: run as administrator";
    else if (g_snapshot.etwState == spikebuster::EtwCollectorState::Failed) collector = L"ETW error " + std::to_wstring(g_snapshot.etwError);
    else collector = L"Stopped";
    const std::array<std::wstring, 5> values{model, runtime, mpo, policy, collector};
    for (size_t i = 0; i < values.size(); ++i) SetTextIfChanged(g_controls.presentationValues[i], values[i]);
    if (g_presentationOpen && g_activeTab == kAnalyzerTab && g_settingsWindow) LayoutSettingsControls(g_settingsWindow);
}

// ---------------------------------------------------------------------------
// Layout. Every size is in DIPs through Ui(), labels are measured, and each
// page except the Overview scrolls when the window is too short.
// ---------------------------------------------------------------------------

int g_placeDy = 0;   // 1.36: LayoutOverview moves everything up by the Overview's scroll position.

void Place(HWND control, int x, int y, int w, int h) {
    if (!control) return;
    y += g_placeDy;
    RECT r{};
    GetWindowRect(control, &r);
    MapWindowPoints(nullptr, GetParent(control), reinterpret_cast<POINT*>(&r), 2);
    if (r.left == x && r.top == y && r.right - r.left == w && r.bottom - r.top == h) return;
    // SWP_NOCOPYBITS (1.35): without it Windows copies the control's old pixels to its
    // new place. When a row moves further than the gap between its controls, the old
    // pixels already hold a neighbor moved there a moment before (the status dot
    // over "Not a game"), and that copy is kept as if it were current. Repaint instead.
    SetWindowPos(control, nullptr, x, y, std::max(0, w), std::max(0, h), SWP_NOZORDER | SWP_NOACTIVATE | SWP_NOCOPYBITS);
}

void SetVisible(HWND control, bool visible) {
    if (!control) return;
    const bool now = (GetWindowLongPtrW(control, GWL_STYLE) & WS_VISIBLE) != 0;
    if (now != visible) ShowWindow(control, visible ? SW_SHOWNA : SW_HIDE);
}

void SetVisible(std::initializer_list<HWND> controls, bool visible) {
    for (HWND control : controls) SetVisible(control, visible);
}

// Combo boxes size themselves to their item height: center the closed box in its row.
// Width a combo box needs to show its longest item in full: the text, its padding
// and the drop-down arrow (1.22).
// A combo box wide enough for a text `textW` wide, with its arrow and frame.
int ComboWidthForText(int textW) {
    return textW + Ui(16) + GetSystemMetricsForDpi(SM_CXVSCROLL, g_windowDpi) + 2 * GetSystemMetricsForDpi(SM_CXFIXEDFRAME, g_windowDpi) + Ui(4);
}

// G-SYNC tab: labels (the smoothing ones indented) and their lists side by side.
constexpr int kGsyncIndentDip = 26;
int GsyncLabelColumnWidth() {
    int labelW = 0;
    for (const auto& tweak : core::GsyncTweaks()) {
        const bool dependent = tweak.id == core::GsyncTweakId::SmoothingMax || tweak.id == core::GsyncTweakId::SmoothingStrength;
        labelW = std::max(labelW, UiTextWidth(tweak.label) + (dependent ? Ui(kGsyncIndentDip) : 0));
    }
    return labelW + Ui(12);
}
int GsyncSideBySideWidth() {
    int widest = 0;
    for (const auto& tweak : core::GsyncTweaks())
        for (const auto& choice : tweak.choices) widest = std::max(widest, UiTextWidth(choice.label));
    return GsyncLabelColumnWidth() + ComboWidthForText(widest);
}

int ComboFitWidth(HWND combo) {
    int widest = 0;
    const int count = static_cast<int>(SendMessageW(combo, CB_GETCOUNT, 0, 0));
    for (int i = 0; i < count; ++i) {
        std::array<wchar_t, 128> text{};
        if (SendMessageW(combo, CB_GETLBTEXTLEN, static_cast<WPARAM>(i), 0) >= static_cast<LRESULT>(text.size())) continue;
        SendMessageW(combo, CB_GETLBTEXT, static_cast<WPARAM>(i), reinterpret_cast<LPARAM>(text.data()));
        widest = std::max(widest, UiTextWidth(text.data()));
    }
    return ComboWidthForText(widest);
}

// 1.69: width a combo box needs for the item it shows now (its list drops down as wide as its longest item).
int ComboSelectedWidth(HWND combo) {
    const int at = static_cast<int>(SendMessageW(combo, CB_GETCURSEL, 0, 0));
    std::array<wchar_t, 128> text{};
    if (at >= 0 && SendMessageW(combo, CB_GETLBTEXTLEN, static_cast<WPARAM>(at), 0) < static_cast<LRESULT>(text.size()))
        SendMessageW(combo, CB_GETLBTEXT, static_cast<WPARAM>(at), reinterpret_cast<LPARAM>(text.data()));
    return ComboWidthForText(UiTextWidth(text.data()));
}

// A combo box in a row: `w` wide (callers pass ComboFitWidth where there is room), its list
// at least as wide as its longest item and tall enough for every item (up to 12) without a
// scroll bar.
void PlaceCombo(HWND combo, int x, int y, int w, int row) {
    RECT r{}; GetWindowRect(combo, &r);
    const int closed = r.bottom - r.top > 0 ? static_cast<int>(r.bottom - r.top) : row;
    const int count = std::clamp(static_cast<int>(SendMessageW(combo, CB_GETCOUNT, 0, 0)), 1, 12);
    const int listH = count * ComboListItemHeight() + 2 * GetSystemMetricsForDpi(SM_CYFIXEDFRAME, g_windowDpi) + Ui(2);
    Place(combo, x, y + std::max(0, (row - closed) / 2), w, closed + listH);
    const int dropW = std::max(w, ComboFitWidth(combo));
    if (SendMessageW(combo, CB_GETDROPPEDWIDTH, 0, 0) != dropW) SendMessageW(combo, CB_SETDROPPEDWIDTH, static_cast<WPARAM>(dropW), 0);
    SendMessageW(combo, CB_SETMINVISIBLE, static_cast<WPARAM>(count), 0);
}

int MaxTextWidth(std::initializer_list<const wchar_t*> texts, HFONT font = nullptr) {
    int widest = 0;
    for (const auto* text : texts) widest = std::max(widest, TextWidth(text, font ? font : g_uiFont));
    return widest;
}

// 2.11: the version and Check for updates, under the bottom row.
int UpdateLineH() { return UiTextHeight(); }

// Header, tiles, sparkline (68 DIP at least), limiter, cap slider, method, pacing, status, the bottom row and the update line, with 8/16 gaps.
// 1.90: and the load-based cap's row in the Experimental build.
int OverviewMinHeight() { return Ui(224) + RowH() * 5 + UiTextHeight() + Ui(2) + UpdateLineH() + (kExperimentalBuild ? RowH() + Ui(8) : 0); }

void LayoutOverviewRows(int w, int h);

// The Overview scrolls when the window is shorter than all of it (large text on a small
// screen, 1.36); otherwise it fills the page as before, with no scroll bar.
void LayoutOverview(int w, int h) {
    HWND page = g_controls.pages[kOverviewTab];
    const int full = OverviewMinHeight();
    const bool scrolls = h < full;
    auto& scroll = g_scroll[kOverviewTab];
    if (!scrolls) {
        if (GetWindowLongPtrW(page, GWL_STYLE) & WS_VSCROLL) ShowScrollBar(page, SB_VERT, FALSE);
        scroll = 0;
        g_contentHeight[kOverviewTab] = h;
        LayoutOverviewRows(w, h);
        return;
    }
    if (!(GetWindowLongPtrW(page, GWL_STYLE) & WS_VSCROLL)) ShowScrollBar(page, SB_VERT, TRUE);
    RECT client{}; GetClientRect(page, &client);
    g_contentHeight[kOverviewTab] = full;
    scroll = std::clamp(scroll, 0, std::max(0, full - static_cast<int>(client.bottom)));
    SCROLLINFO info{sizeof(info), SIF_RANGE | SIF_PAGE | SIF_POS};
    info.nMax = full - 1;
    info.nPage = static_cast<UINT>(std::max(0, static_cast<int>(client.bottom)));
    info.nPos = scroll;
    SetScrollInfo(page, SB_VERT, &info, TRUE);
    g_placeDy = -scroll;
    LayoutOverviewRows(std::max(Ui(40), static_cast<int>(client.right) - Ui(8)), full);
    g_placeDy = 0;
}

// The link is as wide as its text, the version has the rest.
void PlaceUpdateLine(int w, int y) {
    auto& c = g_controls;
    const int linkW = TextWidth(ControlText(c.updateLink), g_boldFont) + Ui(4);
    Place(c.updateLink, w - linkW, y, linkW, UpdateLineH());
    Place(c.updateLine, 0, y, std::max(0, w - linkW - Ui(8)), UpdateLineH());
}

void LayoutOverviewRows(int w, int h) {
    auto& c = g_controls;
    const int row = RowH();
    const int pauseW = ButtonW(L"Resume");
    const int badgeW = Ui(16) + UiTextWidth(L"Paused") + Ui(4);
    Place(c.pause, w - pauseW, 0, pauseW, row);
    Place(c.liveBadge, w - pauseW - Ui(8) - badgeW, 0, badgeW, row);
    const int notGameW = UiTextWidth(L"Not a game") + Ui(4);
    Place(c.notGame, w - pauseW - badgeW - Ui(16) - notGameW, 0, notGameW, row);
    Place(c.gameName, 0, 0, std::max(Ui(40), w - pauseW - badgeW - notGameW - Ui(24)), row);
    int y = row + Ui(8);
    Place(c.tiles, 0, y, w, Ui(44));
    y += Ui(44) + Ui(8);
    const int sparkH = Ui(68) + std::max(0, h - OverviewMinHeight());
    Place(c.sparkline, 0, y, w, sparkH);
    y += sparkH + Ui(16);
    const int labelW = MaxTextWidth({L"Limiter", L"Method", L"Cap", L"Target", L"Pacing"}) + Ui(12);
    Place(c.limiterLabel, 0, y, labelW, row);
    const int segW = (w - labelW) / 3;
    for (int i = 0; i < 3; ++i) Place(c.modes[static_cast<size_t>(i)], labelW + i * segW, y, i == 2 ? w - labelW - 2 * segW : segW, row);
    y += row + Ui(8);
    const int readW = Ui(64);
    Place(c.capLabel, 0, y, labelW, Ui(24));
    Place(c.capSlider, labelW, y, w - labelW - readW - Ui(4), Ui(24));
    Place(c.capReadout, w - readW, y, readW, Ui(24));
    Place(c.capEdit, w - readW, y, readW, Ui(24));
    y += Ui(24) + Ui(8);
    Place(c.engineLabel, 0, y, labelW, row);
    for (int i = 0; i < 3; ++i) Place(c.engines[static_cast<size_t>(i)], labelW + i * segW, y, i == 2 ? w - labelW - 2 * segW : segW, row);
    y += row + Ui(8);
    Place(c.pacingLabel, 0, y, labelW, row);
    const int choices = NvidiaDriverHere() ? 3 : 2, choiceW = (w - labelW) / choices;
    for (int i = 0; i < choices; ++i) Place(c.pacings[static_cast<size_t>(i)], labelW + i * choiceW, y, i == choices - 1 ? w - labelW - i * choiceW : choiceW, row);
    y += row + Ui(8);
    if (c.loadCap) {
        const int comboW = ComboWidthForText(UiTextWidth(LoadCapLowText(160).c_str()));
        Place(c.loadCap, 0, y, w - comboW - Ui(8), row);
        PlaceCombo(c.loadCapLow, w - comboW, y, comboW, row);
        y += row + Ui(8);
    }
    Place(c.limiterStatus, 0, y, w, UiTextHeight() + Ui(2));
    y = h - UpdateLineH();   // The last two rows stay at the bottom.
    PlaceUpdateLine(w, y);
    y -= Ui(8) + row;
    const int exportW = ButtonW(L"Export report");
    const int checkW = ButtonW(L"Check other apps");
    Place(c.showOverlay, 0, y, w - exportW - checkW - Ui(16), row);
    Place(c.checkOverlays, w - exportW - Ui(8) - checkW, y, checkW, row);
    Place(c.exportReport, w - exportW, y, exportW, row);
}

// Slider readouts: wide enough for the longest value at any scaling ("192 px" is 64 DIP at 300%).
int SliderReadoutWidth() { return std::max(Ui(48), MaxTextWidth({L"192 px", L"100%", L"24 pt", L"90 Hz"}) + Ui(4)); }

struct GroupDrag {
    bool pressed = false, active = false;
    core::OsdGroup group{};
    std::array<core::OsdGroup, core::kOsdGroupCount> original{};
    POINT press{};             // Screen point of the press.
    int grabY = 0;             // Pointer to the group's top, at the press.
    int groupH = 0;
    HWND ghost{};
    POINT ghostOrigin{};       // Screen position of the group's content inside the ghost.
    int shadow = 0;            // Ghost margin for the shadow.
} g_groupDrag;

std::array<int, core::kOsdGroupCount> g_groupTop{}, g_groupBottom{};    // Content coordinates (set by the layout).
std::array<int, core::kOsdGroupCount> g_groupAnimFrom{};                // Start offset of each group's slide.
ULONGLONG g_groupAnimStart = 0;
constexpr UINT_PTR kGroupAnimTimer = kGroupAnimTimerId;
constexpr ULONGLONG kGroupAnimMs = 140;

bool AnimationsOn() {
    BOOL on = TRUE;
    SystemParametersInfoW(SPI_GETCLIENTAREAANIMATION, 0, &on, 0);
    return on != FALSE;
}

// Current slide offset of a group (ease-out), for the layout.
int GroupAnimOffset(size_t g) {
    if (!g_groupAnimStart) return 0;
    const double t = std::min(1.0, static_cast<double>(GetTickCount64() - g_groupAnimStart) / kGroupAnimMs);
    const double ease = 1.0 - (1.0 - t) * (1.0 - t) * (1.0 - t);
    return static_cast<int>(std::lround(g_groupAnimFrom[g] * (1.0 - ease)));
}

int LayoutOverlayPage(int w) {
    auto& c = g_controls;
    const int row = RowH();
    int y = -g_scroll[kOverlayTab];
    const int labelW = MaxTextWidth({L"Corner", L"Layout", L"Margin", L"Text size", L"Background", L"Graph span", L"FPS number", L"Style", L"Colors", L"Updates", L"Titles"}) + Ui(12);
    const int ctrlW = std::max(Ui(140), w - labelW);
    const int readW = SliderReadoutWidth();
    const int trackW = ctrlW - readW - Ui(4);
    auto slider = [&](HWND label, HWND track, HWND readout) {
        Place(label, 0, y, labelW, row);
        Place(track, labelW, y + (row - Ui(24)) / 2, trackW, Ui(24));
        Place(readout, labelW + ctrlW - readW, y, readW, row);
        y += row + Ui(4);
    };
    // Shared by every preset: corner, margin and graph span.
    Place(c.cornerLabel, 0, y, labelW, row);
    for (int i = 0; i < 4; ++i)
        Place(c.corners[static_cast<size_t>(i)], labelW + Ui(2) + (i % 2) * Ui(32), y + Ui(4) + (i / 2) * Ui(24), Ui(28), Ui(20));
    y += Ui(52);
    slider(c.marginLabel, c.marginSlider, c.marginReadout);
    // The span buttons fill exactly the width of the slider tracks.
    Place(c.spanLabel, 0, y, labelW, row);
    for (int i = 0; i < 3; ++i) {
        const int x = labelW + i * trackW / 3;
        Place(c.spans[static_cast<size_t>(i)], x, y, labelW + (i + 1) * trackW / 3 - x, row);
    }
    y += row + Ui(4);
    // Updates: four buttons over the slider track's width, the hint under them.
    Place(c.rateLabel, 0, y, labelW, row);
    for (int i = 0; i < core::kOsdRateCount; ++i) {
        const int x = labelW + i * trackW / core::kOsdRateCount;
        Place(c.rates[static_cast<size_t>(i)], x, y, labelW + (i + 1) * trackW / core::kOsdRateCount - x, row);
    }
    y += row + Ui(2);
    {
        const int hintH = UiWrappedTextHeight(ControlText(c.rateHint), w);
        Place(c.rateHint, 0, y, w, hintH);
        y += hintH + Ui(4);
    }
    Place(c.oledShift, 0, y, w, row);
    y += row + Ui(8);
    // Style: Classic (the 1.14 overlay) or Tiles, and the tiles' colors.
    Place(c.designLabel, 0, y, labelW, row);
    Place(c.designs[0], labelW, y, trackW / 2, row);
    Place(c.designs[1], labelW + trackW / 2, y, trackW - trackW / 2, row);
    y += row + Ui(4);
    // Colors and Titles share one width: the wider of the two lists.
    const int colorListW = std::min(ctrlW, std::max({ComboFitWidth(c.tileTheme), ComboFitWidth(c.hwTitle), trackW / 2}));
    Place(c.tileThemeLabel, 0, y, labelW, row);
    PlaceCombo(c.tileTheme, labelW, y, colorListW, row);
    y += row + Ui(4);
    Place(c.cardsOnly, 0, y, w, row);   // Classic only (Tiles never have a panel).
    y += row + Ui(4);
    Place(c.hwTitleLabel, 0, y, labelW, row);
    PlaceCombo(c.hwTitle, labelW, y, colorListW, row);
    y += row + Ui(4);
    Place(c.brandColors, 0, y, w, row);
    y += row + Ui(16);
    // Remembered per preset: "Appearance: Standard".
    Place(c.styleHeader, 0, y, w, row);
    y += row + Ui(4);
    Place(c.layoutLabel, 0, y, labelW, row);
    {
        const int track = ctrlW, half = track / 2;   // Full width: "Two columns" must fit at the minimum window size.
        Place(c.layouts[0], labelW, y, half, row);
        Place(c.layouts[1], labelW + half, y, track - half, row);
    }
    y += row + Ui(8);
    slider(c.textLabel, c.textSlider, c.textReadout);
    slider(c.bgLabel, c.bgSlider, c.bgReadout);
    Place(c.fpsSizeLabel, 0, y, labelW, row);
    Place(c.fpsSizes[0], labelW, y, trackW / 2, row);
    Place(c.fpsSizes[1], labelW + trackW / 2, y, trackW - trackW / 2, row);
    y += row + Ui(4);
    Place(c.compactRows, 0, y, w, row);
    y += row;
    if (g_overlayTooTall) {
        const int noteH = UiWrappedTextHeight(ControlText(c.tooTall), w);
        Place(c.tooTall, 0, y + Ui(4), w, noteH);
        y += noteH + Ui(4);
    } else {
        Place(c.tooTall, 0, y, 0, 0);
    }
    y += Ui(16);
    Place(c.itemsHeader, 0, y, w, row);
    y += row + Ui(4);
    // Presets: one full-width row. A preset shows as selected while the items match it exactly.
    for (int i = 0; i < core::kOsdPresetCount; ++i) {
        const int x = i * w / core::kOsdPresetCount;
        Place(c.presets[static_cast<size_t>(i)], x, y, (i + 1) * w / core::kOsdPresetCount - x, row);
    }
    y += row;
    int widest = 0;
    for (int i = 0; i < core::kOsdItemCount; ++i) widest = std::max(widest, UiTextWidth(core::OsdItemName(static_cast<OsdItem>(i))));
    const int itemW = widest + Ui(30);
    const int columns = Ui(24) + itemW * 2 + Ui(8) <= w ? 2 : 1;
    const int itemH = std::max(Ui(24), UiTextHeight() + Ui(8));
    const int indent = Ui(24);
    const int gripW = Ui(28);
    for (size_t slot = 0; slot < g_settings.overlayOrder.size(); ++slot) {
        const core::OsdGroup group = g_settings.overlayOrder[slot];
        const size_t g = static_cast<size_t>(group);
        // A 1 DIP divider 12 DIP below the group before, then the group's own check box
        // (on, off or a dash for some), its items indented under it. While a group
        // slides (reordering), its controls are drawn `slide` away from their place.
        const int slide = GroupAnimOffset(g);
        const bool lifted = g_groupDrag.active && g_groupDrag.group == group;   // Dragged: a gap stands in.
        const int groupTop = y;
        y += Ui(12);
        Place(c.groupLines[g], 0, y + slide, w, std::max(1, Ui(1)));
        y += std::max(1, Ui(1)) + Ui(4);
        Place(c.groups[g], 0, y, 0, 0);
        {
            const auto name = ControlText(c.groupAll[g]);
            SIZE size{}; HDC dc = GetDC(c.groupAll[g]); HGDIOBJ old = SelectObject(dc, g_boldFont);
            GetTextExtentPoint32W(dc, name.c_str(), static_cast<int>(name.size()), &size);
            SelectObject(dc, old); ReleaseDC(c.groupAll[g], dc);
            Place(c.groupAll[g], 0, y + slide, std::min(w - gripW, static_cast<int>(size.cx) + Ui(36)), itemH);
        }
        Place(c.groupGrips[g], w - gripW, y + slide, gripW, itemH);   // Drag to reorder.
        g_groupHeaderY[g] = y + g_scroll[kOverlayTab];
        y += itemH;
        {
            // The group's own text size (1.22), under its check box.
            // Track and readout line up with Text size and Background above.
            const int rowH = RowH(), sizeLabelW = UiTextWidth(L"Size") + Ui(12);
            const int trackX = std::max(indent + sizeLabelW, labelW);
            Place(c.groupScaleLabels[g], indent, y + slide, trackX - indent, rowH);
            Place(c.groupScales[g], trackX, y + slide + (rowH - Ui(24)) / 2, std::max(Ui(60), labelW + trackW - trackX), Ui(24));
            Place(c.groupScaleReadouts[g], labelW + ctrlW - readW, y + slide, readW, rowH);
            y += rowH + Ui(2);
        }
        const auto items = core::OsdGroupItems(group, kOsdMotionOffered);
        const int perColumn = (static_cast<int>(items.size()) + columns - 1) / columns;
        const int itemColW = columns == 2 ? (w - indent - Ui(8)) / 2 : w - indent;
        for (size_t i = 0; i < items.size(); ++i) {
            const int col = static_cast<int>(i) / perColumn, r = static_cast<int>(i) % perColumn;
            Place(c.items[static_cast<size_t>(items[i])], indent + col * (itemColW + Ui(8)), y + r * itemH + slide, itemColW, itemH);
        }
        y += perColumn * itemH;
        if (group == core::OsdGroup::Frames) {
            // Which latencies the LATENCY rows show (any number, 1.30), and input tracking (also on the Analyzer).
            y += Ui(4);
            Place(c.latencySourceLabel, indent, y + slide, w - indent, row);
            y += row;
            // Automatic on its own row (the default), then the readings in columns, then the
            // input measuring they depend on, all at the same indent.
            const int showX = indent + Ui(8), showW = w - showX;
            Place(c.latencyShow[0], showX, y + slide, showW, itemH);
            y += itemH + Ui(4);
            const int metrics = static_cast<int>(c.latencyShow.size()) - 1;
            const int showPerColumn = (metrics + columns - 1) / columns;
            const int showColW = columns == 2 ? (showW - Ui(8)) / 2 : showW;
            for (int i = 0; i < metrics; ++i) {
                const int col = i / showPerColumn, r = i % showPerColumn;
                Place(c.latencyShow[static_cast<size_t>(i + 1)], showX + col * (showColW + Ui(8)), y + r * itemH + slide, showColW, itemH);
            }
            y += showPerColumn * itemH + Ui(8);
            Place(c.overlayLatencyInput, showX, y + slide, showW, itemH);
            y += itemH;
        }
        g_groupTop[g] = groupTop + g_scroll[kOverlayTab];
        g_groupBottom[g] = y + g_scroll[kOverlayTab];
        if (lifted) {
            // Out of sight while its copy follows the pointer; the handle keeps the mouse capture.
            Place(c.groupLines[g], 0, 0, 0, 0);
            Place(c.groupAll[g], 0, 0, 0, 0);
            Place(c.groupGrips[g], -Ui(40), 0, 1, 1);
            for (const auto item : items) Place(c.items[static_cast<size_t>(item)], 0, 0, 0, 0);
            for (HWND control : {c.groupScaleLabels[g], c.groupScales[g], c.groupScaleReadouts[g]}) Place(control, 0, 0, 0, 0);
            if (group == core::OsdGroup::Frames) { for (HWND control : {c.latencySourceLabel, c.overlayLatencyInput}) Place(control, 0, 0, 0, 0); for (HWND control : c.latencyShow) Place(control, 0, 0, 0, 0); }
        }
    }
    // Reset sits at the end of the page, after everything it resets.
    y += Ui(16);
    const int resetW = ButtonW(L"Reset to defaults");
    Place(c.resetItems, 0, y, resetW, row);
    y += row + Ui(12);
    return y + g_scroll[kOverlayTab];
}

// Buttons in one row, wrapping when the page is narrow. Returns the y below them.
int FlowButtons(std::initializer_list<HWND> buttons, int y, int w) {
    const int row = RowH();
    int x = 0;
    for (HWND button : buttons) {
        const auto text = ControlText(button);
        const int bw = ButtonW(text.c_str());
        if (x > 0 && x + bw > w) { x = 0; y += row + Ui(4); }
        Place(button, x, y, bw, row);
        x += bw + Ui(4);
    }
    return y + row;
}

int LayoutAnalyzerPage(int w) {
    auto& c = g_controls;
    const int row = RowH(), line = UiTextHeight();
    int y = -g_scroll[kAnalyzerTab];
    const int statusH = UiWrappedTextHeight(ControlText(c.analyzerStatus), w);
    Place(c.analyzerStatus, 0, y, w, statusH);
    y += statusH + Ui(8);
    Place(c.analyzerGraph, 0, y, w, Ui(120));
    y += Ui(120) + Ui(8);
    Place(c.analyzerLive, 0, y, w, StatsTableHeight());
    y += StatsTableHeight() + Ui(12);
    y = FlowButtons({c.analyzerVerify, c.analyzerExport, c.analyzerOpenLog, c.analyzerReset}, y, w) + Ui(16);
    // Latency (1.19).
    Place(c.latencyHeader, 0, y, w, row);
    y += row;
    const bool latencyOpen = g_latencyOpen;
    SetVisible({c.latencyInput, c.latencyTable, c.latencyHint, c.latencyClear}, latencyOpen);
    SetVisible({c.latencyBefore, c.latencyAfter}, latencyOpen && !LatencyAuto());
    if (latencyOpen) {
        y += Ui(8);
        Place(c.latencyInput, 0, y, w, row);
        y += row + Ui(6);
        Place(c.latencyTable, 0, y, w, LatencyTableHeight());
        UpdateLatencyTips();
        y += LatencyTableHeight() + Ui(8);
        const int hintH = UiWrappedTextHeight(ControlText(c.latencyHint), w);
        Place(c.latencyHint, 0, y, w, hintH);
        y += hintH + Ui(8);
        y = LatencyAuto() ? FlowButtons({c.latencyClear}, y, w) : FlowButtons({c.latencyBefore, c.latencyAfter, c.latencyClear}, y, w);
    }
    y += Ui(16);
    Place(c.presentationHeader, 0, y, w, row);
    y += row;
    const bool open = g_presentationOpen;
    SetVisible({c.presentationGrade, c.presentationSummary}, open);
    for (size_t i = 0; i < c.presentationLabels.size(); ++i) SetVisible({c.presentationLabels[i], c.presentationValues[i]}, open);
    if (open) {
        y += Ui(8);
        const int gradeH = UiWrappedTextHeight(ControlText(c.presentationGrade), w, g_boldFont);
        Place(c.presentationGrade, 0, y, w, gradeH);
        y += gradeH + Ui(4);
        const int summaryH = UiWrappedTextHeight(ControlText(c.presentationSummary), w);
        Place(c.presentationSummary, 0, y, w, summaryH);
        y += summaryH + Ui(8);
        const int labelW = MaxTextWidth({L"Model", L"Runtime", L"MPO", L"MPO policy", L"Collector"}) + Ui(12);
        for (size_t i = 0; i < c.presentationLabels.size(); ++i) {
            Place(c.presentationLabels[i], 0, y, labelW, line + Ui(6));
            Place(c.presentationValues[i], labelW, y, w - labelW, line + Ui(6));
            y += line + Ui(6);
        }
    }
    y += Ui(8);
    return y + g_scroll[kAnalyzerTab];
}

// ---------------------------------------------------------------------------
// G-SYNC tab: undocumented NVIDIA driver values for LFC and frame
// smoothing (core/gsync.h). Written to the adapter's driver key, backed up first,
// read once at start and when the section opens. Never on a timer.
// ---------------------------------------------------------------------------
namespace vrr = spikebuster::nvidia::vrr;

struct GsyncState {
    bool read = false;
    bool nvidia = false;
    std::wstring adapter;
    std::array<std::optional<uint32_t>, core::kGsyncTweakCount> registry{};
    std::vector<std::wstring> others;   // Values another tool changed, "name = value (meaning)".
    std::wstring error;                 // Last failed write or restart.
};
GsyncState g_gsync;

std::filesystem::path GsyncBackupPath() { return DataFolder() / L"gsync-backup.ini"; }

unsigned long long FileTimeNow() {
    FILETIME now{};
    GetSystemTimeAsFileTime(&now);
    return (static_cast<unsigned long long>(now.dwHighDateTime) << 32) | now.dwLowDateTime;
}

// When Windows last started, as a FILETIME.
unsigned long long BootFileTime() { return FileTimeNow() - GetTickCount64() * 10000ull; }

std::filesystem::path AmdBackupPath() { return DataFolder() / L"amd-backup.ini"; }

void ReadGsync() {
    vrr::SetBackupFile(GsyncBackupPath());
    flatline::othergpu::SetBackupFile(AmdBackupPath());
    const std::wstring error = g_gsync.error;
    g_gsync = {};
    g_gsync.read = true;
    g_gsync.error = error;
    const auto adapters = vrr::FindAdapters();
    g_gsync.nvidia = !adapters.empty();
    g_otherGpu = g_gsync.nvidia ? core::OtherGpu{} : flatline::othergpu::Read();
    if (!g_gsync.nvidia) return;
    g_gsync.adapter = adapters.front().name;
    const auto& tweaks = core::GsyncTweaks();
    for (size_t i = 0; i < tweaks.size(); ++i) g_gsync.registry[i] = vrr::Read(tweaks[i].valueName);
    for (const auto& watched : core::GsyncWatchedValues()) {
        const auto value = vrr::Read(watched.valueName);
        if (value && *value != watched.driverDefault)
            g_gsync.others.push_back(std::wstring(watched.valueName) + L" = " + std::to_wstring(*value) + L" (" + watched.meaning + L")");
    }
    bool save = false;
    if (!g_settings.gsyncKnown) {
        // First time: take over what the driver already has (another tool may have set it).
        for (size_t i = 0; i < tweaks.size(); ++i) g_settings.gsyncChoice[i] = core::GsyncChoiceFor(tweaks[i], g_gsync.registry[i]);
        g_settings.gsyncKnown = true;
        save = true;
    }
    // A Windows restart since the last change loaded the values.
    if (g_settings.gsyncPending && g_settings.gsyncChangedAt && BootFileTime() > g_settings.gsyncChangedAt + 600000000ull) {
        g_settings.gsyncPending = false;
        save = true;
    }
    if (save) SaveSettings();
}

// Wanted choices the driver no longer has (a clean driver install removes them).
bool GsyncMissing() {
    if (!g_gsync.nvidia) return false;
    const auto& tweaks = core::GsyncTweaks();
    for (size_t i = 0; i < tweaks.size(); ++i) {
        const int wanted = g_settings.gsyncChoice[i];
        if (wanted >= 0 && core::GsyncChoiceFor(tweaks[i], g_gsync.registry[i]) != wanted) return true;
    }
    return false;
}

bool GsyncAnyChanged() {
    for (const auto& value : g_gsync.registry) if (value) return true;
    return vrr::HasBackup();
}

uint32_t GsyncFrameSplit() {
    return core::GsyncEffective(core::GsyncTweakFor(core::GsyncTweakId::FrameDoubling),
                                g_gsync.registry[static_cast<size_t>(core::GsyncTweakId::FrameDoubling)]);
}

// Refresh rate the driver's LFC window is built from: the game's display mode, else the main display's.
double GsyncDisplayHz() {
    if (g_snapshot.valid && g_snapshot.refreshNumerator > 0)
        return static_cast<double>(g_snapshot.refreshNumerator) / std::max(1, g_snapshot.refreshDenominator);
    DEVMODEW mode{};
    mode.dmSize = sizeof(mode);
    if (EnumDisplaySettingsW(nullptr, ENUM_CURRENT_SETTINGS, &mode) && mode.dmDisplayFrequency > 1) return mode.dmDisplayFrequency;
    return 0;
}

std::wstring GsyncCapAdvice(int capFps) {
    if (capFps <= 0 || !g_gsync.nvidia) return {};
    const double hz = GsyncDisplayHz();
    if (hz <= 0) return {};
    return core::LfcCapAdvice(capFps, hz, g_settings.vrrMinHz, GsyncFrameSplit());
}

std::wstring GsyncHintText() {
    if (OtherCard()) return core::OtherGpuHint(g_otherGpu.vendor);
    return L"Less G-SYNC flicker on OLEDs, in every game.";
}

std::wstring GsyncStatusText() {
    if (!g_gsync.read) return L"Reading the driver settings…";
    if (OtherCard()) return core::OtherGpuStatus(g_otherGpu, g_settings.vrrMinHz);
    if (!g_gsync.nvidia) return L"No NVIDIA graphics card found. These settings need one.";
    std::wstring text;
    const double hz = GsyncDisplayHz();
    const double minHz = g_settings.vrrMinHz;
    if (hz > minHz * 1.05) {
        const auto nvidia = core::LfcDoubling(hz, minHz, core::kFrameSplitDefault);
        const auto lowest = core::LfcDoubling(hz, minHz, core::kFrameSplitLowest);
        text = L"Your display: " + core::FormatFps(hz) + L" Hz, G-SYNC from " + std::to_wstring(g_settings.vrrMinHz) + L" Hz (Settings > Display).\n"
             L"Frame doubling starts below:\n\u2022 NVIDIA default: " + core::FormatFps(nvidia.onFps) + L" FPS\n\u2022 Only when needed: " + core::FormatFps(lowest.onFps) + L" FPS";
        const uint32_t split = GsyncFrameSplit();
        if (split != core::kFrameSplitDefault && split != core::kFrameSplitLowest) {
            const auto custom = core::LfcDoubling(hz, minHz, split);
            text += L"\n\u2022 Value now in the driver: " + core::FormatFps(custom.onFps) + L" FPS";
        }
    }
    auto add = [&](const std::wstring& part) { if (!part.empty()) text += (text.empty() ? L"" : L"\n\n") + part; };
    if (!g_gsync.error.empty()) add(g_gsync.error);
    if (GsyncMissing()) add(L"The driver lost some of your choices. Apply again puts them back.");
    else if (g_settings.gsyncPending) add(L"Saved. Restart the graphics driver or Windows to use it.");
    if (!g_gsync.others.empty()) {
        std::wstring list;
        for (const auto& other : g_gsync.others) list += (list.empty() ? L"" : L"; ") + other;
        add(L"Also changed outside Flatline: " + list + L".");
    }
    return text;
}

// Puts the combo boxes, buttons and status text in line with the state.
void SyncFlickerControls();
void MarkExperimentalChange();

// Vulkan/OpenGL present method (1.53): the value now and the suggestion. The check box
// shows while Flatline's change is in place or the value isn't layered yet. It is checked
// while the old value is noted in this copy's Data folder (nv::PresentMethodChanged), so it
// always says what Flatline can undo; there is no setting to disagree with the driver.
void SyncPresentControls() {
    auto& c = g_controls;
    if (!c.presentStatus) return;
    const bool read = g_presentMethod >= 0;
    std::wstring status = read ? core::PresentMethodStatus(g_presentMethod)
                               : (nv::Driver().checked && !nv::Driver().available ? core::PresentMethodStatus(-1) : L"Vulkan/OpenGL present method: checking\u2026");
    if (read && g_presentMethod != static_cast<int>(core::PresentMethod::Layered))
        status += L" The box below sets it for you.";
    if (nv::PresentMethodChanged() && g_presentMethod == static_cast<int>(core::PresentMethod::Layered))
        status = L"Vulkan/OpenGL present method: Prefer layered on DXGI swapchain, set by Flatline. Uncheck to undo.";
    if (!g_presentError.empty()) status += L"\n" + g_presentError;
    SetTextIfChanged(c.presentStatus, status);
    EnableWindow(c.presentLayered, !g_presentBusy && read);
    InvalidateRect(c.presentLayered, nullptr, FALSE);
}

bool PresentToggleShown() {
    return g_presentMethod >= 0 &&
           (nv::PresentMethodChanged() || g_presentMethod != static_cast<int>(core::PresentMethod::Layered));
}

// Sets Prefer layered (the old state is recorded first) or puts the old state back.
void TogglePresentMethod() {
    if (g_presentBusy) return;
    g_presentBusy = true;
    g_presentError.clear();
    nv::RequestPresentMethod(!nv::PresentMethodChanged());
    SyncPresentControls();
}

void HandlePresentResult(const nv::DrsResult& r) {
    const bool change = r.requestedFps != 0;
    if (change) g_presentBusy = false;
    if (r.presentMethod >= 0) g_presentMethod = r.presentMethod;
    g_presentError = r.ok ? L"" : r.message;
    if (!g_settingsWindow) return;
    SyncPresentControls();
    LayoutSettingsControls(g_settingsWindow);
}

void SyncGsyncControls() {
    auto& c = g_controls;
    if (!c.gsyncStatus) return;
    const auto& tweaks = core::GsyncTweaks();
    for (size_t i = 0; i < tweaks.size(); ++i) {
        const int choice = g_gsync.nvidia ? core::GsyncChoiceFor(tweaks[i], g_gsync.registry[i]) : 0;
        SetComboSelIfChanged(c.gsyncCombos[i], choice);
    }
    const bool smoothingOn = core::GsyncEffective(core::GsyncTweakFor(core::GsyncTweakId::Smoothing),
                                                  g_gsync.registry[static_cast<size_t>(core::GsyncTweakId::Smoothing)]) == 3;
    auto enable = EnableControl;
    for (size_t i = 0; i < tweaks.size(); ++i) {
        const bool dependent = tweaks[i].id == core::GsyncTweakId::SmoothingMax || tweaks[i].id == core::GsyncTweakId::SmoothingStrength;
        enable(c.gsyncCombos[i], g_gsync.nvidia && (!dependent || smoothingOn));
        enable(c.gsyncLabels[i], g_gsync.nvidia && (!dependent || smoothingOn));
    }
    enable(c.gsyncRestart, g_gsync.nvidia);
    enable(c.gsyncDefaults, g_gsync.nvidia && GsyncAnyChanged());
    SetTextIfChanged(c.gsyncStatus, GsyncStatusText());
    SyncPresentControls();
    SyncFlickerControls();
    if (c.amdCap) InvalidateRect(c.amdCap, nullptr, FALSE);
}

void MarkGsyncChanged() {
    g_settings.gsyncPending = true;
    g_settings.gsyncChangedAt = FileTimeNow();
    g_settings.gsyncKnown = true;
}

void RefreshGsync() {
    ReadGsync();
    SyncGsyncControls();
    if (g_settingsWindow) LayoutSettingsControls(g_settingsWindow);
    UpdateLimiterUi();
}

void ApplyGsyncChoice(size_t index, int choice) {
    const auto& tweak = core::GsyncTweaks()[index];
    if (choice < 0 || choice >= static_cast<int>(tweak.choices.size())) return;
    if (core::GsyncChoiceFor(tweak, g_gsync.registry[index]) == choice) return;
    std::wstring error;
    g_gsync.error.clear();
    if (!vrr::Write(tweak.valueName, tweak.choices[static_cast<size_t>(choice)].value, error)) {
        g_gsync.error = error;
    } else {
        g_settings.gsyncChoice[index] = choice;
        MarkGsyncChanged();
    }
    SaveSettings();
    RefreshGsync();
}

// Writes every wanted choice again (after a clean driver install removed them).
void ApplyGsyncAgain() {
    const auto& tweaks = core::GsyncTweaks();
    g_gsync.error.clear();
    for (size_t i = 0; i < tweaks.size(); ++i) {
        const int wanted = g_settings.gsyncChoice[i];
        if (wanted < 0 || core::GsyncChoiceFor(tweaks[i], g_gsync.registry[i]) == wanted) continue;
        std::wstring error;
        if (!vrr::Write(tweaks[i].valueName, tweaks[i].choices[static_cast<size_t>(wanted)].value, error)) { g_gsync.error = error; break; }
        MarkGsyncChanged();
    }
    SaveSettings();
    RefreshGsync();
}

void RestoreGsyncDefaults() {
    const auto& tweaks = core::GsyncTweaks();
    g_gsync.error.clear();
    for (size_t i = 0; i < tweaks.size(); ++i) {
        if (!g_gsync.registry[i]) { g_settings.gsyncChoice[i] = 0; continue; }
        std::wstring error;
        if (!vrr::Write(tweaks[i].valueName, std::nullopt, error)) { g_gsync.error = error; break; }
        g_settings.gsyncChoice[i] = 0;
        MarkGsyncChanged();
    }
    SaveSettings();
    RefreshGsync();
}

// Restart graphics driver: asks first, restarts the NVIDIA driver so it reads the
// values, then starts a fresh Flatline (graphics handles don't survive the restart).
void RestartGraphicsDriver() {
    std::wstring content = L"All screens go black for a few seconds, and Flatline restarts. Games and videos can crash, so close them first.";
    if (g_snapshot.valid && !g_snapshot.processName.empty() && LimiterGameRunning())
        content = L"Close " + g_snapshot.processName + L" first: it is still running.\n\n" + content;
    TASKDIALOG_BUTTON buttons[] = {{IDOK, L"Restart the driver"}};
    TASKDIALOGCONFIG config{sizeof(config)};
    config.hwndParent = g_settingsWindow;
    config.dwFlags = TDF_ALLOW_DIALOG_CANCELLATION | TDF_POSITION_RELATIVE_TO_WINDOW | TDF_SIZE_TO_CONTENT;
    config.dwCommonButtons = TDCBF_CANCEL_BUTTON;
    config.pszWindowTitle = L"Flatline";
    config.pszMainIcon = TD_WARNING_ICON;
    config.pszMainInstruction = L"Restart the graphics driver now?";
    config.pszContent = content.c_str();
    config.pButtons = buttons; config.cButtons = 1; config.nDefaultButton = IDCANCEL;
    int pressed = IDCANCEL;
    if (FAILED(spikebuster::dialogs::ThemedTaskDialog(&config, &pressed, nullptr, nullptr)) || pressed != IDOK) return;
    bool needsReboot = false;
    std::wstring error;
    const bool ok = vrr::RestartAdapters(needsReboot, error);
    if (!ok) {
        g_gsync.error = error + L" Restart Windows instead to apply the settings.";
        RefreshGsync();
        return;
    }
    if (needsReboot) {
        g_gsync.error = L"Windows needs a restart to finish restarting the graphics driver.";
        RefreshGsync();
        return;
    }
    g_settings.gsyncPending = false;
    SaveSettings();
    ShellExecuteW(nullptr, L"open", (ExeFolder() / L"Flatline.exe").c_str(), L"--after-driver-restart", ExeFolder().c_str(), SW_SHOWNORMAL);
    DestroyWindow(g_settingsWindow);
}

// ---------------------------------------------------------------------------
// The update check (the link at the bottom of the Overview) and Settings > About.
// Nothing here runs on its own: the check starts only when the user clicks.
// ---------------------------------------------------------------------------

namespace updater = spikebuster::updater;

constexpr UINT kUpdateCheckedMessage = WM_APP + 7;     // lParam: new updater::CheckResult, owned by the receiver.
constexpr UINT kUpdateInstalledMessage = WM_APP + 8;   // wParam: 1 = installed; lParam: new std::wstring error.
core::UpdateWork g_updateWork = core::UpdateWork::None;
bool UpdateBusy() { return g_updateWork != core::UpdateWork::None; }
core::UpdateInfo g_updateOffer;

// 1.48: the update channel the user chose; until then, the channel of this build.
core::UpdateChannel ChosenChannel() {
    if (g_settings.updateChannel < 0) return kExperimentalBuild ? core::UpdateChannel::Experimental : core::UpdateChannel::Stable;
    return g_settings.updateChannel == 1 ? core::UpdateChannel::Experimental : core::UpdateChannel::Stable;
}

// Turns every experimental feature off and undoes its changes on this PC (1.48). Runs in both
// builds: before going back to Stable, on uninstall, and when Stable finds one still on.
// `summary` gets one line per change undone. False when something couldn't be undone.
bool RevertExperimentalFeatures(std::wstring& summary, std::wstring& error);

// 2.11: the parts of others Flatline has in it. Their licenses are in THIRD-PARTY-NOTICES.txt.
constexpr const wchar_t* kAboutCredits =
    L"PresentMon (Intel), CapFrameX, NVAPI (NVIDIA), AMD Display Library, MinHook, Vulkan-Headers, cereal, concurrentqueue, "
    L"CRT beam simulator (Mark Rejhon, Timothy Lottes) and PumboAutoHDR (Filippo Tarpini, MaxG3D).";
bool g_creditsOpen = false;

// 1.79: the check at start. At most one a day, with its own switch in About (on by default). No timer runs
// between starts: one shot after start, then at most one request on a low-priority thread with short
// timeouts. It never downloads or installs and shows no dialog: a newer build on the user's own channel
// becomes a line in About and a note on the tray icon.
constexpr UINT kAutoUpdateCheckedMessage = WM_APP + 13;   // lParam: new updater::CheckResult, owned by the receiver.
std::wstring g_updateNoticeVersion;                        // Set when the check at start found a newer build.
void SetTrayTip();

// FLATLINE_TEST_NOW (tests only, core/test_switches.h) sets this clock, so a test can step through days.
long long UnixNow() {
    static const auto testNow = core::ParseTestClock(updater::TestSwitch(L"FLATLINE_TEST_NOW"));
    return testNow ? *testNow : static_cast<long long>(std::time(nullptr));
}

// Tests that don't test this set FLATLINE_TEST_NO_AUTO_CHECK, so no test reaches GitHub.
bool AutoCheckAllowedHere() { return GetEnvironmentVariableW(L"FLATLINE_TEST_NO_AUTO_CHECK", nullptr, 0) == 0; }

// At start, once the window exists: arms the one-shot wait only when a check is due.
void ScheduleAutoUpdateCheck() {
    if (!g_settingsWindow || !AutoCheckAllowedHere()) return;
    if (!core::AutoCheckDue(g_settings.autoUpdateCheck, g_settings.lastUpdateCheck, UnixNow())) return;
    SetTimer(g_settingsWindow, kAutoCheckTimer, core::kAutoCheckDelayMs, nullptr);
}

void RunAutoUpdateCheck() {
    KillTimer(g_settingsWindow, kAutoCheckTimer);
    if (!core::AutoCheckDue(g_settings.autoUpdateCheck, g_settings.lastUpdateCheck, UnixNow())) return;
    // A game is in front, or the person is already using the update button: look again in a minute.
    if (UpdateBusy() || (g_monitoring && g_gameForeground)) {
        SetTimer(g_settingsWindow, kAutoCheckTimer, core::kAutoCheckBusyRetryMs, nullptr);
        return;
    }
    HWND target = g_settingsWindow;
    const auto channel = ChosenChannel();
    std::thread([target, channel] {
        SetThreadPriority(GetCurrentThread(), THREAD_MODE_BACKGROUND_BEGIN);   // Low CPU, I/O and memory priority.
        updater::SetQuickTimeouts(true);
        auto* result = new updater::CheckResult(updater::Check(SPIKEBUSTER_VERSION, kExperimentalBuild, channel));
        if (!PostMessageW(target, kAutoUpdateCheckedMessage, 0, reinterpret_cast<LPARAM>(result))) delete result;
    }).detach();
}

void OnAutoUpdateChecked(LPARAM lParam);

// 2.11: the bottom line of the Overview says the version; for ten seconds after something happened, that instead.
std::wstring g_updateMessage;

void SyncUpdateLine() {
    auto& c = g_controls;
    if (!c.updateLink) return;
    const std::wstring text = core::UpdateLinkText(g_updateWork, g_updateNoticeVersion);
    const bool offer = g_updateWork == core::UpdateWork::None && !g_updateNoticeVersion.empty();
    SendMessageW(c.updateLink, WM_SETFONT, reinterpret_cast<WPARAM>(offer ? g_boldFont : g_linkFont), FALSE);
    EnableControl(c.updateLink, !UpdateBusy());
    SetTextIfChanged(c.updateLine, g_updateMessage.empty() ? FLATLINE_TITLE_W : g_updateMessage);
    if (ControlText(c.updateLink) != text) {
        SetWindowTextW(c.updateLink, text.c_str());
        if (g_settingsWindow && g_activeTab == kOverviewTab) LayoutSettingsControls(g_settingsWindow);
    }
    InvalidateRect(c.updateLink, nullptr, TRUE);
}

void ShowUpdateMessage(const std::wstring& text) {
    g_updateMessage = text;
    if (g_settingsWindow) {
        KillTimer(g_settingsWindow, kUpdateLineTimer);
        // Stays while Flatline downloads.
        if (!text.empty() && !UpdateBusy()) SetTimer(g_settingsWindow, kUpdateLineTimer, 10000, nullptr);
    }
    SyncUpdateLine();
}

// The version an update check found, or empty. It stays in the link until Flatline closes.
void NoteNewerVersion(const std::wstring& version) {
    g_updateNoticeVersion = version;
    SyncUpdateLine();
    SetTrayTip();
}

void CheckForUpdates() {
    if (UpdateBusy()) return;
    g_updateWork = core::UpdateWork::Checking;
    ShowUpdateMessage(L"");
    ScrollPage(kOverviewTab, g_contentHeight[kOverviewTab]);   // The answer shows in the last line.
    HWND target = g_settingsWindow;
    const auto channel = ChosenChannel();
    std::thread([target, channel] {
        auto* result = new updater::CheckResult(updater::Check(SPIKEBUSTER_VERSION, kExperimentalBuild, channel));
        if (!PostMessageW(target, kUpdateCheckedMessage, 0, reinterpret_cast<LPARAM>(result))) delete result;
    }).detach();
}

void OnAutoUpdateChecked(LPARAM lParam) {
    std::unique_ptr<updater::CheckResult> result(reinterpret_cast<updater::CheckResult*>(lParam));
    using State = updater::CheckResult::State;
    if (result->state == State::Error) return;   // Offline or GitHub down: silent, and tried again at the next start.
    g_settings.lastUpdateCheck = UnixNow();     // An answer counts as the day's check.
    ScheduleSave();
    const auto offer = result->state == State::Newer ? core::UpdateOffer::Newer
                     : result->state == State::SwitchChannel ? core::UpdateOffer::SwitchChannel : core::UpdateOffer::None;
    if (!core::AutoNoticeWanted(offer) || UpdateBusy()) return;
    NoteNewerVersion(Widen(result->info.version) + (ChosenChannel() == core::UpdateChannel::Experimental && !result->noExperimentalFeatures ? L" Experimental" : L""));
}

// Settings > About > Check at startup. Turning it off keeps the date of the last check.
void ToggleAutoUpdateCheck() {
    g_settings.autoUpdateCheck = !g_settings.autoUpdateCheck;
    if (!g_settings.autoUpdateCheck) KillTimer(g_settingsWindow, kAutoCheckTimer);
    SaveSettings();
    if (g_controls.aboutAuto) InvalidateRect(g_controls.aboutAuto, nullptr, FALSE);
}

void InstallUpdate(const core::UpdateInfo& info) {
    g_updateWork = core::UpdateWork::Downloading;
    ShowUpdateMessage(L"Downloading Flatline " + Widen(info.version) + L"…");
    SaveSettings();   // The update backs up the settings as they are now.
    HWND target = g_settingsWindow;
    const auto folder = ExeFolder();
    const auto profiles = ProfilesFolder();
    std::thread([target, info, folder, profiles] {
        auto* error = new std::wstring;
        const bool ok = updater::Install(info, folder, profiles, *error);
        if (!PostMessageW(target, kUpdateInstalledMessage, ok ? 1 : 0, reinterpret_cast<LPARAM>(error))) delete error;
    }).detach();
}

void OnUpdateChecked(LPARAM lParam) {
    std::unique_ptr<updater::CheckResult> result(reinterpret_cast<updater::CheckResult*>(lParam));
    g_updateWork = core::UpdateWork::None;
    SyncUpdateLine();
    TASKDIALOGCONFIG config{sizeof(config)};
    config.dwFlags = TDF_ALLOW_DIALOG_CANCELLATION | TDF_SIZE_TO_CONTENT;
    config.hwndParent = IsWindowVisible(g_settingsWindow) ? g_settingsWindow : nullptr;
    config.pszWindowTitle = L"Flatline updates";
    if (result->state == updater::CheckResult::State::Error) { ShowUpdateMessage(result->message); return; }
    if (result->state == updater::CheckResult::State::UpToDate) {
        NoteNewerVersion(L"");
        ShowUpdateMessage(result->noExperimentalFeatures ? L"Up to date. Nothing experimental right now." : L"Up to date");
        return;
    }
    g_updateOffer = result->info;
    // 1.70: an Experimental channel with no experimental features gives Stable, so it reads as Stable.
    const bool toExperimental = ChosenChannel() == core::UpdateChannel::Experimental && !result->noExperimentalFeatures;
    const bool backToStable = result->state == updater::CheckResult::State::SwitchChannel && !toExperimental;
    const std::wstring version = Widen(result->info.version) + (toExperimental ? L" Experimental" : L"");
    std::wstring title, content = L"You have " FLATLINE_TITLE_W L".";
    if (backToStable) {
        // 1.48: offered even when Stable's version is the same or lower.
        title = L"Go back to Stable " + version + L"?";
        content = L"You have " FLATLINE_TITLE_W L".\n\n" + (result->noExperimentalFeatures ? core::NoExperimentalText() + L"\n\n" : std::wstring()) +
                  L"This turns off every experimental feature, undoes its changes and installs Stable " + version + L" in this folder. Flatline restarts. Your settings are backed up first.";
    } else {
        if (result->state == updater::CheckResult::State::Newer) NoteNewerVersion(version);
        title = L"Flatline " + version + L" is available";
        if (toExperimental && !kExperimentalBuild) {
            title = L"Switch to Flatline " + version + L"?";
            content = core::ToExperimentalText(SPIKEBUSTER_VERSION_W, Widen(result->info.version));
        }
        if (result->noExperimentalFeatures) content += L"\n\n" + core::NoExperimentalText();
        if (!result->info.notes.empty()) content += L"\n\nWhat's new:\n" + Widen(result->info.notes);
        content += L"\n\nFlatline restarts. Your settings are backed up first.";
    }
    enum { kInstall = 100, kNotNow = 101 };
    const std::wstring installText = backToStable ? L"Go back to Stable" : toExperimental && !kExperimentalBuild ? L"Install Experimental" : L"Install update";
    TASKDIALOG_BUTTON buttons[] = {{kInstall, installText.c_str()}, {kNotNow, L"Not now"}};
    config.pszMainIcon = TD_INFORMATION_ICON;
    config.pszMainInstruction = title.c_str();
    config.pszContent = content.c_str();
    config.pButtons = buttons; config.cButtons = 2; config.nDefaultButton = kInstall;
    int pressed = kNotNow;
    if (FAILED(spikebuster::dialogs::ThemedTaskDialog(&config, &pressed, nullptr, nullptr)) || pressed != kInstall) return;
    if (backToStable) {
        std::wstring summary, error;
        if (!RevertExperimentalFeatures(summary, error)) {
            TASKDIALOGCONFIG warn{sizeof(warn)};
            warn.dwFlags = TDF_ALLOW_DIALOG_CANCELLATION | TDF_SIZE_TO_CONTENT;
            warn.hwndParent = config.hwndParent;
            warn.dwCommonButtons = TDCBF_OK_BUTTON;
            warn.pszWindowTitle = L"Flatline updates";
            warn.pszMainIcon = TD_WARNING_ICON;
            warn.pszMainInstruction = L"Still on Experimental";
            const std::wstring text = error + L"\n\nStable was not installed. Turn off the experimental features yourself, then try again.";
            warn.pszContent = text.c_str();
            spikebuster::dialogs::ThemedTaskDialog(&warn, nullptr, nullptr, nullptr);
            return;
        }
    }
    InstallUpdate(g_updateOffer);
}

// 1.48: the Update channel list in About. Experimental asks first; nothing is downloaded
// until Check for updates.
// 2.11: under the list while this build isn't the chosen channel's.
bool ChannelNoteShown() { return ChosenChannel() != (kExperimentalBuild ? core::UpdateChannel::Experimental : core::UpdateChannel::Stable); }

void SyncChannelCombo() {
    if (g_controls.aboutChannel) SendMessageW(g_controls.aboutChannel, CB_SETCURSEL, static_cast<WPARAM>(ChosenChannel()), 0);
}

void ChangeUpdateChannel(int index) {
    const auto chosen = index == 1 ? core::UpdateChannel::Experimental : core::UpdateChannel::Stable;
    if (index < 0 || chosen == ChosenChannel()) return;
    if (chosen == core::UpdateChannel::Experimental) {
        TASKDIALOGCONFIG config{sizeof(config)};
        config.dwFlags = TDF_ALLOW_DIALOG_CANCELLATION | TDF_SIZE_TO_CONTENT;
        config.hwndParent = IsWindowVisible(g_settingsWindow) ? g_settingsWindow : nullptr;
        config.pszWindowTitle = L"Flatline updates";
        config.pszMainIcon = TD_WARNING_ICON;
        config.pszMainInstruction = L"Switch to Experimental builds?";
        config.pszContent = L"Experimental builds get new features before they are widely tested. Something may not work. You can go back to Stable at any time.\n\nClick Check for updates on the Overview to get one.";
        enum { kUse = 100, kStay = 101 };
        TASKDIALOG_BUTTON buttons[] = {{kUse, L"Use Experimental"}, {kStay, L"Stay on Stable"}};
        config.pButtons = buttons; config.cButtons = 2; config.nDefaultButton = kStay;
        int pressed = kStay;
        if (FAILED(spikebuster::dialogs::ThemedTaskDialog(&config, &pressed, nullptr, nullptr)) || pressed != kUse) { SyncChannelCombo(); return; }
    }
    g_settings.updateChannel = static_cast<int>(chosen);
    SaveSettings();
    SyncChannelCombo();
    NoteNewerVersion(L"");   // Found on the other channel.
    LayoutScrollPage(kSettingsTab);
}

void OnUpdateInstalled(WPARAM wParam, LPARAM lParam) {
    std::unique_ptr<std::wstring> error(reinterpret_cast<std::wstring*>(lParam));
    g_updateWork = core::UpdateWork::None;
    std::wstring problem = *error;
    if (wParam == 1) {
        // Start the new Flatline: it waits for this one to close, then removes the old files.
        std::wstring line = Quoted(ExeFolder() / L"Flatline.exe") + L" /updated";
        STARTUPINFOW startup{sizeof(startup)};
        PROCESS_INFORMATION process{};
        const auto folder = ExeFolder().wstring();
        if (CreateProcessW(nullptr, line.data(), nullptr, nullptr, FALSE, 0, nullptr, folder.c_str(), &startup, &process)) {
            CloseHandle(process.hThread);
            CloseHandle(process.hProcess);
            DestroyWindow(g_settingsWindow);
            return;
        }
        updater::RollBack(ExeFolder());
        problem = L"The new Flatline wouldn't start, so the old version was put back.";
    }
    if (problem.empty()) problem = L"The update didn't finish.";
    ShowUpdateMessage(L"Update not installed");
    TASKDIALOGCONFIG config{sizeof(config)};
    config.dwFlags = TDF_ALLOW_DIALOG_CANCELLATION | TDF_SIZE_TO_CONTENT;
    config.hwndParent = IsWindowVisible(g_settingsWindow) ? g_settingsWindow : nullptr;
    config.dwCommonButtons = TDCBF_OK_BUTTON;
    config.pszWindowTitle = L"Flatline updates";
    config.pszMainIcon = TD_WARNING_ICON;
    config.pszMainInstruction = L"The update was not installed";
    const std::wstring content = problem + L"\n\n" FLATLINE_TITLE_W L" is unchanged.";
    config.pszContent = content.c_str();
    spikebuster::dialogs::ThemedTaskDialog(&config, nullptr, nullptr, nullptr);
}

void ShowUpdatedNotice() {
    TASKDIALOGCONFIG config{sizeof(config)};
    config.dwFlags = TDF_ALLOW_DIALOG_CANCELLATION | TDF_SIZE_TO_CONTENT;
    config.hwndParent = IsWindowVisible(g_settingsWindow) ? g_settingsWindow : nullptr;
    config.dwCommonButtons = TDCBF_OK_BUTTON;
    config.pszWindowTitle = L"Flatline updates";
    config.pszMainIcon = TD_INFORMATION_ICON;
    config.pszMainInstruction = L"Updated to " FLATLINE_TITLE_W;
    config.pszContent = L"Your settings were kept, with a backup in Data\\settings.pre-update.";
    spikebuster::dialogs::ThemedTaskDialog(&config, nullptr, nullptr, nullptr);
}

// ---------------------------------------------------------------------------
// 1.48 Experimental features (EXPERIMENTAL.md). Their settings are "exp." keys in
// settings.ini, kept as text so Stable keeps them. Their undo code is in both builds.
// ---------------------------------------------------------------------------
constexpr UINT_PTR kOverlayBlockTimer = 7;              // A watched overlay folder changed: look again 2 s later.
constexpr UINT kOverlayFolderMessage = WM_APP + 12;     // From overlayblock::Watch.
// The before/after comparison starts from the last change an experimental feature made.
void MarkExperimentalChange() { SetExpValue(kExpCompareSince, Widen(LocalTimeText())); }

std::set<core::OverlayId> ChosenOverlayIds() {
    std::set<core::OverlayId> ids;
    for (const auto& item : SplitList(ExpValue(kExpOverlayIds))) {
        try {
            const int value = std::stoi(item);
            for (const auto& b : core::BlockableOverlays())
                if (static_cast<int>(b.id) == value) ids.insert(b.id);
        } catch (...) {}
    }
    return ids;
}

void SetChosenOverlayIds(const std::set<core::OverlayId>& ids) {
    std::wstring text;
    for (const auto id : ids) text += (text.empty() ? L"" : L",") + std::to_wstring(static_cast<int>(id));
    SetExpValue(kExpOverlayIds, text);
}

void SyncExperimentalControls() {
    auto& c = g_controls;
    if (c.expOverlayBlock) InvalidateRect(c.expOverlayBlock, nullptr, FALSE);
    if (c.expBgApps) InvalidateRect(c.expBgApps, nullptr, FALSE);
    if (c.expOverlayChoose) EnableWindow(c.expOverlayChoose, ExpOn(kExpOverlayOn));
    if (c.expBgChoose) EnableWindow(c.expBgChoose, ExpOn(kExpBgAppsOn));
}

// Blocks the chosen overlays' files and unblocks the rest, then watches their folders while
// Flatline is open. Only in the Experimental build with the feature on.
void ApplyOverlayBlocks(std::wstring* summary, std::wstring* error) {
    if (!kExperimentalBuild || !ExpOn(kExpOverlayOn)) return;
    const auto chosen = ChosenOverlayIds();
    auto noted = core::ParseBlockedFiles(ExpValue(kExpOverlayFiles));
    auto isNoted = [&](const std::filesystem::path& p) {
        const auto lower = Lower(p.wstring());
        return std::any_of(noted.begin(), noted.end(), [&](const std::wstring& n) { return Lower(n) == lower; });
    };
    auto unnote = [&](const std::filesystem::path& p) {
        const auto lower = Lower(p.wstring());
        noted.erase(std::remove_if(noted.begin(), noted.end(), [&](const std::wstring& n) { return Lower(n) == lower; }), noted.end());
    };
    bool changed = false;
    const auto files = spikebuster::overlayblock::FindOverlayFiles();
    for (const auto& f : files) {
        std::wstring problem;
        const bool want = chosen.count(f.id) != 0;
        if (want && !f.blocked) {
            if (!isNoted(f.path)) noted.push_back(f.path.wstring());   // Noted first: undo finds it even if Flatline stops halfway.
            SetExpValue(kExpOverlayFiles, core::FormatBlockedFiles(noted));
            SaveSettings();
            if (spikebuster::overlayblock::Block(f.path, problem)) { changed = true; if (summary) *summary += L"\u2022 " + core::OverlayName(f.id) + L": blocked " + f.path.filename().wstring() + L"\n"; }
            else if (error) *error = problem;
        } else if (want && !isNoted(f.path)) {
            noted.push_back(f.path.wstring());
        } else if (!want && f.blocked) {
            if (spikebuster::overlayblock::Unblock(f.path, problem)) { changed = true; unnote(f.path); if (summary) *summary += L"\u2022 " + core::OverlayName(f.id) + L": allowed " + f.path.filename().wstring() + L" again\n"; }
            else if (error) *error = problem;
        }
    }
    // Noted files the search no longer finds (moved, or their overlay no longer chosen).
    for (const auto& n : std::vector<std::wstring>(noted)) {
        const std::filesystem::path p(n);
        const auto id = core::BlockableFromPath(Lower(n));
        if (id && chosen.count(*id)) continue;
        std::wstring problem;
        if (spikebuster::overlayblock::Unblock(p, problem)) unnote(p);
        else if (error) *error = problem;
    }
    SetExpValue(kExpOverlayFiles, core::FormatBlockedFiles(noted));
    if (changed) MarkExperimentalChange();
    SaveSettings();
    if (chosen.empty()) spikebuster::overlayblock::StopWatch();
    else spikebuster::overlayblock::Watch(spikebuster::overlayblock::SearchFolders(), g_settingsWindow, kOverlayFolderMessage);
}

// Removes every block Flatline set: the noted files, and any file in the usual folders that
// still carries Flatline's entry. Runs in both builds.
bool UnblockAllOverlays(std::wstring& summary, std::wstring& error) {
    spikebuster::overlayblock::StopWatch();
    std::vector<std::filesystem::path> files;
    for (const auto& n : core::ParseBlockedFiles(ExpValue(kExpOverlayFiles))) files.emplace_back(n);
    for (const auto& f : spikebuster::overlayblock::FindOverlayFiles()) if (f.blocked) files.push_back(f.path);
    std::vector<std::wstring> left;
    std::set<std::wstring> done;
    bool ok = true;
    for (const auto& f : files) {
        if (!done.insert(Lower(f.wstring())).second) continue;
        const bool was = spikebuster::overlayblock::IsBlocked(f);
        std::wstring problem;
        if (spikebuster::overlayblock::Unblock(f, problem)) { if (was) summary += L"\u2022 Allowed " + f.filename().wstring() + L" again\n"; }
        else { ok = false; error = problem; left.push_back(f.wstring()); }
    }
    SetExpValue(kExpOverlayFiles, core::FormatBlockedFiles(left));
    if (ok && !done.empty()) MarkExperimentalChange();
    return ok;
}

// At game start: the noted files should still carry the block (an overlay app may have
// replaced its file while Flatline was closed). A few permission reads, nothing else.
void RecheckOverlayBlocks() {
    if (!kExperimentalBuild || !ExpOn(kExpOverlayOn)) return;
    const auto chosen = ChosenOverlayIds();
    for (const auto& n : core::ParseBlockedFiles(ExpValue(kExpOverlayFiles))) {
        const auto id = core::BlockableFromPath(Lower(n));
        std::error_code ec;
        if (!id || !chosen.count(*id) || !std::filesystem::exists(n, ec) || spikebuster::overlayblock::IsBlocked(n)) continue;
        std::wstring problem;
        spikebuster::overlayblock::Block(n, problem);
    }
}

bool RestoreAllBackgroundApps(std::wstring& summary, std::wstring& error) {
    auto note = core::ParseBackgroundChanges(ExpValue(kExpBgAppsNote));
    if (note.empty()) return true;
    const bool ok = spikebuster::bgapps::Restore(L"", note, summary, error);
    SetExpValue(kExpBgAppsNote, core::FormatBackgroundChanges(note));
    MarkExperimentalChange();
    return ok;
}

// 1.93: FreeSync and Radeon Chill as they were before Flatline's AMD switches.
void ReadFlickerApps();
bool RestoreAmd(std::wstring& error) {
    KillTimer(g_settingsWindow, kFreeSyncTimer);
    g_freeSyncOffOn.clear();
    g_amdCapFps = 0;
    return flatline::othergpu::RestoreAll(error);
}

bool RevertExperimentalFeatures(std::wstring& summary, std::wstring& error) {
    bool ok = UnblockAllOverlays(summary, error);
    if (flatline::othergpu::HasBackup()) {
        std::wstring amdError;
        if (RestoreAmd(amdError)) summary += L"\u2022 FreeSync and Radeon Chill are back as they were\n";
        else { ok = false; error = amdError; }
    }
    SetExpValue(kExpAmdFlicker, L"");
    SetExpValue(kExpAmdCap, L"");
    if (OtherCard()) ReadFlickerApps();   // The list in use follows.
    // Motion clarity (2.05): it doesn't run in Stable, so G-SYNC goes back on in its games.
    const auto games = core::MotionFixedToUndo(g_settings.motionFixedApps, nv::FixedRefreshApps());
    std::wstring motionError;
    // Without an NVIDIA card there is nothing to put back now. What is still noted stays on the list for a later start.
    if (!nv::RestoreFixedRefreshNow(games, motionError) && g_gsync.nvidia) { ok = false; error = motionError; }
    const auto left = core::MotionFixedToUndo(g_settings.motionFixedApps, nv::FixedRefreshApps());
    g_settings.motionFixedApps.clear();
    for (const auto& game : left) g_settings.motionFixedApps += (g_settings.motionFixedApps.empty() ? L"" : L", ") + game;
    for (const auto& game : games)
        if (!InList(g_settings.motionFixedApps, game)) summary += L"\u2022 G-SYNC is back on in " + game + L" from its next start\n";
    SetExpValue(kExpMotionOn, L"");
    if (!games.empty()) {
        ReadFlickerApps();
        SyncFlickerControls();
    }
    std::wstring bgError;
    if (!RestoreAllBackgroundApps(summary, bgError)) { ok = false; error = bgError; }
    SetExpValue(kExpOverlayOn, L"");
    SetExpValue(kExpBgAppsOn, L"");
    SaveSettings();
    SyncExperimentalControls();
    return ok;
}

bool HasExperimentalChanges() {
    return !ExpValue(kExpOverlayFiles).empty() || !ExpValue(kExpBgAppsNote).empty() || flatline::othergpu::HasBackup();
}

void ShowExperimentalResult(const wchar_t* heading, const std::wstring& summary, const std::wstring& error, const wchar_t* nothing) {
    TASKDIALOGCONFIG config{sizeof(config)};
    config.dwFlags = TDF_ALLOW_DIALOG_CANCELLATION | TDF_SIZE_TO_CONTENT;
    config.hwndParent = IsWindowVisible(g_settingsWindow) ? g_settingsWindow : nullptr;
    config.dwCommonButtons = TDCBF_OK_BUTTON;
    config.pszWindowTitle = L"Flatline";
    config.pszMainIcon = error.empty() ? TD_INFORMATION_ICON : TD_WARNING_ICON;
    config.pszMainInstruction = heading;
    std::wstring text = summary.empty() ? std::wstring(nothing) : summary;
    while (!text.empty() && text.back() == L'\n') text.pop_back();
    if (!error.empty()) text += L"\n\nNot finished: " + error;
    config.pszContent = text.c_str();
    spikebuster::dialogs::ThemedTaskDialog(&config, nullptr, nullptr, nullptr);
}

// The overlay list: one command link per overlay found on this PC; each click blocks or unblocks it.
void ChooseOverlays() {
    for (;;) {
        const auto files = spikebuster::overlayblock::FindOverlayFiles();
        const auto chosen = ChosenOverlayIds();
        std::vector<std::wstring> texts;
        std::vector<TASKDIALOG_BUTTON> buttons;
        std::vector<core::OverlayId> ids;
        for (const auto& b : core::BlockableOverlays()) {
            const auto count = std::count_if(files.begin(), files.end(), [&](const auto& f) { return f.id == b.id; });
            if (!count && !chosen.count(b.id)) continue;
            const bool on = chosen.count(b.id) != 0;
            texts.push_back((on ? L"Allow " : L"Block ") + core::OverlayName(b.id) + (on ? L" again\nBlocked now." : std::wstring(L"\n") + b.stops));
            ids.push_back(b.id);
        }
        constexpr int kFirst = 400, kDone = 399;
        for (size_t i = 0; i < texts.size(); ++i) buttons.push_back({kFirst + static_cast<int>(i), texts[i].c_str()});
        buttons.push_back({kDone, L"Done"});
        TASKDIALOGCONFIG config{sizeof(config)};
        config.dwFlags = TDF_ALLOW_DIALOG_CANCELLATION | TDF_SIZE_TO_CONTENT | TDF_USE_COMMAND_LINKS;
        config.hwndParent = IsWindowVisible(g_settingsWindow) ? g_settingsWindow : nullptr;
        config.pszWindowTitle = L"Keep overlays out of games (experimental)";
        config.pszMainIcon = TD_INFORMATION_ICON;
        config.pszMainInstruction = texts.empty() ? L"No overlays found on this PC" : L"Which overlays should stay out of your games?";
        config.pszContent = texts.empty()
            ? L"Flatline looked for Steam, Discord, RTSS, OBS, Epic, EA, Ubisoft, GOG and Overwolf."
            : L"A blocked overlay can't load into any game, from the game's next start. Its own app keeps working. ReShade, Special K and your GPU's own tools are never blocked.";
        config.pButtons = buttons.data();
        config.cButtons = static_cast<UINT>(buttons.size());
        config.nDefaultButton = kDone;
        int pressed = kDone;
        if (FAILED(spikebuster::dialogs::ThemedTaskDialog(&config, &pressed, nullptr, nullptr)) || pressed < kFirst || pressed >= kFirst + static_cast<int>(ids.size())) break;
        auto next = chosen;
        const auto id = ids[static_cast<size_t>(pressed - kFirst)];
        if (next.count(id)) next.erase(id); else next.insert(id);
        SetChosenOverlayIds(next);
        std::wstring summary, error;
        ApplyOverlayBlocks(&summary, &error);
        if (!error.empty()) ShowExperimentalResult(L"Some files couldn't be changed", summary, error, L"");
    }
    SyncExperimentalControls();
}

void ChooseOverlaysFromCheck() {
    if (!kExperimentalBuild) return;
    if (!ExpOn(kExpOverlayOn)) { SetExpValue(kExpOverlayOn, L"1"); SaveSettings(); }
    ChooseOverlays();
}

void ToggleOverlayBlock() {
    if (!kExperimentalBuild) return;
    if (!ExpOn(kExpOverlayOn)) {
        SetExpValue(kExpOverlayOn, L"1");
        SaveSettings();
        ChooseOverlays();
        return;
    }
    std::wstring summary, error;
    UnblockAllOverlays(summary, error);
    SetExpValue(kExpOverlayOn, L"");
    SetExpValue(kExpOverlayIds, L"");
    SaveSettings();
    SyncExperimentalControls();
    ShowExperimentalResult(L"Overlays are allowed again", summary, error, L"Nothing was blocked.");
}

// Background RGB and sensor apps: one command link per app found; Stop asks once about fans first.
void ChooseBackgroundApps() {
    for (;;) {
        auto note = core::ParseBackgroundChanges(ExpValue(kExpBgAppsNote));
        const auto apps = spikebuster::bgapps::Find(note);
        std::vector<std::wstring> texts;
        std::vector<TASKDIALOG_BUTTON> buttons;
        std::wstring alreadyOff;
        for (const auto& a : apps) {
            int services = 0, startup = 0, on = 0;
            for (const auto& p : a.parts) { (p.kind == core::BackgroundChange::Kind::Service ? services : startup)++; on += p.on; }
            std::wstring parts;
            if (services) parts += std::to_wstring(services) + (services == 1 ? L" service" : L" services");
            if (startup) parts += (parts.empty() ? L"" : L" and ") + std::to_wstring(startup) + (startup == 1 ? L" startup entry" : L" startup entries");
            if (a.stoppedByFlatline) texts.push_back(L"Restore " + a.app + L"\nStopped by Flatline. Restore puts back exactly what was changed.");
            else if (on) texts.push_back(L"Stop " + a.app + L"\nStops " + parts + L". They stay off when Windows starts, until you restore them.");
            else { alreadyOff += (alreadyOff.empty() ? L"" : L", ") + a.app; texts.emplace_back(); }
        }
        constexpr int kFirst = 500, kDone = 499;
        for (size_t i = 0; i < texts.size(); ++i) if (!texts[i].empty()) buttons.push_back({kFirst + static_cast<int>(i), texts[i].c_str()});
        buttons.push_back({kDone, L"Done"});
        TASKDIALOGCONFIG config{sizeof(config)};
        config.dwFlags = TDF_ALLOW_DIALOG_CANCELLATION | TDF_SIZE_TO_CONTENT | TDF_USE_COMMAND_LINKS;
        config.hwndParent = IsWindowVisible(g_settingsWindow) ? g_settingsWindow : nullptr;
        config.pszWindowTitle = L"Stop RGB and sensor apps (experimental)";
        config.pszMainIcon = TD_INFORMATION_ICON;
        config.pszMainInstruction = apps.empty() ? L"No RGB or sensor apps found" : L"Which background apps should stop?";
        config.pszContent = apps.empty()
            ? L"Flatline looked for iCUE, Armoury Crate, Aura, SignalRGB, OpenRGB, Mystic Light, MSI Center, RGB Fusion, NZXT CAM, G HUB, Synapse and SteelSeries GG."
            : L"Stopping one turns off its services and startup entries. Restore puts them back.\n\nIf it controls your fans, pump or lighting, they go back to their defaults. Check your temperatures afterward.";
        const std::wstring content = std::wstring(config.pszContent) + (alreadyOff.empty() ? L"" : L"\n\nAlready off: " + alreadyOff + L".");
        config.pszContent = content.c_str();
        config.pButtons = buttons.data();
        config.cButtons = static_cast<UINT>(buttons.size());
        config.nDefaultButton = kDone;
        int pressed = kDone;
        if (FAILED(spikebuster::dialogs::ThemedTaskDialog(&config, &pressed, nullptr, nullptr)) || pressed < kFirst || pressed >= kFirst + static_cast<int>(apps.size())) break;
        const auto& app = apps[static_cast<size_t>(pressed - kFirst)];
        std::wstring summary, error;
        if (app.stoppedByFlatline) {
            spikebuster::bgapps::Restore(app.app, note, summary, error);
            SetExpValue(kExpBgAppsNote, core::FormatBackgroundChanges(note));
            MarkExperimentalChange();
            SaveSettings();
            ShowExperimentalResult((app.app + L" is restored").c_str(), summary, error, L"Nothing needed restoring.");
            continue;
        }
        {   // Every time: each app may control different hardware.
            TASKDIALOGCONFIG warn{sizeof(warn)};
            warn.dwFlags = TDF_ALLOW_DIALOG_CANCELLATION | TDF_SIZE_TO_CONTENT;
            warn.hwndParent = config.hwndParent;
            warn.pszWindowTitle = L"Flatline";
            warn.pszMainIcon = TD_WARNING_ICON;
            warn.pszContent = L"If it controls your fans, pump or lighting, they go back to their defaults: louder fans or a slower pump on some PCs.\n\nCheck your temperatures afterward. Restore puts everything back.";
            enum { kStop = 100, kCancel = 101 };
            const std::wstring stopText = L"Stop " + app.app;
            TASKDIALOG_BUTTON warnButtons[] = {{kStop, stopText.c_str()}, {kCancel, L"Cancel"}};
            warn.pButtons = warnButtons; warn.cButtons = 2; warn.nDefaultButton = kCancel;
            int answer = kCancel;
            const std::wstring heading = L"Stop " + app.app + L"?";
            warn.pszMainInstruction = heading.c_str();
            if (FAILED(spikebuster::dialogs::ThemedTaskDialog(&warn, &answer, nullptr, nullptr)) || answer != kStop) continue;
        }
        spikebuster::bgapps::Stop(app, note, summary, error);
        SetExpValue(kExpBgAppsNote, core::FormatBackgroundChanges(note));
        if (!summary.empty()) MarkExperimentalChange();
        SaveSettings();
        ShowExperimentalResult((app.app + L" is stopped").c_str(), summary, error, L"Nothing was running.");
    }
    SyncExperimentalControls();
}

void ToggleBackgroundApps() {
    if (!kExperimentalBuild) return;
    if (!ExpOn(kExpBgAppsOn)) {
        SetExpValue(kExpBgAppsOn, L"1");
        SaveSettings();
        ChooseBackgroundApps();
        return;
    }
    std::wstring summary, error;
    RestoreAllBackgroundApps(summary, error);
    SetExpValue(kExpBgAppsOn, L"");
    SaveSettings();
    SyncExperimentalControls();
    ShowExperimentalResult(L"Background apps are restored", summary, error, L"Nothing was stopped.");
}

// Before and after: from Data\sessions.csv, which Flatline already writes. Nothing new is recorded.
void ShowBeforeAfter() {
    const std::wstring since = ExpValue(kExpCompareSince);
    std::vector<core::GameComparison> games;
    if (!since.empty()) {
        std::ifstream file(SessionLogPath());
        games = core::CompareBeforeAfter(core::ParseSessionLog(file), Utf8(since));
    }
    std::wstring text;
    for (const auto& g : games) text += Widen(g.application) + L"\n" + core::ComparisonLine(g) + L"\n\n";
    while (!text.empty() && text.back() == L'\n') text.pop_back();
    if (since.empty()) text = L"Turn on one of the features above, then play as usual. Flatline compares each game's sessions before and after.";
    else if (games.empty()) text = L"No game was played for a minute or longer since your change on " + since.substr(0, 16) + L". Play as usual, then look again.";
    TASKDIALOGCONFIG config{sizeof(config)};
    config.dwFlags = TDF_ALLOW_DIALOG_CANCELLATION | TDF_SIZE_TO_CONTENT;
    config.hwndParent = IsWindowVisible(g_settingsWindow) ? g_settingsWindow : nullptr;
    config.dwCommonButtons = TDCBF_OK_BUTTON;
    config.pszWindowTitle = L"Before and after (experimental)";
    config.pszMainIcon = TD_INFORMATION_ICON;
    const std::wstring heading = since.empty() ? L"Nothing to compare yet" : L"Since your change on " + since.substr(0, 16);
    config.pszMainInstruction = heading.c_str();
    config.pszContent = text.c_str();
    config.pszExpandedInformation = L"The newest 3 to 10 sessions of a minute or longer on each side. Changes under 15% count as about the same.";
    config.pszCollapsedControlText = L"How this is measured";
    config.pszExpandedControlText = L"Hide";
    spikebuster::dialogs::ThemedTaskDialog(&config, nullptr, nullptr, nullptr);
}

// At start. Experimental build: blocks again what an overlay update may have replaced.
// Stable build: a feature left on by the Experimental build is turned off and undone.
void StartExperimentalFeatures() {
    if (kExperimentalBuild) {
        ApplyOverlayBlocks(nullptr, nullptr);
        SyncFreeSync();
        return;
    }
    const bool motion = ExpOn(kExpMotionOn) || (g_gsync.nvidia && !core::MotionFixedToUndo(g_settings.motionFixedApps, nv::FixedRefreshApps()).empty());
    if (!HasExperimentalChanges() && !motion && !ExpOn(kExpOverlayOn) && !ExpOn(kExpBgAppsOn) && !ExpOn(kExpAmdCap) && ExpValue(kExpAmdFlicker).empty()) return;
    std::wstring summary, error;
    RevertExperimentalFeatures(summary, error);
    ShowExperimentalResult(L"Experimental features were turned off",
                           L"This is the Stable build, so Flatline undid what the Experimental build changed:\n" + summary, error,
                           L"This is the Stable build, so Flatline turned off the Experimental build's features.");
}

constexpr wchar_t kAdminReasons[] =
    L"Windows asks for these rights to read frame times, load the limiter into a game, change NVIDIA settings and start with Windows. The Experimental build also uses them for overlays, RGB apps and AMD settings.\n\nFlatline installs no service or driver, and Uninstall puts everything back.";
constexpr wchar_t kAdminWithout[] =
    L"Nothing: Flatline doesn't open without administrator rights, because it couldn't measure a single frame.";

// Settings > About (1.56): why Flatline runs as administrator, and what that does and
// doesn't mean, so nobody has to take it on trust.
void ShowAdminReasons() {
    TASKDIALOGCONFIG config{sizeof(config)};
    config.dwFlags = TDF_ALLOW_DIALOG_CANCELLATION | TDF_POSITION_RELATIVE_TO_WINDOW;
    config.hwndParent = g_settingsWindow;
    config.dwCommonButtons = TDCBF_OK_BUTTON;
    config.pszWindowTitle = L"Flatline";
    config.pszMainIcon = TD_INFORMATION_ICON;
    config.pszMainInstruction = L"Why Flatline asks for administrator rights";
    config.pszContent = kAdminReasons;
    config.pszExpandedInformation = kAdminWithout;
    config.pszCollapsedControlText = L"What works without them";
    config.pszExpandedControlText = L"Hide";
    spikebuster::dialogs::ThemedTaskDialog(&config, nullptr, nullptr, nullptr);
}

HWND GuideLink(core::Guide section) { return g_controls.guides[static_cast<size_t>(section)]; }

// The Guide link at the right end of a line; returns the width it takes there.
int PlaceGuide(core::Guide section, int y, int w, int h) {
    const int linkW = UiTextWidth(L"Guide") + Ui(4);
    Place(GuideLink(section), w - linkW, y, linkW, h);
    return linkW + Ui(12);
}

int LayoutSettingsPage(int w) {
    auto& c = g_controls;
    const int row = RowH(), line = UiTextHeight();
    int y = -g_scroll[kSettingsTab];
    const int labelW = MaxTextWidth({L"Theme", L"Overlay", L"Report", L"Not a game", L"Report action", L"VRR minimum", L"Render scale", L"Folder"}) + Ui(12);
    const int ctrlW = std::max(Ui(140), w - labelW);
    const int fieldW = std::min(ctrlW, Ui(160));
    auto header = [&](int index) {
        if (index > 0) y += Ui(4);
        Place(c.sections[static_cast<size_t>(index)], 0, y, w, row);
        y += row;
        const bool open = g_sectionOpen[static_cast<size_t>(index)];
        if (open) y += Ui(8);
        return open;
    };
    auto labelRow = [&](HWND label, HWND control, int controlW, int controlH) {
        Place(label, 0, y, labelW, row);
        Place(control, labelW, y + (row - std::min(controlH, row)) / 2, controlW, controlH);
        y += row + Ui(4);
    };

    bool open = header(0);
    SetVisible({c.textSizeLabel, c.textSizeSlider, c.textSizeReadout, c.resetWindowSize}, open);
    SetVisible({c.themeLabel, c.themes[0], c.themes[1], c.themes[2], c.closeToTray, c.startWithWindows, c.openProfiles, c.storageInfo, c.uninstall}, open);
    SetVisible(c.restoreSettings, open);
    SetVisible({c.settingsCopyLabel, c.settingsCopy}, open && IsPortable());
    if (open) {
        const int segW = std::max(Ui(64), MaxTextWidth({L"Dark", L"Light"}) + Ui(24));
        Place(c.themeLabel, 0, y, labelW, row);
        // Dark and Light share a width; Match Windows is as wide as its text. Under the label when the row is too narrow.
        const int matchW = std::max(segW, UiTextWidth(L"Match Windows") + Ui(24));
        int x = labelW;
        if (labelW + segW * 2 + matchW > w) { y += row; x = 0; }
        Place(c.themes[0], x, y, segW, row);
        Place(c.themes[1], x + segW, y, segW, row);
        Place(c.themes[2], x + segW * 2, y, matchW, row);
        y += row + Ui(4);
        // Text size (1.73): a slider with 5 stops and the chosen size beside it.
        {
            const int readW = SliderReadoutWidth();
            Place(c.textSizeLabel, 0, y, labelW, row);
            Place(c.textSizeSlider, labelW, y + (row - Ui(24)) / 2, ctrlW - readW - Ui(4), Ui(24));
            Place(c.textSizeReadout, labelW + ctrlW - readW, y, readW, row);
            x = labelW;
            y += row + Ui(6);
        }
        // Reset window size (1.37): under the text sizes, lined up with them, as wide as its text.
        Place(c.resetWindowSize, x, y, std::min(w - x, UiTextWidth(L"Reset window size") + Ui(24)), row);
        y += row + Ui(8);
        Place(c.closeToTray, 0, y, w, row);
        y += row + Ui(4);
        Place(c.startWithWindows, 0, y, w, row);
        y += row + Ui(4);
        y += Ui(4);
        const int storageH = UiWrappedTextHeight(ControlText(c.storageInfo), w);
        Place(c.storageInfo, 0, y, w, storageH);
        y += storageH + Ui(10);
        if (IsPortable()) {
            const int copyLabelW = UiTextWidth(L"Settings copy") + Ui(12);
            const int copyW = ComboFitWidth(c.settingsCopy);
            if (copyLabelW + copyW <= w) {
                Place(c.settingsCopyLabel, 0, y, copyLabelW, row);
                PlaceCombo(c.settingsCopy, copyLabelW, y, copyW, row);
            } else {
                Place(c.settingsCopyLabel, 0, y, w, row);
                y += row;
                PlaceCombo(c.settingsCopy, 0, y, std::min(w, copyW), row);
            }
            y += row + Ui(8);
        }
        y = FlowButtons({c.openProfiles, c.restoreSettings}, y, w) + Ui(12);
        y = FlowButtons({c.uninstall}, y, w) + Ui(8);   // Its own row, apart from the everyday buttons; it asks before removing anything.
    }
    open = header(1);
    SetVisible({c.hotkeyLabel, c.hotkey, c.reportHotkeyLabel, c.reportHotkey, c.notGameHotkeyLabel, c.notGameHotkey, c.reportActionLabel, c.reportAction, c.inGameKeysOn}, open);
    // 1.81: the 4 in-game shortcuts show while their box is checked.
    for (size_t i = 0; i < std::size(kInGameKeys); ++i) SetVisible({c.inGameKeyLabels[i], c.inGameKeys[i]}, open && InGameKeysOn());
    if (open) {
        const int fieldH = std::min(row, UiTextHeight() + Ui(10));
        labelRow(c.hotkeyLabel, c.hotkey, fieldW, fieldH);
        labelRow(c.notGameHotkeyLabel, c.notGameHotkey, fieldW, fieldH);
        labelRow(c.reportHotkeyLabel, c.reportHotkey, fieldW, fieldH);
        Place(c.reportActionLabel, 0, y, labelW, row);
        PlaceCombo(c.reportAction, labelW, y, std::min(ctrlW, std::max(fieldW, ComboFitWidth(c.reportAction))), row);
        y += row + Ui(8);
        Place(c.inGameKeysOn, 0, y, w, row);
        y += row + Ui(4);
        if (InGameKeysOn()) {
            for (size_t i = 0; i < std::size(kInGameKeys); ++i) labelRow(c.inGameKeyLabels[i], c.inGameKeys[i], fieldW, fieldH);
            y += Ui(4);
        }
    }
    open = header(2);
    SetVisible({c.vrrLabel, c.vrrSlider, c.vrrReadout, c.vrrHint}, open);
    if (open) {
        const int readW = SliderReadoutWidth();
        Place(c.vrrLabel, 0, y, labelW, row);
        Place(c.vrrSlider, labelW, y + (row - Ui(24)) / 2, ctrlW - readW - Ui(4), Ui(24));
        Place(c.vrrReadout, labelW + ctrlW - readW, y, readW, row);
        y += row + Ui(2);
        const int hintH = UiWrappedTextHeight(ControlText(c.vrrHint), w);
        Place(c.vrrHint, 0, y, w, hintH);
        y += hintH + Ui(8);
    }
    open = header(3);
    SetVisible({c.renderScaleLabel, c.renderScale, c.exclusionsLabel, c.exclusions, c.browse,
                c.exclusionsHint, c.showBuiltIn, c.allowLabel, c.allow, c.browseAllow, c.allowHint}, open);
    if (open) {
        Place(c.renderScaleLabel, 0, y, labelW, row);
        PlaceCombo(c.renderScale, labelW, y, std::min(ctrlW, ComboFitWidth(c.renderScale)), row);
        y += row + Ui(12);
        // A list: its label, a muted line on what it does, the field, then its buttons.
        auto list = [&](HWND label, HWND hint, HWND field, int lines, HWND left, HWND add) {
            Place(label, 0, y, w, line + Ui(4));
            y += line + Ui(4);
            const int hintH = UiWrappedTextHeight(ControlText(hint), w);
            Place(hint, 0, y, w, hintH);
            y += hintH + Ui(8);
            const int editH = line * lines + Ui(8);
            Place(field, 0, y, w, editH);
            y += editH + Ui(8);
            const int addW = ButtonW(L"Add app…");
            if (left) {
                const int leftW = ButtonW(ControlText(left).c_str());
                if (leftW + Ui(8) + addW <= w) Place(left, 0, y, leftW, row);
                else { Place(left, 0, y, leftW, row); y += row + Ui(4); }
            }
            Place(add, w - addW, y, addW, row);
            y += row + Ui(12);
        };
        list(c.exclusionsLabel, c.exclusionsHint, c.exclusions, 3, c.showBuiltIn, c.browse);
        list(c.allowLabel, c.allowHint, c.allow, 2, nullptr, c.browseAllow);
        y -= Ui(4);
    }
    open = header(4);
    SetVisible({c.reportFolderLabel, c.reportFolder, c.reportBrowse, c.reportOpen, c.reportDelete}, open);
    if (open) {
        // The path right after its label, not at the page's shared label column.
        const int folderLabelW = UiTextWidth(L"Folder") + Ui(12);
        Place(c.reportFolderLabel, 0, y, folderLabelW, row);
        Place(c.reportFolder, folderLabelW, y, w - folderLabelW, row);
        y += row + Ui(4);
        y = FlowButtons({c.reportBrowse, c.reportOpen, c.reportDelete}, y, w) + Ui(8);
    }
    open = header(5);
    SetVisible({c.capNewGames, c.gpuCut, c.antiCheatLabel, c.antiCheatEngine, c.driverHint, c.removeCaps, GuideLink(core::Guide::Limiter)}, open);
    if (open) {
        Place(c.capNewGames, 0, y, w, row);
        y += row + Ui(4);
        Place(c.gpuCut, 0, y, w, row);
        y += row + Ui(8);
        Place(c.antiCheatLabel, 0, y, labelW, row);
        PlaceCombo(c.antiCheatEngine, labelW, y, std::min(ctrlW, std::max(fieldW, ComboFitWidth(c.antiCheatEngine))), row);
        y += row + Ui(8);
        const int hintH = UiWrappedTextHeight(ControlText(c.driverHint), w);
        Place(c.driverHint, 0, y, w, hintH);
        y += hintH + Ui(8);
        PlaceGuide(core::Guide::Limiter, y, w, row);
        y = FlowButtons({c.removeCaps}, y, w) + Ui(8);
    }
    if (c.powerHint) { const auto hint = PowerHintText(); if (ControlText(c.powerHint) != hint) SetWindowTextW(c.powerHint, hint.c_str()); }
    {
        // Nothing to act on with the alert off; a safeguard's own settings only while it is on.
        const bool alertOn = g_settings.powerAlertW > 0;
        auto enable = EnableControl;
        for (HWND control : {c.powerAlertAfter, c.powerAlertDelay, c.powerOverlayAlert, c.powerSound, c.powerCapGuard, c.powerClose}) enable(control, alertOn);
        for (HWND control : {c.powerCapFps, c.powerCapAfter, c.powerCapDelay}) enable(control, alertOn && g_settings.powerCapGuard);
        for (HWND control : {c.powerCloseAfter, c.powerCloseDelay, c.powerCountdownLabel, c.powerCountdown}) enable(control, alertOn && g_settings.powerCloseGuard);
    }
    open = header(6);
    SetVisible({c.powerYellowLabel, c.powerYellow, c.powerRedLabel, c.powerRed, c.powerAlertLabel, c.powerAlert, c.powerSound, c.powerCapGuard, c.powerCapFps, c.powerCapAfter, c.powerClose, c.powerHint,
                c.powerOverlayAlert, c.powerAlertAfter, c.powerAlertDelay, c.powerCapDelay, c.powerCloseAfter, c.powerCloseDelay, c.powerCountdownLabel, c.powerCountdown}, open);
    if (open) {
        int comboW = 0, timeW = 0;
        for (HWND combo : {c.powerYellow, c.powerRed, c.powerAlert, c.powerCapFps, c.powerCountdown}) comboW = std::max(comboW, ComboFitWidth(combo));
        for (HWND combo : {c.powerAlertDelay, c.powerCapDelay, c.powerCloseDelay}) timeW = std::max(timeW, ComboFitWidth(combo));
        comboW = std::min(ctrlW, comboW);
        const int checkW = std::max({labelW, MaxTextWidth({L"Lower FPS cap to"}) + Ui(36), MaxTextWidth({L"Close countdown"}) + Ui(26) + Ui(8)});
        const int afterW = MaxTextWidth({L"after"}) + Ui(8);
        // "after [10 s]" sits beside the value when it fits, else on its own line under it.
        const bool inlineTimer = checkW + comboW + Ui(8) + afterW + timeW <= w;
        auto timer = [&](HWND after, HWND delay) {
            int x = checkW + comboW + Ui(8);
            if (!inlineTimer) { y += row + Ui(4); x = checkW; }
            Place(after, x, y, afterW, row);
            PlaceCombo(delay, x + afterW, y, timeW, row);
        };
        Place(c.powerYellowLabel, 0, y, checkW, row);
        PlaceCombo(c.powerYellow, checkW, y, comboW, row);
        y += row + Ui(4);
        Place(c.powerRedLabel, 0, y, checkW, row);
        PlaceCombo(c.powerRed, checkW, y, comboW, row);
        y += row + Ui(12);   // Colors above, alert and its actions below.
        Place(c.powerAlertLabel, 0, y, checkW, row);
        PlaceCombo(c.powerAlert, checkW, y, comboW, row);
        timer(c.powerAlertAfter, c.powerAlertDelay);
        y += row + Ui(4);
        Place(c.powerOverlayAlert, 0, y, w, row);
        y += row + Ui(4);
        Place(c.powerSound, 0, y, w, row);
        y += row + Ui(4);
        Place(c.powerCapGuard, 0, y, checkW, row);
        PlaceCombo(c.powerCapFps, checkW, y, comboW, row);
        timer(c.powerCapAfter, c.powerCapDelay);
        y += row + Ui(4);
        Place(c.powerClose, 0, y, checkW, row);
        timer(c.powerCloseAfter, c.powerCloseDelay);   // Same column as the other timers.
        y += row + Ui(4);
        const int indent = Ui(26);   // Under the Close check box text.
        Place(c.powerCountdownLabel, indent, y, checkW - indent, row);
        PlaceCombo(c.powerCountdown, checkW, y, comboW, row);
        y += row + Ui(8);
        const int hintH = UiWrappedTextHeight(ControlText(c.powerHint), w);
        Place(c.powerHint, 0, y, w, hintH);
        y += hintH + Ui(8);
    }
    // 1.48: Experimental, in that build only.
    open = false;
    if (kExperimentalBuild) open = header(kExperimentalSection);
    else SetVisible(c.sections[kExperimentalSection], false);
    SetVisible({c.expHint, c.expOverlayBlock, c.expOverlayChoose, c.expBgApps, c.expBgChoose, c.expCompare, GuideLink(core::Guide::Experimental)}, open);
    if (open) {
        const int hintH = UiWrappedTextHeight(ControlText(c.expHint), w);
        Place(c.expHint, 0, y, w, hintH);
        y += hintH + Ui(8);
        const int indent = Ui(26);   // Under the check box text.
        Place(c.expOverlayBlock, 0, y, w, row);
        y += row + Ui(4);
        Place(c.expOverlayChoose, indent, y, std::min(w - indent, ButtonW(L"Choose overlays…")), row);
        y += row + Ui(10);
        Place(c.expBgApps, 0, y, w, row);
        y += row + Ui(4);
        Place(c.expBgChoose, indent, y, std::min(w - indent, ButtonW(L"Choose apps…")), row);
        y += row + Ui(14);
        PlaceGuide(core::Guide::Experimental, y, w, row);
        Place(c.expCompare, 0, y, std::min(w, ButtonW(L"Before and after…")), row);
        y += row + Ui(8);
    }
    open = header(kAboutSection);
    SetVisible({c.aboutText, c.aboutSource, c.aboutLicense, c.aboutFeedback, c.aboutSupport, c.aboutAdmin, c.aboutChannelLabel, c.aboutChannel, c.aboutAuto, c.aboutCreditsToggle}, open);
    SetVisible(c.aboutChannelNote, open && ChannelNoteShown());
    SetVisible({c.aboutCredits, c.aboutNotices}, open && g_creditsOpen);
    if (open) {
        const auto placeLinks = [&](std::initializer_list<HWND> links) {   // Side by side, wrapped where they don't fit.
            int x = 0;
            for (HWND link : links) {
                const int linkW = UiTextWidth(ControlText(link).c_str()) + Ui(4);
                if (x > 0 && x + linkW > w) { x = 0; y += line + Ui(8); }
                Place(link, x, y, std::min(w, linkW), line + Ui(4));
                x += linkW + Ui(16);
            }
            y += line + Ui(12);
        };
        const int textH = UiWrappedTextHeight(ControlText(c.aboutText), w);
        Place(c.aboutText, 0, y, w, textH);
        y += textH + Ui(6);
        placeLinks({c.aboutSource, c.aboutLicense, c.aboutFeedback});
        y = FlowButtons({c.aboutSupport, c.aboutAdmin}, y, w) + Ui(12);
        {
            // 1.48: Update channel.
            const int labelW = UiTextWidth(L"Update channel") + Ui(12);
            const int comboW = ComboFitWidth(c.aboutChannel);
            if (labelW + comboW <= w) {
                Place(c.aboutChannelLabel, 0, y, labelW, row);
                PlaceCombo(c.aboutChannel, labelW, y, comboW, row);
            } else {
                Place(c.aboutChannelLabel, 0, y, w, row);
                y += row;
                PlaceCombo(c.aboutChannel, 0, y, std::min(w, comboW), row);
            }
            y += row + Ui(8);
        }
        if (ChannelNoteShown()) {
            const int noteH = UiWrappedTextHeight(ControlText(c.aboutChannelNote), w);
            Place(c.aboutChannelNote, 0, y, w, noteH);
            y += noteH + Ui(8);
        }
        Place(c.aboutAuto, 0, y, w, row);   // 1.79
        y += row + Ui(8);
        placeLinks({c.aboutCreditsToggle});
        if (g_creditsOpen) {
            const int creditsH = UiWrappedTextHeight(ControlText(c.aboutCredits), w);
            Place(c.aboutCredits, 0, y, w, creditsH);
            y += creditsH + Ui(4);
            placeLinks({c.aboutNotices});
        }
    }
    y += Ui(8);
    return y + g_scroll[kSettingsTab];
}

// G-SYNC tab: the driver values that decide frame doubling (LFC) and smoothing.
int LayoutGsyncPage(int w) {
    auto& c = g_controls;
    const int row = RowH();
    int y = -g_scroll[kGsyncTab] + Ui(4);
    const bool missing = GsyncMissing();
    SetVisible(c.gsyncApplyAgain, missing);
    // 1.93: an AMD or Intel card shows what its driver says, and only what works there.
    const bool other = OtherCard();
    for (size_t i = 0; i < c.gsyncCombos.size(); ++i) { SetVisible(c.gsyncLabels[i], !other); SetVisible(c.gsyncCombos[i], !other); }
    for (HWND control : {c.gsyncRestart, c.gsyncDefaults, c.presentHeader, c.presentStatus}) SetVisible(control, !other);
    if (other) {
        SetVisible(c.presentLayered, false);
        const int guideW = PlaceGuide(core::Guide::Gsync, y, w, UiTextHeight());
        for (HWND text : {c.gsyncHint, c.gsyncStatus}) {
            const int textW = text == c.gsyncHint ? w - guideW : w;
            const int height = UiWrappedTextHeight(ControlText(text), textW);
            Place(text, 0, y, textW, height);
            y += height + Ui(10);
        }
    } else {
        const int hintW = w - PlaceGuide(core::Guide::Gsync, y, w, UiTextHeight());
        const int hintH = UiWrappedTextHeight(ControlText(c.gsyncHint), hintW);
        Place(c.gsyncHint, 0, y, hintW, hintH);
        y += hintH + Ui(10);
        const int gsyncLabelW = GsyncLabelColumnWidth();
        int comboW = 0, shownW = 0;
        for (HWND combo : c.gsyncCombos) { comboW = std::max(comboW, ComboFitWidth(combo)); shownW = std::max(shownW, ComboSelectedWidth(combo)); }
        // Label and list side by side when the whole list text fits (the window is made wide enough for
        // that, MinimumClientWidth). 1.69: when it is a little short (text widths differ by a few pixels
        // at large sizes and at 300%), the lists get narrower, as the choice each shows still fits, and
        // the dropped list stays as wide as its longest item. Under their labels only on a tiny window.
        // The scroll bar and the arrow of a list keep their pixel size when the text size shrinks (the window at
        // 80%, or a saved narrow width), so up to 16 DIP of a list's own padding may go before they stack.
        const bool stacked = gsyncLabelW + shownW - Ui(16) > w;
        if (!stacked) comboW = std::min(comboW, w - gsyncLabelW);
        const int indent = Ui(kGsyncIndentDip);   // Smoothing limit and strength belong to Frame smoothing, as Close countdown does under GPU power.
        for (size_t i = 0; i < c.gsyncCombos.size(); ++i) {
            const auto id = core::GsyncTweaks()[i].id;
            const int x = id == core::GsyncTweakId::SmoothingMax || id == core::GsyncTweakId::SmoothingStrength ? indent : 0;
            if (stacked) {
                // Label snug over its list, pairs apart; dependent lists indented with their labels.
                Place(c.gsyncLabels[i], x, y, w - x, UiTextHeight() + Ui(4));
                y += UiTextHeight() + Ui(6);
                PlaceCombo(c.gsyncCombos[i], x, y, std::min(w - x, comboW), row);
                y += Ui(8);
            } else {
                Place(c.gsyncLabels[i], x, y, gsyncLabelW - x, row);
                PlaceCombo(c.gsyncCombos[i], gsyncLabelW, y, comboW, row);
            }
            y += row + Ui(4);
        }
        y += Ui(4);
        const int statusH = UiWrappedTextHeight(ControlText(c.gsyncStatus), w);
        Place(c.gsyncStatus, 0, y, w, statusH);
        y += statusH + Ui(10);
        y = (missing ? FlowButtons({c.gsyncApplyAgain, c.gsyncRestart}, y, w) : FlowButtons({c.gsyncRestart}, y, w)) + Ui(20);
        y = FlowButtons({c.gsyncDefaults}, y, w) + Ui(8);   // Apart from the everyday button.
    }
    // Vulkan/OpenGL present method (1.53): its own group under a rule, like Apps that flicker.
    if (c.presentHeader && !other) {
        y += Ui(12);
        Place(c.presentHeader, 0, y, w, row);
        y += row + Ui(2);
        const int statusH = UiWrappedTextHeight(ControlText(c.presentStatus), w);
        Place(c.presentStatus, 0, y, w, statusH);
        y += statusH + Ui(8);
        const bool toggle = PresentToggleShown();
        SetVisible(c.presentLayered, toggle);
        if (toggle) {
            const int itemH = std::max(Ui(24), UiTextHeight() + Ui(8));
            Place(c.presentLayered, 0, y, w, itemH);
            y += itemH + Ui(8);
        }
    }
    // Apps that flicker (1.38): its own group under a rule.
    const bool flicker = !other || AmdSwitchesAvailable();
    for (HWND control : {c.flickerHeader, c.flickerHint, c.flickerAdd}) SetVisible(control, flicker);
    if (!flicker) {
        for (HWND check : c.flickerApps) SetVisible(check, false);
        SetVisible(c.flickerRemove, false);
        SetVisible(c.flickerStatus, false);
    } else if (c.flickerHeader) {
        y += Ui(12);
        Place(c.flickerHeader, 0, y, w, row);
        y += row + Ui(2);
        const int hintH = UiWrappedTextHeight(ControlText(c.flickerHint), w);
        Place(c.flickerHint, 0, y, w, hintH);
        y += hintH + Ui(8);
        const int itemH = std::max(Ui(24), UiTextHeight() + Ui(8));   // As the Overlay tab's check boxes.
        for (HWND check : c.flickerApps) { Place(check, 0, y, w, itemH); y += itemH; }
        SetVisible(c.flickerRemove, FlickerRemovable());
        y = FlickerRemovable() ? FlowButtons({c.flickerAdd, c.flickerRemove}, y + Ui(6), w) : FlowButtons({c.flickerAdd}, y + Ui(6), w);
        const auto status = ControlText(c.flickerStatus);
        SetVisible(c.flickerStatus, !status.empty());
        if (!status.empty()) {
            const int statusH = UiWrappedTextHeight(status, w);
            Place(c.flickerStatus, 0, y + Ui(6), w, statusH);
            y += Ui(6) + statusH;
        }
        y += Ui(8);
    }
    // Driver cap on an AMD card (1.93).
    if (c.amdCap) {
        const bool shown = AmdSwitchesAvailable();
        for (HWND control : {c.amdCapHeader, c.amdCap, c.amdCapHint}) SetVisible(control, shown);
        if (shown) {
            y += Ui(12);
            Place(c.amdCapHeader, 0, y, w, row);
            y += row + Ui(2);
            const int hintH = UiWrappedTextHeight(ControlText(c.amdCapHint), w);
            Place(c.amdCapHint, 0, y, w, hintH);
            y += hintH + Ui(8);
            const int itemH = std::max(Ui(24), UiTextHeight() + Ui(8));
            Place(c.amdCap, 0, y, w, itemH);
            y += itemH + Ui(8);
        }
    }
    y += Ui(8);
    return y + g_scroll[kGsyncTab];
}

// ---------------------------------------------------------------------------
// Motion tab (1.24): motion clarity in the game. FlatlinePacer.dll shows each game
// frame for less time and fills the rest of it with black (black frames) or a rolling
// CRT scan (Blur Busters' CRT beam simulator). See core/motion.h, core/refresh_pacing.h
// and src/pacer/motion_presenter.cpp (1.60: shown by Flatline's own thread). The
// mode and frame rate are saved per game; brightness, gamma and split screen apply
// to every game.
// ---------------------------------------------------------------------------

// 1.60: Pulsar-style isn't offered (it needs the game's own presents on a G-SYNC
// display, which the display-paced presenter doesn't do). A game saved with it runs without.
// Display (1.99) comes last: it is in the list only where MotionListed says so.
constexpr std::array<core::MotionMode, 5> kMotionModes{core::MotionMode::Off, core::MotionMode::Steady, core::MotionMode::BlackFrames, core::MotionMode::CrtBeam, core::MotionMode::Display};
constexpr std::array<int, 3> kMotionGammas{220, 240, 200};

const wchar_t* MotionModeLabel(core::MotionMode mode) {
    switch (mode) {
    case core::MotionMode::BlackFrames: return L"Black frames";
    case core::MotionMode::CrtBeam: return L"CRT beam (Blur Busters)";
    case core::MotionMode::Steady: return L"Steady motion";
    case core::MotionMode::Display: return L"With the display's strobing";
    default: return L"Off";
    }
}

double g_motionHz = 0;                       // Refresh rate the frame rate list was made for.
std::vector<core::MotionRate> g_motionRates; // What the frame rate list offers now.
core::MotionMode g_motionRatesMode = core::MotionMode::Off;

// 60 fps at 120 Hz (1.31, see display_mode.h): the display Flatline runs at
// 120 Hz for a game, and what it ran at before.
struct MotionDisplaySwitch {
    std::wstring device;
    double originalHz = 0;
    DWORD pid = 0;
    std::wstring exe;
    bool active = false;
};
MotionDisplaySwitch g_motionSwitch;
std::wstring g_motionSwitchError;     // Why the last switch failed (the Motion tab says).
DWORD g_motionSwitchFailedPid = 0;    // Not tried again for this run of the game.
std::wstring g_has120Device;          // HasRefresh cache: the display it was asked for,
int g_has120Hz = 0;                   // at which refresh rate,
bool g_has120 = false;                // and the answer.
bool g_has120Preview = false;         // --screenshots: as if the display had a 120 Hz mode.

// The refresh rate of the game's display (its current mode, as Windows reports it),
// else the display Flatline's window is on. While Flatline runs it at 120 Hz for
// a game: the rate it had before (the frame rate choices are made for that).
double MotionDisplayHz() {
    if (g_motionSwitch.active && g_motionSwitch.originalHz > 0) return g_motionSwitch.originalHz;
    if (g_snapshot.valid && g_snapshot.processId == g_limiterPid && g_snapshot.refreshNumerator > 0) {
        const int denominator = g_snapshot.refreshDenominator > 0 ? g_snapshot.refreshDenominator : 1;
        g_motionHz = static_cast<double>(g_snapshot.refreshNumerator) / denominator;
        return g_motionHz;
    }
    if (g_motionHz > 0) return g_motionHz;
    HMONITOR monitor = g_settingsWindow ? MonitorFromWindow(g_settingsWindow, MONITOR_DEFAULTTOPRIMARY) : MonitorFromPoint({0, 0}, MONITOR_DEFAULTTOPRIMARY);
    MONITORINFOEXW info{};
    info.cbSize = sizeof(info);
    DEVMODEW mode{};
    mode.dmSize = sizeof(mode);
    if (monitor && GetMonitorInfoW(monitor, &info) && EnumDisplaySettingsW(info.szDevice, ENUM_CURRENT_SETTINGS, &mode) && mode.dmDisplayFrequency > 1)
        return static_cast<double>(mode.dmDisplayFrequency);
    return 0;
}

// The display the game is on (else the one Flatline's window is on).
HMONITOR MotionMonitor() {
    if (g_snapshot.valid && g_snapshot.processId == g_limiterPid && g_snapshot.monitor) return g_snapshot.monitor;
    return g_settingsWindow ? MonitorFromWindow(g_settingsWindow, MONITOR_DEFAULTTOPRIMARY) : MonitorFromPoint({0, 0}, MONITOR_DEFAULTTOPRIMARY);
}

// The game's display also has a 120 Hz mode at its resolution (asked once per display and rate).
bool MotionDisplayHas120() {
    if (g_has120Preview || g_motionSwitch.active) return true;
    const std::wstring device = spikebuster::display::DeviceOf(MotionMonitor());
    const int hz = static_cast<int>(std::lround(MotionDisplayHz()));
    if (device != g_has120Device || hz != g_has120Hz) {
        g_has120Device = device;
        g_has120Hz = hz;
        g_has120 = !device.empty() && spikebuster::display::HasRefresh(device, core::kMotion120Hz);
    }
    return g_has120;
}

// 1.97: Auto strobes a game at whatever rate it runs. Picking a rate holds the game to it instead
// (its own frames, exactly as it drew them).
bool MotionAnyRate(const std::wstring& exe) { return core::MotionStrobes(MotionModeFor(exe)) && RuleFor(exe).motionFps == 0; }

// 120 when the game is held to 60 fps with the display at 120 Hz.
int MotionHzFor(const std::wstring& exe) {
    if (!core::MotionStrobes(MotionModeFor(exe))) return 0;
    const auto rule = RuleFor(exe);
    return rule.motionFps != 0 && rule.motionHz == core::kMotion120Hz ? core::kMotion120Hz : 0;
}

// 1.56 turned motion clarity off in every build: each added refresh was presented from
// the game's own thread, so a late game frame made the display repeat a refresh that
// lit only part of the screen (flicker at random times, beams on half the screen, frame
// drops in a 60 fps game). 1.60 rebuilt it: Flatline's own thread shows one picture per
// refresh (src/pacer/motion_presenter.cpp, core/refresh_pacing.h). It is an Experimental
// feature with its own setting, off by default; the Stable build doesn't have it. Saved
// choices stay in each game's profile; without the setting the game runs without it.
bool MotionClarityAvailable() { return kExperimentalBuild && ExpOn(kExpMotionOn); }

// Pulsar-style (3) is no longer offered.
bool MotionOffered(core::MotionMode mode) { return std::find(kMotionModes.begin(), kMotionModes.end(), mode) != kMotionModes.end(); }

core::MotionMode MotionModeFor(const std::wstring& exe) {
    if (!MotionClarityAvailable() || exe.empty()) return core::MotionMode::Off;
    const auto mode = static_cast<core::MotionMode>(RuleFor(exe).motionMode);
    return MotionOffered(mode) ? mode : core::MotionMode::Off;
}

core::MotionMode CurrentMotionMode() { return LimiterHasGame() ? MotionModeFor(g_limiterExe) : core::MotionMode::Off; }

core::MotionRate CurrentMotionRate() {
    const auto mode = CurrentMotionMode();
    if (mode == core::MotionMode::Off) return {};
    return core::PickMotionRate(mode, MotionDisplayHz(), RuleFor(g_limiterExe).motionFps, MotionHzFor(g_limiterExe), MotionDisplayHas120());
}

// Brightness setting for the mode, in percent of the game's own average; 0 = the default.
int& MotionGainSetting(core::MotionMode mode) { return mode == core::MotionMode::CrtBeam ? g_settings.motionGainCrt : g_settings.motionGainBfi; }

// The slider's position: the SDR setting, or 100% for an HDR game (which always runs at full brightness).
int MotionGainPercent(core::MotionMode mode, double ratio, bool hdr) {
    if (hdr) return 100;
    const int saved = MotionGainSetting(mode);
    const int low = static_cast<int>(std::ceil(core::MotionMinGain(mode, ratio) * 100.0 - 1e-6));
    const int value = saved > 0 ? saved : static_cast<int>(std::lround(core::MotionDefaultGain(mode, ratio, false) * 100.0));
    return std::clamp(value, low, 100);
}

// How often the screen flashes with a mode here ("72").
std::wstring MotionFlashesText(core::MotionMode mode) {
    const auto rule = LimiterHasGame() ? RuleFor(g_limiterExe) : core::GameRule{};
    const auto rate = core::PickMotionRate(mode, MotionDisplayHz(), rule.motionFps, rule.motionFps ? rule.motionHz : 0, MotionDisplayHas120());
    return rate.contentMilliHz > 0 ? core::FormatFps(std::round(rate.contentMilliHz / 1000.0)) : std::wstring(L"55 to 72");
}

// 1.99: the display motion clarity runs on, and the strobing of its own it was tested with.
std::wstring StrobeModel() {
    static std::wstring device, model;
    static ULONGLONG asked = 0;
    const auto now = spikebuster::display::DeviceOf(MotionMonitor());
    if (now != device || !asked || GetTickCount64() - asked > 10000) {   // Another display may be plugged in.
        device = now;
        asked = GetTickCount64();
        model = core::DisplayModelCode(spikebuster::display::ModelId(device));
        if (model.empty()) model = L"DISPLAY";   // Windows doesn't know its model.
    }
    return model;
}

core::DisplayStrobe StrobeHere() { return core::DisplayStrobeFor(g_settings.displayStrobes, StrobeModel()); }

// False for the one mode that needs nothing of Flatline's in the game: with G-SYNC Pulsar.
bool MotionLoads(core::MotionMode mode) {
    return (mode == core::MotionMode::Display ? core::DisplayStrobePresents(StrobeHere().kind) : mode) != core::MotionMode::Off;
}

// What Flatline's presenter runs in a game: with the display's own strobing a new picture for every flash, or nothing (Pulsar).
core::MotionMode MotionRuns(const std::wstring& exe) {
    const auto mode = MotionModeFor(exe);
    return mode == core::MotionMode::Display ? core::DisplayStrobePresents(StrobeHere().kind) : mode;
}

// The mode list offers Display once the display's strobing is set up, or while this game has it.
bool MotionListed(core::MotionMode mode) {
    return mode != core::MotionMode::Display || StrobeHere().kind != core::DisplayStrobeKind::None || CurrentMotionMode() == mode;
}

bool PulsarHere() { return CurrentMotionMode() == core::MotionMode::Display && StrobeHere().kind == core::DisplayStrobeKind::Pulsar; }

// A mode and what it shows, for the notices.
std::wstring MotionChoiceText(core::MotionMode mode, const core::MotionRate& rate) {
    if (mode == core::MotionMode::Display && StrobeHere().kind == core::DisplayStrobeKind::Pulsar) return L"G-SYNC Pulsar, with the game's own frames";
    return std::wstring(MotionModeLabel(mode)) + L" · " + core::MotionRateLabel(mode, rate);
}

// What FlatlinePacer.dll should do in a game (`exe`) on the display Flatline knows.
pc::MotionRequest MotionRequestFor(const std::wstring& exe) {
    pc::MotionRequest request;
    const auto mode = MotionRuns(exe);
    if (mode == core::MotionMode::Off) return request;
    const auto rate = core::PickMotionRate(mode, MotionDisplayHz(), RuleFor(exe).motionFps, MotionHzFor(exe), MotionDisplayHas120());
    if (rate.contentMilliHz <= 0) return request;
    request.mode = mode;
    request.contentMilliHz = rate.contentMilliHz;
    request.compare = g_settings.motionCompare;
    if (!core::MotionStrobes(mode)) return request;   // The rest is about dark refreshes.
    request.anyRate = MotionAnyRate(exe);
    request.mayStrobe = core::MotionStrobeAllowed(kExperimentalBuild, g_settings.motionStrobeWarned, mode);
    const int saved = MotionGainSetting(mode);
    request.gainMilli = saved > 0 ? saved * 10 : 0;
    request.gammaMilli = g_settings.motionGamma * 10;
    request.lcd = g_settings.motionPanel == kMotionPanelLcd;
    request.crtScan = g_settings.motionCrtScan;
    return request;
}

// What FlatlinePacer.dll should do in the game now.
pc::MotionRequest MotionWanted() {
    if (!LimiterGameRunning()) return {};
    return MotionRequestFor(g_limiterExe);
}

bool MotionWantedNow() { return MotionWanted().mode != core::MotionMode::Off; }

// Motion clarity runs in the game (or waits there for the game's window to be in front):
// while it shows, its presenter times the game's frames to the display. Not
// while the warning isn't accepted (MotionState::Checking): the limiter paces as usual then.
bool MotionRunning(const pc::HostStatus& live) {
    return live.state == pc::HostState::Running && live.processId == g_limiterPid && live.motionCapable &&
           (live.motionState == core::MotionState::Running || live.motionState == core::MotionState::Paused);
}

// ... and sets the game's pace. Not in the modes that show a game at any rate: its limiter goes on as usual.
bool MotionPaces(const pc::HostStatus& live) { return core::MotionStrobes(CurrentMotionMode()) && !MotionAnyRate(g_limiterExe) && MotionRunning(live); }

// Only for the game the limiter follows: a game Flatline joined as it started
// (OnGameStart) keeps its settings until the limiter follows it.
void ApplyMotion() {
    if (pc::AttachedProcess() != g_limiterPid) return;
    pc::SetMotion(MotionWanted());
}

// 60 fps at 120 Hz: switches the game's display to 120 Hz for game `pid`.
bool SwitchMotionDisplay(DWORD pid, const std::wstring& exe) {
    const std::wstring device = spikebuster::display::DeviceOf(MotionMonitor());
    const double before = MotionDisplayHz();
    std::wstring error;
    if (device.empty() || !spikebuster::display::SwitchRefresh(device, core::kMotion120Hz, error)) {
        g_motionSwitchError = error.empty() ? std::wstring(L"the display wasn't found") : error;
        g_motionSwitchFailedPid = pid;
        return false;
    }
    g_motionSwitch = {device, before, pid, exe, true};
    g_motionSwitchError.clear();
    g_motionHz = 0;   // Measured again from the game's display.
    return true;
}

// A game with 60 fps at 120 Hz is starting (OnGameStart): switch before it sets up its display.
void SwitchMotionDisplayAtStart(DWORD pid, const std::wstring& exe) {
    if (g_osdPreviewMode || g_motionSwitch.active || MotionHzFor(exe) != core::kMotion120Hz) return;
    if (!core::MotionOffers120(MotionDisplayHz(), MotionDisplayHas120())) return;
    SwitchMotionDisplay(pid, exe);
}

void RestoreMotionDisplay() {
    if (!g_motionSwitch.active) return;
    spikebuster::display::RestoreRefresh(g_motionSwitch.device);
    const double original = g_motionSwitch.originalHz;
    g_motionSwitch = {};
    g_motionHz = original;
}

// The display runs at 120 Hz exactly while a game that wants 60 fps at 120 Hz
// runs (and Flatline monitors); otherwise at Windows' own setting. Called on
// changes and from the limiter's once-a-second check; it does nothing unless
// one of those changes what is wanted.
void SyncMotionDisplay() {
    DWORD pid = 0;
    std::wstring exe;
    if (LimiterGameRunning()) { pid = g_limiterPid; exe = g_limiterExe; }
    else if (g_motionSwitch.active && g_motionSwitch.pid && IsProcessAlive(g_motionSwitch.pid)) { pid = g_motionSwitch.pid; exe = g_motionSwitch.exe; }
    bool wanted = g_monitoring && pid && !g_osdPreviewMode;
    if (wanted) {
        const auto mode = MotionModeFor(exe);
        wanted = mode != core::MotionMode::Off &&
                 core::PickMotionRate(mode, MotionDisplayHz(), RuleFor(exe).motionFps, MotionHzFor(exe), MotionDisplayHas120()).displayHz == core::kMotion120Hz;
    }
    if (g_motionSwitch.active && (!wanted || g_motionSwitch.pid != pid)) RestoreMotionDisplay();
    if (g_motionSwitchFailedPid && g_motionSwitchFailedPid != pid) { g_motionSwitchFailedPid = 0; g_motionSwitchError.clear(); }
    if (!wanted || g_motionSwitch.active || g_motionSwitchFailedPid == pid) return;
    SwitchMotionDisplay(pid, exe);
}

// First time on: what flickers and who shouldn't use it. True when accepted. Nothing strobes without it (core::MotionStrobeAllowed).
bool ConfirmMotionFlicker(core::MotionMode mode) {
    // 1.34: the display type is asked once too (LCDs get the image-retention guard).
    if (g_settings.motionStrobeWarned && g_settings.motionPanel != kMotionPanelUnknown) return true;
    const bool warn = !g_settings.motionStrobeWarned;
    TASKDIALOG_BUTTON buttons[]{{IDOK, warn ? L"Turn it on" : L"Continue"}, {IDCANCEL, L"Cancel"}};
    constexpr int kOled = 100 + kMotionPanelOled, kLcd = 100 + kMotionPanelLcd;   // Not 1 and 2: those are the buttons (IDOK, IDCANCEL).
    TASKDIALOG_BUTTON radios[]{{kOled, L"OLED, plasma or CRT"}, {kLcd, L"LCD (IPS, VA, TN or mini-LED)"}};
    const std::wstring keys = Trim(g_settings.motionHotkey);
    static std::wstring content;
    content.clear();
    if (warn) {
        content = L"The screen flashes " + MotionFlashesText(mode) + L" times a second and looks dimmer. "
                  L"Don't use this if you have photosensitive epilepsy, or if flicker makes you unwell.\n\n"
                  L"It starts by itself after 2 minutes without a missed refresh.";
        if (!keys.empty()) content += L" " + keys + L" turns it off.";
        content += L"\n\nWhat kind of display is this?";
    } else {
        content = L"You can change this later on the Motion tab.";
    }
    TASKDIALOGCONFIG config{sizeof(config)};
    config.hwndParent = g_settingsWindow;
    config.dwFlags = TDF_ALLOW_DIALOG_CANCELLATION | TDF_POSITION_RELATIVE_TO_WINDOW;
    config.pszWindowTitle = L"Flatline";
    config.pszMainIcon = warn ? TD_WARNING_ICON : TD_INFORMATION_ICON;
    const std::wstring heading = std::wstring(MotionModeLabel(mode)) + L": flicker warning";
    config.pszMainInstruction = warn ? heading.c_str() : L"Which kind of display is this?";
    config.pszContent = content.c_str();
    config.pButtons = buttons; config.cButtons = 2;
    config.nDefaultButton = warn ? IDCANCEL : IDOK;
    config.pRadioButtons = radios; config.cRadioButtons = 2;
    config.nDefaultRadioButton = g_settings.motionPanel == kMotionPanelOled ? kOled : kLcd;
    int pressed = IDCANCEL;
    int radio = config.nDefaultRadioButton;
    if (FAILED(spikebuster::dialogs::ThemedTaskDialog(&config, &pressed, &radio, nullptr)) || pressed != IDOK) return false;
    g_settings.motionStrobeWarned = true;
    g_settings.motionPanel = radio == kOled ? kMotionPanelOled : kMotionPanelLcd;
    SaveSettings();
    return true;
}

void SyncMotionControls();

// 2.01: the anti-cheat in the limiter's game, also when nothing of Flatline's was meant to load there yet.
// A game that isn't running is known by its name only.
std::wstring AntiCheatHere() {
    if (!LimiterGameRunning()) return core::DetectAntiCheat(g_limiterExe, {}, {});
    const auto live = pc::Status();
    return live.processId == g_limiterPid && !live.antiCheat.empty() ? live.antiCheat : pc::FindAntiCheat(g_limiterPid);
}

core::LoadAsk LoadAskHere(const std::wstring& antiCheat) {
    const auto rule = RuleFor(g_limiterExe);
    return core::LoadAskFor(!antiCheat.empty(), rule.antiCheatOverride, rule.loadTold);
}

// The texts of the question before `feature` loads into a game (also drawn by --osd-preview).
void LoadAskTexts(core::LoadAsk ask, const std::wstring& feature, const std::wstring& exe, const std::wstring& antiCheat, bool running, std::wstring& heading, std::wstring& content) {
    const std::wstring found = antiCheat.empty() ? std::wstring(L"anti-cheat") : antiCheat;
    if (ask == core::LoadAsk::Refuse) {
        heading = feature + L" can't be used in this game";
        content = exe + L" uses " + found + L". " + feature + L" would load into the game, and online that can get you kicked or banned.";
    } else if (ask == core::LoadAsk::Risk) {
        heading = feature + L" isn't safe with anti-cheat";
        content = exe + L" uses " + found + L". You allowed Flatline's limiter there, but not this.\n\nIt loads into the game and changes its picture. Online, that can get you kicked or banned. Only use it offline.";
    } else {
        heading = feature + L" loads into the game";
        content = (running ? L"Flatline found no anti-cheat in " + exe + L", but it can miss one." : exe + L" isn't running, so Flatline couldn't check it for anti-cheat.") +
                  L"\n\nSome online games kick or ban players for tools that load into them. Only use it offline. Flatline asks this once for each game.";
    }
}

// Before a feature that loads into the limiter's game is turned on there. True when it may be: the caller then
// saves loadTold with it.
bool ConfirmLoad(const std::wstring& feature) {
    const std::wstring exe = g_limiterExe, antiCheat = AntiCheatHere();
    const auto ask = LoadAskHere(antiCheat);
    if (ask == core::LoadAsk::None) return true;
    std::wstring heading, content;
    LoadAskTexts(ask, feature, exe, antiCheat, LimiterGameRunning(), heading, content);
    const TASKDIALOG_BUTTON buttons[]{{IDOK, L"Turn it on"}, {IDCANCEL, L"Leave it off"}};
    TASKDIALOGCONFIG config{sizeof(config)};
    config.hwndParent = g_settingsWindow;
    config.dwFlags = TDF_ALLOW_DIALOG_CANCELLATION | TDF_POSITION_RELATIVE_TO_WINDOW;
    config.pszWindowTitle = L"Flatline";
    config.pszMainIcon = TD_WARNING_ICON;
    config.pszMainInstruction = heading.c_str();
    config.pszContent = content.c_str();
    if (ask == core::LoadAsk::Refuse) config.dwCommonButtons = TDCBF_OK_BUTTON;
    else { config.pButtons = buttons; config.cButtons = 2; config.nDefaultButton = IDCANCEL; }
    int pressed = IDCANCEL;
    if (FAILED(spikebuster::dialogs::ThemedTaskDialog(&config, &pressed, nullptr, nullptr))) return false;
    // Another game may have come to the front meanwhile: the answer was for this one.
    return ask != core::LoadAsk::Refuse && pressed == IDOK && core::LowerName(exe) == core::LowerName(g_limiterExe);
}

void SaveMotionRule(const std::function<void(core::GameRule&)>& change) {
    if (!LimiterHasGame()) return;
    auto rule = RuleFor(g_limiterExe);
    change(rule);
    g_gameRules.Set(g_limiterExe, rule);
    SaveGameRules();
}

// 1.84: every game with a motion clarity mode saved, by exe name.
std::vector<std::pair<std::wstring, core::MotionMode>> MotionGamesOn() {
    std::vector<std::pair<std::wstring, core::MotionMode>> on;
    for (const auto& [exe, rule] : g_gameRules.All())
        if (rule.motionMode != 0) on.emplace_back(exe, static_cast<core::MotionMode>(rule.motionMode));
    return on;
}

// "Alt+M", or where to find it when the shortcut is cleared.
std::wstring MotionKeysText() {
    const auto keys = Trim(g_settings.motionHotkey);
    return keys.empty() ? std::wstring(L"its shortcut (Motion tab)") : keys;
}

int64_t GsyncAppAtStart() { return g_gsyncAppPid == g_limiterPid ? g_gsyncAppAtStart : -1; }

// 1.80: G-SYNC off while motion clarity runs in a game (core::MotionNeedsGameRestart says why):
// fixed refresh in its NVIDIA profile, like "Apps that flicker", and listed in motionFixedApps so
// it comes back out when motion clarity is turned off for it. Set when it is turned on
// (`chosen`) and when the game starts with it on (core::MotionFixedActionFor); unchecking the
// game in "Apps that flicker" keeps it out until motion clarity is turned on for it again.
bool InList(const std::wstring& list, const std::wstring& exe) {
    const auto items = SplitList(list);
    return std::find(items.begin(), items.end(), exe) != items.end();
}

void SyncMotionFixedRefresh(bool chosen) {
    if (!LimiterHasGame()) return;
    const auto exe = core::LowerName(g_limiterExe);
    const bool want = MotionClarityAvailable() && MotionRuns(g_limiterExe) != core::MotionMode::Off &&
                      (RuleFor(g_limiterExe).antiCheatOverride || AntiCheatHere().empty());   // 2.01: nothing for a game it can't run in.
    switch (core::MotionFixedActionFor(want, chosen, FlickerChecked(exe), InList(g_settings.motionFixedApps, exe), InList(g_settings.motionFixedOff, exe))) {
    case core::MotionFixedAction::Set:
        if (!g_gsync.nvidia) return;
        g_settings.motionFixedApps += (g_settings.motionFixedApps.empty() ? L"" : L", ") + exe;
        g_settings.motionFixedOff = core::RemoveFromList(g_settings.motionFixedOff, exe);
        SaveSettings();
        SetFlickerFix(exe, true);
        break;
    case core::MotionFixedAction::Clear: SetFlickerFix(exe, false); break;   // Takes it off motionFixedApps too.
    case core::MotionFixedAction::None: break;
    }
}

// Unchecked or removed in "Apps that flicker": a game motion clarity set stays off when it starts.
void NoteMotionFixedDeclined(const std::wstring& exe) {
    const auto lower = core::LowerName(exe);
    if (!InList(g_settings.motionFixedApps, lower) || InList(g_settings.motionFixedOff, lower)) return;
    g_settings.motionFixedOff += (g_settings.motionFixedOff.empty() ? L"" : L", ") + lower;
    SaveSettings();
}

// The Experimental switch went off: every game Flatline set fixed refresh for gets G-SYNC back.
void MotionFixedRefreshOffAll() {
    for (const auto& exe : SplitList(g_settings.motionFixedApps)) SetFlickerFix(exe, false);
}

void SetMotionMode(core::MotionMode mode) {
    if (!LimiterHasGame()) { SyncMotionControls(); return; }
    const std::wstring exe = g_limiterExe;
    const bool loads = MotionLoads(mode) && MotionRuns(exe) == core::MotionMode::Off;   // Not when it already runs there in another mode.
    if ((loads && !ConfirmLoad(L"Motion clarity")) || (core::MotionStrobes(mode) && !ConfirmMotionFlicker(mode)) ||
        core::LowerName(exe) != core::LowerName(g_limiterExe)) { SyncMotionControls(); return; }
    SaveMotionRule([&](core::GameRule& rule) { rule.motionMode = static_cast<int>(mode); rule.loadTold = rule.loadTold || loads; });
    if (mode != core::MotionMode::Off) { g_settings.motionLastMode = static_cast<int>(mode); ScheduleSave(); }
    SyncMotionFixedRefresh(true);
    ApplyMotion();
    SyncMotionDisplay();
    SyncMotionControls();
    UpdateLimiterUi();
    if (g_settingsWindow) LayoutSettingsControls(g_settingsWindow);
}

// The frame rate list: Auto first, then g_motionRates.
void SetMotionRate(int index) {
    if (index < 0 || index > static_cast<int>(g_motionRates.size())) return;
    int fps = 0, hz = 0;   // Auto.
    if (index > 0) {
        const auto& rate = g_motionRates[static_cast<size_t>(index - 1)];
        fps = static_cast<int>(std::lround(rate.contentMilliHz / 1000.0));
        hz = rate.displayHz;
    }
    SaveMotionRule([&](core::GameRule& rule) { rule.motionFps = fps; rule.motionHz = hz; });
    ApplyMotion();
    SyncMotionDisplay();
    SyncMotionControls();
    if (g_settingsWindow) LayoutSettingsControls(g_settingsWindow);
}

// The mode picked last.
core::MotionMode MotionLastMode() {
    const auto mode = static_cast<core::MotionMode>(g_settings.motionLastMode);
    return mode == core::MotionMode::Off || !MotionOffered(mode) || !MotionListed(mode) ? core::MotionMode::Steady : mode;
}

// The shortcut (Alt+M): on and off for the game being limited, with a toast.
void ToggleMotionInGame() {
    HMONITOR monitor = g_snapshot.valid ? g_snapshot.monitor : nullptr;
    if (!MotionClarityAvailable()) {   // 1.60: its Experimental switch is off (or this is the Stable build).
        ShowToast(kExperimentalBuild ? L"Motion clarity is off: check its box in Flatline's Motion tab first" : L"Motion clarity is only in Flatline's Experimental build for now", monitor);
        return;
    }
    if (!LimiterHasGame()) { ShowToast(L"Motion clarity: start a game first", monitor); return; }
    if (CurrentMotionMode() != core::MotionMode::Off) {
        SaveMotionRule([](core::GameRule& rule) { rule.motionMode = 0; });
        ShowToast(L"Motion clarity off", monitor);
    } else if (core::MotionStrobes(MotionLastMode()) && !g_settings.motionStrobeWarned) {
        ShowToast(L"Motion clarity: turn it on in Flatline's Motion tab first", monitor);
        return;
    } else if (const auto ask = MotionLoads(MotionLastMode()) ? LoadAskHere(AntiCheatHere()) : core::LoadAsk::None; ask != core::LoadAsk::None) {
        // 2.01: no window over a running game; the Motion tab asks.
        ShowToast(ask == core::LoadAsk::Refuse ? L"Motion clarity can't be used here: this game has anti-cheat" : L"Motion clarity: turn it on in Flatline's Motion tab first", monitor);
        return;
    } else {
        const auto mode = MotionLastMode();
        SaveMotionRule([&](core::GameRule& rule) { rule.motionMode = static_cast<int>(mode); });
        const auto rate = CurrentMotionRate();
        if (rate.contentMilliHz <= 0) {
            SaveMotionRule([](core::GameRule& rule) { rule.motionMode = 0; });
            ShowToast(std::wstring(L"Motion clarity needs ") + (core::MotionStrobes(mode) ? L"110" : L"48") + L" Hz or more", monitor);
            return;
        }
        ShowToast(L"Motion clarity: " + MotionChoiceText(mode, rate), monitor);
    }
    SyncMotionFixedRefresh(true);
    ApplyMotion();
    SyncMotionDisplay();
    SyncMotionControls();
    UpdateLimiterUi();
    if (g_settingsWindow && g_activeTab == kMotionTab) LayoutSettingsControls(g_settingsWindow);
}

// 1.81: an in-game shortcut. Cap steps wait 400 ms before they are
// saved and sent to the driver (as the Overview's slider), so holding the key is
// cheap; Flatline's own limiter follows each step at once.
void InGameKeyPressed(size_t i) {
    if (!InGameKeysOn() || i >= std::size(kInGameKeys)) return;
    HMONITOR monitor = g_snapshot.valid ? g_snapshot.monitor : nullptr;
    if (!LimiterHasGame()) { ShowToast(L"Flatline: start a game first", monitor); return; }
    if (i == kPacingKey) {
        SetPacingPoint(core::NextPacing(EffectivePacing(), NvidiaDriverHere() && NvidiaPacingPossible()));
        ShowToast(core::PacingShortcutText(EffectivePacing(), UsingLive()), monitor);
        return;
    }
    if (UsingGameLimiter()) { ShowToast(L"This game uses its own limiter: set the cap in the game", monitor); return; }
    const bool driverCap = !UsingLive() && ChosenEngine() == core::LimiterEngine::Driver;
    if (i == kCapToggleKey) {
        CommitCapEdit(false);
        if (g_capPreviewFps > 0) CommitManualCap(g_capPreviewFps);   // A step still waiting.
        const auto change = core::ToggleCap(RuleFor(g_limiterExe));
        if (change.mode == core::LimiterMode::Manual) SwitchToManualCap(change.manualFps);
        else {
            auto rule = RuleFor(g_limiterExe);
            rule.manualFps = change.manualFps;   // Off from recommended forgets an older number.
            g_gameRules.Set(g_limiterExe, rule);
            SetLimiterMode(change.mode);
        }
        ShowToast(core::CapShortcutText(change.mode, DesiredCapFps(), driverCap), monitor);
        return;
    }
    const bool manual = CurrentLimiterMode() == core::LimiterMode::Manual;
    const int from = manual && g_capPreviewFps > 0 ? g_capPreviewFps : DesiredCapFps();
    const auto change = core::StepCap(from, RecommendedFps(), i == kCapUpKey ? core::kCapStepFps : -core::kCapStepFps);
    if (!manual) SwitchToManualCap(change.manualFps);
    g_capPreviewFps = change.manualFps;
    ApplyLiveCap();
    SetTimer(g_settingsWindow, kCapCommitTimer, 400, nullptr);
    UpdateLimiterUi();
    ShowToast(core::CapShortcutText(core::LimiterMode::Manual, change.manualFps, driverCap), monitor);
}

void ToggleInGameKeys() {
    SetExpValue(core::kInGameKeysSetting, ExpOn(core::kInGameKeysSetting) ? L"" : L"1");
    InvalidateRect(g_controls.inGameKeysOn, nullptr, FALSE);
    // Not a change for Before and after: the keys alone don't change how a game runs.
    SaveSettings();
    LayoutSettingsControls(g_settingsWindow);
    // Turning it on says if a key is taken: by another of Flatline's shortcuts, or by another app.
    if (InGameKeysOn())
        for (size_t i = 0; i < std::size(kInGameKeys); ++i)
            if (const wchar_t* taken = ShortcutTakenBy(g_controls.inGameKeys[i], InGameKeyText(i))) {
                spikebuster::dialogs::ThemedMessageBox(g_settingsWindow, (std::wstring(kInGameKeys[i].label) + L" (" + InGameKeyText(i) + L"): " + taken).c_str(),
                                                       L"Flatline — Shortcut unavailable", MB_OK | MB_ICONWARNING);
                RegisterInGameKeys(false);
                return;
            }
    RegisterInGameKeys(InGameKeysOn());
}

// 1.84: "Turn off in a game…": the games with motion clarity on; the one picked is turned
// off (and gets G-SYNC back if motion clarity turned it off), running or not.
void MotionGamesOffMenu() {
    const auto on = MotionGamesOn();
    if (on.empty()) return;
    HMENU menu = CreatePopupMenu();
    for (size_t i = 0; i < on.size() && i < 60; ++i) {
        std::wstring text = on[i].first + L"\t" + MotionModeLabel(on[i].second);
        for (size_t at = text.find(L'&'); at != std::wstring::npos; at = text.find(L'&', at + 2)) text.insert(at, 1, L'&');
        AppendMenuW(menu, MF_STRING, 100 + i, text.c_str());
    }
    RECT r{}; GetWindowRect(g_controls.motionGamesOff, &r);
    const int chosen = static_cast<int>(TrackPopupMenu(menu, TPM_RETURNCMD | TPM_LEFTALIGN | TPM_TOPALIGN | TPM_NONOTIFY, r.left, r.bottom, 0, g_settingsWindow, nullptr));
    DestroyMenu(menu);
    if (chosen < 100 || chosen - 100 >= static_cast<int>(on.size())) return;
    const auto exe = on[static_cast<size_t>(chosen - 100)].first;
    if (LimiterHasGame() && core::LowerName(g_limiterExe) == core::LowerName(exe)) { SetMotionMode(core::MotionMode::Off); return; }
    auto rule = g_gameRules.Get(exe);
    rule.motionMode = 0;
    g_gameRules.Set(exe, rule);
    SaveGameRules();
    if (InList(g_settings.motionFixedApps, core::LowerName(exe))) SetFlickerFix(exe, false);
    SyncMotionControls();
    if (g_settingsWindow) LayoutSettingsControls(g_settingsWindow);
}

// 1.63: says in the game, once, that motion clarity is showing or that it
// can't run here. On the first real PC it never started and nothing on screen
// said so: the game just ran as usual.
DWORD g_motionToldPid = 0;
int32_t g_motionToldState = 0;
ULONGLONG g_motionPausedSince = 0;   // 1.84: when the presenter paused (0: not paused).
bool g_motionPauseTold = false;
bool g_motionStartTold = false, g_motionEndTold = false;   // 1.98: once per game run.
core::MotionProof MotionProofOf(const pc::HostStatus& live);

// The longest notice there is, with the two that can follow it (NoticeAloneCheck).
std::wstring MotionStrobeNotice(core::MotionMode mode) {
    return std::wstring(MotionModeLabel(mode)) + L": checking your display. The flashing starts by itself after 2 minutes without a missed refresh.";
}

void MotionNoticeTick(const pc::HostStatus& live) {
    const auto mode = CurrentMotionMode();
    if (!LimiterGameRunning() || mode == core::MotionMode::Off || live.state != pc::HostState::Running || live.processId != g_limiterPid) return;
    if (g_motionToldPid != g_limiterPid) { g_motionToldPid = g_limiterPid; g_motionToldState = 0; g_motionPausedSince = 0; g_motionPauseTold = g_motionStartTold = g_motionEndTold = false; }
    HMONITOR monitor = g_snapshot.valid ? g_snapshot.monitor : nullptr;
    const auto state = static_cast<int32_t>(live.motionState);
    // 1.84: a pause it didn't choose is told once per game run (core::MotionPauseWorthTelling).
    const ULONGLONG now = GetTickCount64();
    if (live.motionState != core::MotionState::Paused) g_motionPausedSince = 0;
    else if (!g_motionPausedSince) g_motionPausedSince = now;
    if (!g_motionPauseTold && g_motionPausedSince && core::MotionPauseWorthTelling(static_cast<int32_t>(live.motionWait), now - g_motionPausedSince)) {
        g_motionPauseTold = true;
        ShowToast(L"Motion clarity paused: the game stopped showing frames. It comes back by itself.", monitor);
    }
    // 1.98: just before the first strobing, and when it has ended for this game.
    if (live.motionState == core::MotionState::Running && core::MotionStrobes(mode)) {
        const auto proof = MotionProofOf(live);
        const auto stage = core::MotionStageOf(proof);
        if (!g_motionStartTold && core::MotionStartsSoon(stage, proof)) {
            g_motionStartTold = true;
            ShowToast(std::wstring(MotionModeLabel(mode)) + L": the flashing starts in a few seconds. " + MotionKeysText() + L" turns it off.", monitor);
        } else if (!g_motionEndTold && stage == core::MotionStage::GaveUp) {
            g_motionEndTold = true;
            ShowToast(std::wstring(MotionModeLabel(mode)) + L": off until the game restarts, your display missed a refresh three times.", monitor);
        }
    }
    const auto notice = core::MotionNoticeFor(state, g_motionToldState);
    if (notice == core::MotionNotice::None) return;
    g_motionToldState = state;
    const std::wstring restart = core::MotionNeedsGameRestart(GsyncAppAtStart(), FlickerChecked(core::LowerName(g_limiterExe))) ? core::kMotionRestartNotice : L"";
    const std::wstring off = L" " + MotionKeysText() + L" turns it off.";
    if (notice == core::MotionNotice::Showing && core::MotionStrobes(mode))
        ShowToast(MotionStrobeNotice(mode) + restart + off, monitor);
    else if (notice == core::MotionNotice::Showing)
        ShowToast(L"Motion clarity is on for this game: " + MotionChoiceText(mode, CurrentMotionRate()) + L"." + restart + off, monitor);
    else if (notice == core::MotionNotice::Checking)
        // 1.85 (EeK): it measures while you play; no report to save.
        ShowToast(std::wstring(MotionModeLabel(mode)) + L": check only. Accept the flicker warning on Flatline's Motion tab to use it." + restart + off, monitor);
    else
        ShowToast(L"Motion clarity can't run in this game. Flatline's Motion tab says why.", monitor);
}

std::wstring MotionHintText() {
    if (!kExperimentalBuild)
        return L"Motion clarity is still being tested, in the Experimental build only. To try it: Settings > About > Update channel. Your choices for each game are kept.";
    if (!MotionClarityAvailable())
        return L"Motion clarity is off. Check the box above, then pick a mode for each game. Your choices for each game are kept.";
    return L"For DirectX 11 and 12 games you play offline, in borderless or windowed mode. Not with anti-cheat.";
}

std::wstring MotionWarningText() {
    const auto mode = CurrentMotionMode();
    if (!core::MotionStrobes(mode)) return {};
    std::wstring text = L"Flicker warning: the screen flashes " + MotionFlashesText(mode) + L" times a second. Don't use this if you have photosensitive epilepsy or are sensitive to flicker.";
    const auto keys = Trim(g_settings.motionHotkey);
    if (!keys.empty()) text += L" " + keys + L" turns it off at once.";
    if (StrobeHere().kind != core::DisplayStrobeKind::None)   // 1.99
        text += L" Turn this display's own flashing off first: two kinds at once double or darken the picture.";
    return text;
}

std::wstring MotionModeInfoText(core::MotionMode mode) {
    switch (mode) {
    case core::MotionMode::BlackFrames: return L"Shows black after each frame. The sharpest mode, with the strongest flicker.";
    case core::MotionMode::CrtBeam: return L"Fades each frame like a CRT. Softer flicker than Black frames, slightly less sharp.";
    case core::MotionMode::Steady: return L"Sharper, smoother movement at full brightness, without flicker. Fast edges can show small errors.";
    case core::MotionMode::Display:
        switch (StrobeHere().kind) {
        case core::DisplayStrobeKind::Pulsar:
            return L"The monitor flashes once for each frame, from " + std::to_wstring(core::kPulsarLowFps) + L" fps up. Flatline leaves the picture and G-SYNC alone.";
        case core::DisplayStrobeKind::None: return L"Set up this display's own strobing with the button below first.";
        default: return L"Gives every flash of your display its own picture, so movement has no double edges.";
        }
    default: return L"Pick a mode to try it. Each game keeps its own.";
    }
}

// Under CRT beam's Scan list (1.49): what the scan does here.
std::wstring MotionScanInfoText(core::MotionMode mode, bool hdr) {
    if (mode != core::MotionMode::CrtBeam) return L"";
    const std::wstring bands = hdr ? L" Faint bands? Pick Whole screen at once." : L" Faint bands? Try another Display gamma, or Whole screen at once.";
    const auto scan = core::CrtScanFromInt(g_settings.motionCrtScan);
    if (scan == core::CrtScan::Sharp) return L"Sharper, drawn from top to bottom in a few steps." + bands;
    if (scan == core::CrtScan::Rolling) return L"Softer flicker, drawn from top to bottom." + bands;
    std::wstring text = L"More flicker, but never any bands.";
    const auto rate = CurrentMotionRate();
    if (rate.fractional) text += L" With " + core::MotionRateLabel(mode, rate) + L", the brightness can pulse faintly.";
    return text;
}

// Under the frame rate list: what Auto does, or what the 120 Hz choice does.
std::wstring MotionRateInfoText(core::MotionMode mode) {
    if (mode == core::MotionMode::Off || !LimiterHasGame()) return L"";
    const auto rule = RuleFor(g_limiterExe);
    const auto rate = CurrentMotionRate();
    if (rate.contentMilliHz <= 0) return L"";
    if (rate.displayHz == core::kMotion120Hz) {
        if (!g_motionSwitchError.empty()) return L"Couldn't switch the display to 120 Hz: " + g_motionSwitchError + L".";
        return L"The display runs at 120 Hz while the game is open. The screen may go black for a moment at each switch.";
    }
    if (rule.motionFps != 0) return L"The game is held to this rate.";
    return L"Auto: the game keeps its own frame rate, and the screen lights up " + core::FormatFps(rate.contentMilliHz / 1000.0) + L" times a second.";
}

// Under the Brightness slider: what the current position does.
std::wstring MotionGainInfoText(bool hdr) {
    return hdr ? L"HDR games always run at 100%, with the display's spare brightness." : L"Lower is sharper, higher is brighter.";
}

std::wstring HexError(int32_t error) {
    wchar_t text[16]{};
    swprintf(text, std::size(text), L"0x%08X", static_cast<unsigned>(error));
    return text;
}

// The graphics API motion clarity runs on ("DirectX 12").
std::wstring MotionApiName(uint32_t api) {
    switch (api) {
    case core::kMotionApiD3D9: return L"DirectX 9";
    case core::kMotionApiD3D11: return L"DirectX 11";
    case core::kMotionApiD3D12: return L"DirectX 12";
    case core::kMotionApiVulkan: return L"Vulkan";
    case core::kMotionApiOpenGl: return L"OpenGL";
    default: return L"DirectX";
    }
}

// Why motion clarity can't run in this game, and what to do.
std::wstring MotionUnsupportedText(uint32_t api, int32_t error) {
    const std::wstring name = api ? MotionApiName(api) : std::wstring(L"This game's graphics");
    switch (error) {
    case core::kMotionErrorLateLoad:
    case core::kMotionErrorSwapUsage: return L"Restart the game with Flatline already running.";
    case core::kMotionErrorNoVsync: return L"Restart the game: its display was set up without V-SYNC.";
    case core::kMotionErrorQueue: return L"Not supported in this Vulkan game. The game runs as usual.";
    case core::kMotionErrorFormat: return L"Not supported in this " + name + L" game's display format. The game runs as usual.";
    // 1.60 (the display-paced presenter):
    case core::kMotionErrorApi:
        return (api ? L"Not supported in " + name + L" games yet." : std::wstring(L"Not supported in this game yet.")) + L" It works in DirectX 11 and 12 games.";
    case core::kMotionErrorFullscreen: return L"Switch the game to borderless or windowed mode. It can't run in exclusive fullscreen.";
    case core::kMotionErrorSharing: return L"The graphics driver can't hand the game's frames to Flatline. A newer driver may help.";
    case core::kMotionErrorSlow: return L"Stopped: the graphics card has no time left for it. Lower the game's settings or cap, then pick the mode again.";
    case 0: break;
    default: return L"This game's " + name + L" display setup isn't supported (" + HexError(error) + L"). The game runs as usual.";
    }
    if (api == 0) return L"Not supported: the game draws with DirectX 8 or older, DirectDraw or software.";
    return L"This game's " + name + L" display setup isn't supported. The game runs as usual.";
}

// 1.34: Windows' power mode slows timer and GPU clocks down between frames
// unless it is "Best performance" (or a High or Ultimate performance plan), and
// uneven timing shows as flicker with motion clarity (Blur Busters' advice).
// Read when the Motion tab's status is built (a cheap call, on the tab's own tick).
bool PowerModeIsBestPerformance() {
    static HMODULE powrprof = LoadLibraryExW(L"powrprof.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!powrprof) return true;
    using OverlayFn = DWORD(WINAPI*)(GUID*);
    using ActiveFn = DWORD(WINAPI*)(HKEY, GUID**);
    static auto overlay = reinterpret_cast<OverlayFn>(GetProcAddress(powrprof, "PowerGetEffectiveOverlayScheme"));
    static auto active = reinterpret_cast<ActiveFn>(GetProcAddress(powrprof, "PowerGetActiveScheme"));
    static const GUID kBestPerformance{0xded574b5, 0x45a0, 0x4f42, {0x87, 0x37, 0x46, 0x34, 0x5c, 0x09, 0xc2, 0x38}};
    static const GUID kHighPerformance{0x8c5e7fda, 0xe8bf, 0x4a96, {0x9a, 0x85, 0xa6, 0xe2, 0x3a, 0x8c, 0x63, 0x5c}};
    static const GUID kUltimate{0xe9a42b02, 0xd5df, 0x448d, {0xaa, 0x00, 0x03, 0xf1, 0x47, 0x49, 0xeb, 0x61}};
    if (active) {
        GUID* scheme = nullptr;
        if (active(nullptr, &scheme) == ERROR_SUCCESS && scheme) {
            const bool fast = IsEqualGUID(*scheme, kHighPerformance) || IsEqualGUID(*scheme, kUltimate);
            LocalFree(scheme);
            if (fast) return true;
        }
    }
    GUID mode{};
    if (!overlay || overlay(&mode) != ERROR_SUCCESS) return true;   // Unknown: don't nag.
    return IsEqualGUID(mode, kBestPerformance);
}

// The report's motion clarity lines (core::MotionReportText): Experimental build only.
std::wstring MotionReportLines(const pc::HostStatus& live) {
    core::MotionReport r;
    r.setting = ExpOn(kExpMotionOn);
    r.game = LimiterHasGame();
    if (r.game) {
        const auto mode = CurrentMotionMode();
        if (mode != core::MotionMode::Off) {
            const auto rate = CurrentMotionRate();
            r.choice = std::wstring(MotionModeLabel(mode)) + L", " +
                       (mode == core::MotionMode::Display ? std::wstring(core::DisplayStrobeName(StrobeHere().kind)) + L", " : std::wstring()) +
                       (rate.contentMilliHz > 0 ? core::MotionRateLabel(mode, rate) : L"no frame rate fits this display (" + core::FormatFps(MotionDisplayHz()) + L" Hz)");
        }
        if (g_motionSwitch.active) r.display = L"switched to 120 Hz from " + core::FormatFps(g_motionSwitch.originalHz) + L" Hz";
        else if (!g_motionSwitchError.empty()) r.display = L"couldn't switch to 120 Hz: " + g_motionSwitchError;
    }
    r.loaded = LimiterGameRunning() && live.state == pc::HostState::Running && live.processId == g_limiterPid;
    r.dllVersion = live.dllVersion;
    r.state = static_cast<int32_t>(live.motionState);
    r.error = live.motionError;
    if (live.motionApi) r.api = MotionApiName(live.motionApi);
    r.wait = live.motionWait; r.waitSeen = live.motionWaitSeen; r.shows = live.motionShows;
    r.step = live.motionStep; r.stepError = live.motionStepError;
    r.have = live.motionHave;
    r.submits = live.motionSubmits; r.pictures = live.motionSubframes; r.frames = live.motionFrames;
    r.late = live.motionLate; r.dropped = live.motionDropped; r.missed = live.motionMissed; r.holds = live.motionPauses;
    r.hold = live.motionHold; r.selfPaced = live.motionSelfPaced; r.timed = live.motionTimed;
    r.gateMicros = live.motionGateMicros; r.refreshHz = live.motionRefreshHz; r.ratio = live.motionRatio;
    r.checkOnly = live.motionCheckOnly; r.locked = live.motionLocked; r.ownPace = live.motionOwnPace; r.fast = live.motionFast;
    r.statPresents = live.motionStatPresents; r.statRefreshes = live.motionStatRefreshes;
    r.ownWaits = live.motionOwnWaits; r.vblankWaits = live.motionVblankWaits;
    r.presentStatusCount = live.motionPresentStatusCount; r.presentStatus = live.motionPresentStatus;
    r.lockLosses = live.motionLockLosses; r.turnMicros = live.motionTurnMicros;
    r.landPictures = live.motionLandPictures; r.landOnTime = live.motionLandOnTime; r.landShared = live.motionLandShared;
    r.landRepeats = live.motionLandRepeats; r.landSlips = live.motionLandSlips; r.landLongest = live.motionLandLongest;
    r.periodSamples = live.motionPeriodSamples; r.periodOff = live.motionPeriodOff;
    r.periodMinNanos = live.motionPeriodMinNanos; r.periodMaxNanos = live.motionPeriodMaxNanos;
    r.screenSamples = live.motionScreenSamples; r.screenMinMicros = live.motionScreenMinMicros;
    r.screenMaxMicros = live.motionScreenMaxMicros; r.screenAvgMicros = live.motionScreenAvgMicros;
    r.periodNoise = live.motionPeriodNoise; r.periodLong = live.motionPeriodLong; r.periodShort = live.motionPeriodShort;
    r.periodWhole = live.motionPeriodWhole;
    r.ageSamples = live.motionAgeSamples; r.ageMinMicros = live.motionAgeMinMicros;
    r.ageMaxMicros = live.motionAgeMaxMicros; r.ageAvgMicros = live.motionAgeAvgMicros;
    r.leadMicros = live.motionLeadMicros; r.leadLates = live.motionLeadLates;
    r.proofState = live.motionProofState; r.proofLast = live.motionProofLast; r.proofFailures = live.motionProofFailures;
    r.proofs = live.motionProofs; r.proofClean = live.motionProofClean; r.proofNeeded = live.motionProofNeeded; r.standby = live.motionStandby;
    r.steady = r.game && MotionRuns(g_limiterExe) == core::MotionMode::Steady;
    r.steadyAdvanced = live.steadyAdvanced; r.steadyRepeats = live.steadyRepeats; r.steadyCuts = live.steadyCuts;
    r.steadyTorn = live.steadyTorn; r.steadyLate = live.steadyLate; r.landMillis = live.motionLandMillis;
    r.steadyCompareMicros = live.steadyCompareMicros; r.steadyShowMicros = live.steadyShowMicros;
    if (r.loaded && core::MotionPresenterShows(static_cast<core::MotionState>(r.state))) {
        const auto etw = spikebuster::ReadPresentationEtw();
        r.ownModel = etw.ownModel;
        r.gameModel = etw.presentationModel;
    }
    if (r.game) r.driver = core::DriverSyncText(g_driverSync);
    if (r.game && MotionRuns(g_limiterExe) != core::MotionMode::Off) {
        const auto exe = core::LowerName(g_limiterExe);
        r.fixedRefresh = core::MotionFixedRefreshText(g_gsync.nvidia, FlickerChecked(exe), InList(g_settings.motionFixedApps, exe),
                                                      GsyncAppAtStart());
    }
    return core::MotionReportText(r);
}

// The game's limiter DLL can do the mode picked (not one from before an update of Flatline).
bool MotionDllFits(const pc::HostStatus& live) {
    const auto mode = CurrentMotionMode();
    return live.motionCapable && (mode == core::MotionMode::Off || live.dllVersion >= (core::MotionStrobes(mode) ? core::kMotionStrobeDll : core::kMotionSteadyDll));
}

core::MotionProof MotionProofOf(const pc::HostStatus& live) {
    return {live.motionCheckOnly, live.motionStrobing, live.motionStandby, static_cast<core::StrobeProof>(live.motionProofState),
            static_cast<core::StrobeFault>(live.motionProofLast), live.motionProofFailures, live.motionProofClean, live.motionProofNeeded};
}

// The overlay's MOTION row (core::MotionOsdRowFor); no text without a mode for the game.
core::MotionOsdRow MotionOverlayRow() {
    if (g_osdPreviewMode) return g_previewMotionRow;
    const auto mode = CurrentMotionMode();
    if (mode == core::MotionMode::Off) return {};
    if (mode == core::MotionMode::Display) {   // 1.99: nothing of Flatline's runs in the game with Pulsar.
        const auto kind = StrobeHere().kind;
        if (kind == core::DisplayStrobeKind::None) return {L"Display strobing · not set up", core::MotionOsdTone::CantRun};
        if (kind == core::DisplayStrobeKind::Pulsar) {
            if (!LimiterGameRunning() || g_limiterRecentFps <= 0) return {L"Pulsar · starting", core::MotionOsdTone::Waiting};
            if (g_limiterRecentFps < core::kPulsarLowFps) return {L"Pulsar · below " + std::to_wstring(core::kPulsarLowFps) + L" fps", core::MotionOsdTone::CantRun};
            return {L"Pulsar · on", core::MotionOsdTone::Showing};
        }
    }
    const int rate = CurrentMotionRate().contentMilliHz;
    const auto live = pc::Status();
    const bool mine = LimiterGameRunning() && live.processId == g_limiterPid;
    // Flatline can't load into the game, or the game still runs an older limiter (restart it): not "starting".
    if (mine && (live.state == pc::HostState::Blocked || live.state == pc::HostState::Failed || (live.state == pc::HostState::Running && !MotionDllFits(live))))
        return core::MotionOsdRowFor(mode, rate, true, static_cast<int32_t>(core::MotionState::Unsupported));
    return core::MotionOsdRowFor(mode, rate, mine && live.state == pc::HostState::Running, static_cast<int32_t>(live.motionState), core::MotionStageOf(MotionProofOf(live)));
}

std::wstring MotionStatusText() {
    if (g_osdPreviewMode && LimiterGameRunning() && PulsarHere()) return core::PulsarStatusText(212, 360);
    if (g_osdPreviewMode && LimiterGameRunning() && CurrentMotionMode() == core::MotionMode::Display)
        return L"On · DirectX 12 · a new picture for every flash, 143.99 a second (the game draws 72) · SDR";
    if (g_osdPreviewMode && LimiterGameRunning() && CurrentMotionMode() == core::MotionMode::Steady)
        return L"On · DirectX 12 · a new picture on every refresh, 143.99 a second (the game draws 72) · SDR";
    if (g_osdPreviewMode && LimiterGameRunning() && CurrentMotionMode() != core::MotionMode::Off)   // --osd-preview: a sample of the running state.
        return CurrentMotionRate().displayHz == core::kMotion120Hz ? L"On · DirectX 12 · 60 fps, 2 refreshes each at 120 Hz (display switched from 144 Hz) · SDR"
                                                                   : L"On · DirectX 12 · 72 fps, 2 refreshes each at 143.99 Hz · SDR";
    if (!LimiterHasGame()) return L"No game yet. Start one, then pick a mode here.";
    const auto mode = CurrentMotionMode();
    if (mode == core::MotionMode::Off) return L"Off for " + g_limiterExe + L".";
    const double hz = MotionDisplayHz();
    if (mode == core::MotionMode::Display && StrobeHere().kind == core::DisplayStrobeKind::None)
        return L"This display's own strobing isn't set up. Use the button below.";
    if (PulsarHere()) return LimiterGameRunning() ? core::PulsarStatusText(g_limiterRecentFps, hz) : L"Ready for " + g_limiterExe + L".";
    const auto rate = CurrentMotionRate();
    if (rate.contentMilliHz <= 0 && !core::MotionStrobes(mode)) return L"Needs a display at 48 Hz or more. This one runs at " + core::FormatFps(hz) + L" Hz.";
    if (rate.contentMilliHz <= 0)
        return L"Needs a display at 110 Hz or more. This one runs at " + core::FormatFps(hz) + L" Hz.";
    if (!pc::DllAvailable()) return L"FlatlinePacer.dll is missing from Flatline's folder.";
    if (!LimiterGameRunning()) return L"Ready for " + g_limiterExe + L". It starts with the game.";
    const auto live = pc::Status();
    if (live.processId != g_limiterPid || live.state == pc::HostState::Idle || live.state == pc::HostState::Checking) return L"Loading into the game…";
    if (live.state == pc::HostState::Blocked) return L"Not available in this game: " + live.reason;
    if (live.state == pc::HostState::Failed) return L"Couldn't load into the game: " + live.reason;
    if (!MotionDllFits(live)) return L"Restart the game: it still runs an older Flatline limiter.";
    switch (live.motionState) {
    case core::MotionState::Unsupported:
        return MotionUnsupportedText(live.motionApi, live.motionError);
    case core::MotionState::Failed:
        return L"Motion clarity stopped (" + HexError(live.motionError) + L"). The game runs as usual. Restart the game to try again.";
    case core::MotionState::Paused:
        // 1.98: with one display the tab is only ever read in this state, so a check that can't pass is told here too.
        if (const auto stage = core::MotionStageOf(MotionProofOf(live)); core::MotionStrobes(mode) && core::MotionCantStrobe(stage))
            return core::MotionStageText(stage, MotionProofOf(live));
        // 1.60: the presenter only shows over the game while its window is in front.
        return core::MotionReadyText(live.motionReasons, live.motionFrames, live.motionWaitSeen);
    case core::MotionState::Checking:
        // 1.98: a mode saved before the flicker warning was accepted.
        return L"Check only: the picture stays unchanged until you accept the flicker warning. Pick Off, then the mode again.";
    case core::MotionState::Running: {
        if (!core::MotionStrobes(mode)) {
            std::wstring text = L"On · " + MotionApiName(live.motionApi) + (mode == core::MotionMode::Display ? L" · a new picture for every flash" : L" · a new picture on every refresh");
            if (live.motionRefreshHz > 0) text += L", " + core::FormatFps(live.motionRefreshHz) + L" a second";
            if (g_limiterRecentFps > 0) text += L" (the game draws " + core::FormatFps(std::round(g_limiterRecentFps)) + L")";
            text += live.motionHdr ? L" · HDR" : L" · SDR";
            if (mode == core::MotionMode::Display)
                if (const auto note = core::DisplayStrobeRateNote(StrobeHere(), hz); !note.empty()) text += L"\n\n" + note;
            const auto cost = core::SteadyCostText(live.steadyCompareMicros, live.steadyShowMicros);
            return cost.empty() ? text : text + L"\n\n" + cost;
        }
        if (const auto stage = core::MotionStageOf(MotionProofOf(live)); stage != core::MotionStage::Strobing)   // 1.98: the check comes first.
            return core::MotionStageText(stage, MotionProofOf(live));
        if (g_motionDriverCapped && g_motionCheckedPid == g_limiterPid)
            return L"Restart the game once: it started with an NVIDIA driver cap that holds motion clarity back.";
        std::wstring text = L"On · " + MotionApiName(live.motionApi);
        text += L" · " + core::FormatFps(rate.contentMilliHz / 1000.0) + (MotionAnyRate(g_limiterExe) ? L" lit pictures a second, one every " : L" fps, ") + core::FormatFps(live.motionRatio) +
                (MotionAnyRate(g_limiterExe) ? L" refreshes" : L" refreshes each");
        if (live.motionRefreshHz > 0) text += L" at " + core::FormatFps(live.motionRefreshHz) + L" Hz";
        if (g_motionSwitch.active) text += L" (display switched from " + core::FormatFps(g_motionSwitch.originalHz) + L" Hz)";
        text += live.motionHdr ? (live.motionPeakNits > 0 ? L" · HDR, " + std::to_wstring(live.motionPeakNits) + L" nits peak" : std::wstring(L" · HDR")) : std::wstring(L" · SDR");
        // 1.33: a bright HDR scene is held within the TV's full-screen brightness (core::AblTargetCeiling).
        if (live.motionHdr && live.motionAblLimitNits > 0 && live.motionAblBudgetNits > 0)
            text += L" · bright scene held to " + std::to_wstring(live.motionAblBudgetNits) + L" nits so the display won't dim it";
        text += core::MotionHealthText(live.motionHold, live.motionPauses, live.motionMissed, live.motionSelfPaced);
        if (!PowerModeIsBestPerformance())
            text += L"\n\nSet Windows' power mode to Best performance, or uneven timing can show as flicker.";
        return text;
    }
    default:
        // Loaded, but no frame came through any hook: DirectDraw, old DirectX or software drawing.
        if (g_liveUnsupported) return MotionUnsupportedText(0, 0);
        return L"Waiting for the game's next frame…";
    }
}

int MotionGammaIndex() {
    for (size_t i = 0; i < kMotionGammas.size(); ++i) if (kMotionGammas[i] == g_settings.motionGamma) return static_cast<int>(i);
    return 0;
}

// Puts the Motion tab's lists, slider and texts in line with the game and its state.
void SyncMotionControls() {
    auto& c = g_controls;
    if (!c.motionMode) return;
    auto enable = EnableControl;
    const bool game = LimiterHasGame();
    const auto mode = CurrentMotionMode();
    const double hz = MotionDisplayHz();
    // 1.84: the game by its window title when it is the one in front.
    const std::wstring title = game && g_snapshot.valid && g_snapshot.processId == g_limiterPid ? g_snapshot.title : std::wstring();
    SetTextIfChanged(c.motionGame, !game ? std::wstring(L"This game: none yet")
                                         : L"This game: " + (title.empty() ? g_limiterExe : title + L" (" + g_limiterExe + L")"));
    {
        const auto exe = core::LowerName(g_limiterExe);
        const bool fixed = game && FlickerChecked(exe);
        SetTextIfChanged(c.motionDriver, game ? core::MotionDriverText(g_gsync.nvidia, mode != core::MotionMode::Off, fixed, InList(g_settings.motionFixedApps, exe),
                                                                       core::MotionNeedsGameRestart(GsyncAppAtStart(), fixed))
                                              : std::wstring());
        if (PulsarHere()) SetTextIfChanged(c.motionDriver, core::PulsarDriverText(g_gsync.nvidia, fixed));
        const auto on = MotionGamesOn();
        std::vector<std::pair<std::wstring, std::wstring>> list;
        for (const auto& [name, m] : on) list.emplace_back(name, MotionModeLabel(m));
        SetTextIfChanged(c.motionGames, L"Motion clarity is on in: " + core::MotionGamesText(list));
        EnableControl(c.motionGamesOff, !on.empty());
    }
    // 1.99: the display's own strobing, and its mode at the end of the list once it is set up.
    if (const LRESULT listed = MotionListed(core::MotionMode::Display) ? 5 : 4; SendMessageW(c.motionMode, CB_GETCOUNT, 0, 0) != listed) {
        if (listed == 5) SendMessageW(c.motionMode, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(MotionModeLabel(core::MotionMode::Display)));
        else SendMessageW(c.motionMode, CB_DELETESTRING, 4, 0);
    }
    SetTextIfChanged(c.motionStrobeLine, core::DisplayStrobeLine(StrobeHere()));
    SetTextIfChanged(c.motionStrobeSetup, StrobeHere().kind == core::DisplayStrobeKind::None ? L"Set up display strobing\u2026" : L"Change display strobing\u2026");
    const int modeIndex = static_cast<int>(std::find(kMotionModes.begin(), kMotionModes.end(), mode) - kMotionModes.begin());
    SetComboSelIfChanged(c.motionMode, modeIndex);
    enable(c.motionMode, game);
    enable(c.motionModeLabel, game);
    SetTextIfChanged(c.motionModeInfo, MotionModeInfoText(mode));
    SetTextIfChanged(c.motionHint, MotionHintText());
    // Frame rates for this mode and display: Auto first, then each rate.
    const auto rates = mode == core::MotionMode::Off ? std::vector<core::MotionRate>{} : core::MotionRates(mode, hz, MotionDisplayHas120());
    // The list is filled again when the window was opened anew (its combo starts empty).
    bool same = rates.size() == g_motionRates.size() && g_motionRatesMode == mode &&
                static_cast<size_t>(SendMessageW(c.motionRate, CB_GETCOUNT, 0, 0)) == rates.size() + (rates.empty() ? 0 : 1);
    for (size_t i = 0; same && i < rates.size(); ++i) same = rates[i].contentMilliHz == g_motionRates[i].contentMilliHz && rates[i].displayHz == g_motionRates[i].displayHz;
    if (!same) {
        g_motionRates = rates;
        g_motionRatesMode = mode;
        SendMessageW(c.motionRate, CB_RESETCONTENT, 0, 0);
        if (!rates.empty()) SendMessageW(c.motionRate, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"Auto (recommended)"));
        for (const auto& rate : rates) SendMessageW(c.motionRate, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(core::MotionRateLabel(mode, rate).c_str()));
    }
    const auto current = CurrentMotionRate();
    int rateIndex = -1;
    if (game && RuleFor(g_limiterExe).motionFps == 0) rateIndex = g_motionRates.empty() ? -1 : 0;
    else
        for (size_t i = 0; i < g_motionRates.size(); ++i)
            if (g_motionRates[i].contentMilliHz == current.contentMilliHz && g_motionRates[i].displayHz == current.displayHz &&
                g_motionRates[i].fractional == current.fractional) rateIndex = static_cast<int>(i) + 1;
    SetComboSelIfChanged(c.motionRate, rateIndex);
    SetTextIfChanged(c.motionRateInfo, MotionRateInfoText(mode));
    // Kept enabled even with one choice: a disabled combo hides its text in the light theme.
    enable(c.motionRate, mode != core::MotionMode::Off);
    const auto live = pc::Status();
    const bool hdr = MotionRunning(live) && live.motionHdr;
    // Brightness: from the mode's sharpest setting to the game's own brightness
    // (SDR; HDR games always run at 100%, see core::MotionDefaultGain).
    if (core::MotionStrobes(mode)) {
        const double ratio = current.ratio > 0 ? current.ratio : 2.0;
        const int low = static_cast<int>(std::ceil(core::MotionMinGain(mode, ratio) * 100.0 - 1e-6));
        if (static_cast<int>(SendMessageW(c.motionGain, TBM_GETRANGEMIN, 0, 0)) != low) SendMessageW(c.motionGain, TBM_SETRANGEMIN, TRUE, low);
        const int position = MotionGainPercent(mode, ratio, hdr);
        if (static_cast<int>(SendMessageW(c.motionGain, TBM_GETPOS, 0, 0)) != position) SendMessageW(c.motionGain, TBM_SETPOS, TRUE, position);
        SetTextIfChanged(c.motionGainReadout, std::to_wstring(position) + L"%");
        SetTextIfChanged(c.motionGainInfo, MotionGainInfoText(hdr));
        enable(c.motionGain, !hdr);
    }
    const int gammaIndex = MotionGammaIndex();
    SetComboSelIfChanged(c.motionGamma, gammaIndex);
    SetComboSelIfChanged(c.motionPanel, g_settings.motionPanel == kMotionPanelOled ? 0 : g_settings.motionPanel == kMotionPanelLcd ? 1 : -1);
    SetComboSelIfChanged(c.motionScan, static_cast<int>(core::CrtScanFromInt(g_settings.motionCrtScan)));
    SetTextIfChanged(c.motionScanInfo, MotionScanInfoText(mode, hdr));
    enable(c.motionGamma, !hdr);   // HDR games carry their own brightness curve.
    enable(c.motionGammaLabel, !hdr);
    InvalidateRect(c.motionCompare, nullptr, FALSE);
    SetTextIfChanged(c.motionStatus, L"Status: " + MotionStatusText());
    SetTextIfChanged(c.motionWarning, MotionWarningText());
}

// The Motion tab's status follows the game once a second while the tab is open.
void MotionTick() {
    if (!g_controls.motionStatus || !AppShowing(kMotionTab)) return;
    // Not while one of its lists is open: the layout could move the list under the pointer.
    for (HWND combo : {g_controls.motionMode, g_controls.motionRate, g_controls.motionScan, g_controls.motionGamma, g_controls.motionPanel})
        if (combo && SendMessageW(combo, CB_GETDROPPEDSTATE, 0, 0)) return;
    auto texts = [] { return ControlText(g_controls.motionStatus) + L"|" + ControlText(g_controls.motionRateInfo) + L"|" + ControlText(g_controls.motionGainInfo); };
    const auto before = texts();
    const auto rateCount = g_motionRates.size();
    SyncMotionControls();
    if (texts() != before || g_motionRates.size() != rateCount) LayoutSettingsControls(g_settingsWindow);
}

// Flatline.exe --motion-test: the test pattern in a window of its own (motion_test.cpp).
void OpenMotionTest() {
    auto mode = CurrentMotionMode() != core::MotionMode::Off ? CurrentMotionMode() : MotionLastMode();
    if (mode == core::MotionMode::Display) mode = core::MotionMode::Steady;   // What Flatline shows with it.
    if (core::MotionStrobes(mode) && !ConfirmMotionFlicker(mode)) return;
    HMONITOR monitor = g_settingsWindow ? MonitorFromWindow(g_settingsWindow, MONITOR_DEFAULTTOPRIMARY) : nullptr;
    MONITORINFO info{sizeof(info)};
    POINT at{0, 0};
    if (monitor && GetMonitorInfoW(monitor, &info)) at = {info.rcMonitor.left + 1, info.rcMonitor.top + 1};
    const std::wstring args = L"--motion-test " + std::to_wstring(static_cast<int>(mode)) + L" " + std::to_wstring(MotionGainSetting(mode) * 10) + L" " +
                              std::to_wstring(g_settings.motionGamma * 10) + L" " + std::to_wstring(at.x) + L" " + std::to_wstring(at.y) + L" " +
                              std::to_wstring(g_settings.motionCrtScan) + (g_settings.motionStrobeWarned ? L" 1" : L" 0");
    const auto exe = ExeFolder() / L"Flatline.exe";
    wchar_t self[MAX_PATH]{};
    GetModuleFileNameW(nullptr, self, MAX_PATH);
    ShellExecuteW(g_settingsWindow, L"open", self[0] ? self : exe.c_str(), args.c_str(), ExeFolder().c_str(), SW_SHOWNORMAL);
}

// 1.99: this display's own strobing. The user says which kind it has and turns it on in the display's menu; the
// test picture (Flatline.exe --strobe-test) proves that it flashes, and only then is it saved and its mode offered.
int AskWithChoices(const std::wstring& heading, const std::wstring& content, const std::vector<std::wstring>& choices, int chosen, const wchar_t* go) {
    std::vector<TASKDIALOG_BUTTON> radios;
    for (size_t i = 0; i < choices.size(); ++i) radios.push_back({static_cast<int>(100 + i), choices[i].c_str()});
    TASKDIALOG_BUTTON buttons[]{{IDOK, go}, {IDCANCEL, L"Cancel"}};
    TASKDIALOGCONFIG config{};
    config.cbSize = sizeof(config);
    config.hwndParent = g_settingsWindow;
    config.dwFlags = TDF_ALLOW_DIALOG_CANCELLATION | TDF_POSITION_RELATIVE_TO_WINDOW;
    config.pszWindowTitle = L"Flatline";
    config.pszMainIcon = TD_INFORMATION_ICON;
    config.pszMainInstruction = heading.c_str();
    config.pszContent = content.c_str();
    config.pButtons = buttons; config.cButtons = 2;
    config.nDefaultButton = IDOK;
    config.pRadioButtons = radios.empty() ? nullptr : radios.data(); config.cRadioButtons = static_cast<UINT>(radios.size());
    config.nDefaultRadioButton = 100 + chosen;
    int pressed = IDCANCEL, radio = config.nDefaultRadioButton;
    if (FAILED(spikebuster::dialogs::ThemedTaskDialog(&config, &pressed, radios.empty() ? nullptr : &radio, nullptr)) || pressed != IDOK) return -1;
    return radio - 100;
}

// Runs the test picture on `monitor` and waits for it, as for a dialog.
bool RunStrobeTestWindow(HMONITOR monitor) {
    MONITORINFO info{sizeof(info)};
    if (!monitor || !GetMonitorInfoW(monitor, &info)) return false;
    wchar_t self[MAX_PATH]{};
    GetModuleFileNameW(nullptr, self, MAX_PATH);
    std::wstring command = L"\"" + std::wstring(self) + L"\" --strobe-test " + std::to_wstring(info.rcMonitor.left + 1) + L" " + std::to_wstring(info.rcMonitor.top + 1);
    STARTUPINFOW startup{sizeof(startup)};
    PROCESS_INFORMATION process{};
    if (!CreateProcessW(self, command.data(), nullptr, nullptr, FALSE, 0, nullptr, ExeFolder().c_str(), &startup, &process)) return false;
    AllowSetForegroundWindow(process.dwProcessId);
    EnableWindow(g_settingsWindow, FALSE);
    while (MsgWaitForMultipleObjects(1, &process.hProcess, FALSE, INFINITE, QS_ALLINPUT) == WAIT_OBJECT_0 + 1) {
        MSG msg{};
        while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
            if (msg.message == WM_QUIT) { PostQuitMessage(static_cast<int>(msg.wParam)); EnableWindow(g_settingsWindow, TRUE); CloseHandle(process.hThread); CloseHandle(process.hProcess); return false; }
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
    }
    DWORD code = 1;
    GetExitCodeProcess(process.hProcess, &code);
    CloseHandle(process.hThread);
    CloseHandle(process.hProcess);
    EnableWindow(g_settingsWindow, TRUE);
    SetForegroundWindow(g_settingsWindow);
    return code == 0;
}

void SetUpDisplayStrobe() {
    using Kind = core::DisplayStrobeKind;
    const auto model = StrobeModel();
    HMONITOR monitor = MotionMonitor();
    const auto device = spikebuster::display::DeviceOf(monitor);
    const auto save = [&](const core::DisplayStrobe& strobe) {
        // A game in front that has this mode, and needs Flatline in it only from now on: off first, then asked as when
        // it is picked, so nothing loads while the question is open.
        const bool ask = CurrentMotionMode() == core::MotionMode::Display && !MotionLoads(core::MotionMode::Display) &&
                         core::DisplayStrobePresents(strobe.kind) != core::MotionMode::Off;
        if (ask) SaveMotionRule([](core::GameRule& rule) { rule.motionMode = 0; });
        g_settings.displayStrobes = core::WithDisplayStrobe(g_settings.displayStrobes, model, strobe);
        SaveSettings();
        if (ask) SetMotionMode(core::MotionMode::Display);
        SyncMotionFixedRefresh(true);
        ApplyMotion();
        SyncMotionControls();
        UpdateLimiterUi();
        LayoutSettingsControls(g_settingsWindow);
    };
    const int kind = AskWithChoices(L"Does this display flash by itself?",
        L"Some displays light each picture for a moment only, which makes movement sharp.",
        {L"No, or I don't know", L"Flashing backlight (ULMB, ELMB, DyAc, PureXP and others)", L"G-SYNC Pulsar", L"Black frames of a TV or an OLED monitor"},
        static_cast<int>(StrobeHere().kind), L"Continue");
    if (kind < 0) return;
    if (kind == 0) { save({}); return; }
    const double hz = spikebuster::display::CurrentRefresh(device), top = spikebuster::display::TopRefresh(device);
    if (AskWithChoices(L"Turn it on, then test it", core::DisplayStrobeSetupText(static_cast<Kind>(kind), hz, top), {}, 0, L"Open the test") < 0) return;
    if (!RunStrobeTestWindow(monitor)) return;
    const int seen = AskWithChoices(L"What did the lower row look like?", L"Ghost copies much fainter than the lines don't count.",
                                    {L"Two thin lines close together", L"One wide, blurred line"}, 1, L"Continue");
    if (seen < 0) return;
    if (seen == 0) { save({static_cast<Kind>(kind), spikebuster::display::CurrentRefresh(device)}); return; }
    save({});
    spikebuster::dialogs::ThemedMessageBox(g_settingsWindow,
        L"The display wasn't flashing, so nothing was set up.\n\nCheck its menu: the setting is often gray until G-SYNC, FreeSync or VRR is off. Pulsar needs G-SYNC on.",
        L"Flatline", MB_OK | MB_ICONINFORMATION);
}

// 1.60: motion clarity's own Experimental switch. Off (the default) ends it in the
// running game at once; each game's saved mode is kept for when it is on again.
void ToggleExpMotion() {
    if (!kExperimentalBuild) return;
    SetExpValue(kExpMotionOn, ExpOn(kExpMotionOn) ? L"" : L"1");
    SaveSettings();
    if (ExpOn(kExpMotionOn)) SyncMotionFixedRefresh(true);
    else MotionFixedRefreshOffAll();
    RegisterMotionHotkey(false);   // Its shortcut is held only while the setting is on.
    MarkExperimentalChange();
    if (g_controls.expMotion) InvalidateRect(g_controls.expMotion, nullptr, FALSE);
    SetTextIfChanged(g_controls.motionHint, MotionHintText());
    ApplyMotion();
    SyncMotionDisplay();
    SyncMotionControls();
    UpdateLimiterUi();
    if (g_settingsWindow) LayoutSettingsControls(g_settingsWindow);
}

int LayoutMotionPage(int w) {
    auto& c = g_controls;
    const int row = RowH();
    const int line = UiTextHeight();
    int y = -g_scroll[kMotionTab] + Ui(4);
    // 1.60: the feature's own switch (Experimental build only), then the note alone while it is off.
    // The Guide link beside it, or beside the note in the Stable build.
    const int beside = w - PlaceGuide(core::Guide::Motion, y, w, c.expMotion ? row : line);
    if (c.expMotion) { Place(c.expMotion, 0, y, beside, row); y += row + Ui(6); }
    if (!MotionClarityAvailable()) {
        EnumChildWindows(c.pages[kMotionTab], [](HWND child, LPARAM) -> BOOL {
            if (child != g_controls.motionHint && child != g_controls.expMotion && child != GuideLink(core::Guide::Motion) && GetParent(child) == g_controls.pages[kMotionTab]) ShowWindow(child, SW_HIDE);
            return TRUE;
        }, 0);
        const int hintW = c.expMotion ? w : beside;
        const int h = UiWrappedTextHeight(ControlText(c.motionHint), hintW);
        Place(c.motionHint, 0, y, hintW, h);
        return y + h + Ui(8) + g_scroll[kMotionTab];
    }
    SetVisible({c.motionGame, c.motionModeLabel, c.motionMode, c.motionModeInfo, c.motionHotkeyLabel, c.motionHotkey,
                c.motionStatus, c.motionTest, c.motionStrobeLine, c.motionStrobeSetup, c.motionGames, c.motionGamesOff}, true);
    SetVisible(c.motionDriver, !ControlText(c.motionDriver).empty());
    SetVisible(c.motionWarning, !ControlText(c.motionWarning).empty());   // 1.85: empty while every mode only measures.
    const auto mode = CurrentMotionMode();
    const bool on = mode != core::MotionMode::Off, strobes = core::MotionStrobes(mode);   // Steady motion has none of the strobing settings.
    auto text = [&](HWND control, int gap) {
        const int h = UiWrappedTextHeight(ControlText(control), w);
        Place(control, 0, y, w, h);
        y += h + gap;
    };
    // 1.84 (EeK): the game and its own choice first, then what Flatline changed for it and
    // the games it is on in; the explanation below them (it used to fill the first screen).
    Place(c.motionGame, 0, y, w, line + Ui(4));
    y += line + Ui(6);
    // 1.63: the status right under the game, with its label, above its settings.
    text(c.motionStatus, Ui(12));
    // Label and control side by side when they fit, else the control under its label.
    // The frame rate list changes with the mode (and is empty when off), so its width
    // comes from every mode's rates on this display: the combos keep one width.
    int rateTextW = UiTextWidth(L"Auto (recommended)");
    for (auto m : kMotionModes)
        if (m != core::MotionMode::Off)
            for (const auto& rate : core::MotionRates(m, MotionDisplayHz(), MotionDisplayHas120()))
                rateTextW = std::max(rateTextW, UiTextWidth(core::MotionRateLabel(m, rate).c_str()));
    int comboW = std::max({ComboFitWidth(c.motionMode), ComboWidthForText(rateTextW), ComboFitWidth(c.motionScan), ComboFitWidth(c.motionGamma), ComboFitWidth(c.motionPanel)});
    const int labelW = MaxTextWidth({L"Mode", L"Frame rate", L"Scan", L"Brightness", L"Display gamma", L"Display type", L"On/off shortcut"}) + Ui(16);
    const bool stacked = labelW + comboW > w;
    comboW = std::min(comboW, stacked ? w : w - labelW);
    const int x = stacked ? 0 : labelW;
    auto pair = [&](HWND label, HWND control, bool combo) {
        if (stacked) {
            Place(label, 0, y, w, line + Ui(4));
            y += line + Ui(6);
        } else {
            Place(label, 0, y, labelW, row);
        }
        if (combo) PlaceCombo(control, x, y, comboW, row);
        y += row + Ui(6);
    };
    pair(c.motionModeLabel, c.motionMode, true);
    if (!ControlText(c.motionDriver).empty()) text(c.motionDriver, Ui(10));
    text(c.motionGames, Ui(6));
    y = FlowButtons({c.motionGamesOff}, y, w) + Ui(14);
    text(c.motionHint, Ui(8));
    if (!ControlText(c.motionWarning).empty()) text(c.motionWarning, Ui(12));
    text(c.motionModeInfo, Ui(14));
    {
        const int fieldW = std::min(stacked ? w : w - labelW, std::max(Ui(150), UiTextWidth(L"Ctrl+Shift+F10") + Ui(24)));
        const int fieldH = std::min(row, UiTextHeight() + Ui(10));
        if (stacked) {
            Place(c.motionHotkeyLabel, 0, y, w, line + Ui(4));
            y += line + Ui(6);
            Place(c.motionHotkey, 0, y + (row - fieldH) / 2, std::min(w, fieldW), fieldH);
        } else {
            Place(c.motionHotkeyLabel, 0, y, labelW, row);
            Place(c.motionHotkey, labelW, y + (row - fieldH) / 2, fieldW, fieldH);
        }
        y += row + Ui(8);
    }
    SetVisible({c.motionRateLabel, c.motionRate, c.motionGainLabel, c.motionGain, c.motionGainReadout, c.motionGainInfo, c.motionGammaLabel, c.motionGamma, c.motionPanelLabel, c.motionPanel}, strobes);
    SetVisible(c.motionCompare, on && MotionRuns(g_limiterExe) != core::MotionMode::Off);
    const bool rateInfo = strobes && !ControlText(c.motionRateInfo).empty();
    SetVisible(c.motionRateInfo, rateInfo);
    // 1.49: CRT beam's scan (rolling or global refresh).
    const bool scanRow = mode == core::MotionMode::CrtBeam;
    SetVisible({c.motionScanLabel, c.motionScan, c.motionScanInfo}, scanRow);
    if (strobes) {
        pair(c.motionRateLabel, c.motionRate, true);
        if (rateInfo) { y -= Ui(2); text(c.motionRateInfo, Ui(14)); }
        if (scanRow) {
            pair(c.motionScanLabel, c.motionScan, true);
            y -= Ui(2);
            text(c.motionScanInfo, Ui(14));
        }
        // Brightness: slider and its readout in the control column.
        const int readW = SliderReadoutWidth();
        const int sliderX = stacked ? 0 : labelW;
        const int sliderW = std::max(Ui(80), (stacked ? w : w - labelW) - readW - Ui(4));
        if (stacked) { Place(c.motionGainLabel, 0, y, w, line + Ui(4)); y += line + Ui(6); }
        else Place(c.motionGainLabel, 0, y, labelW, row);
        Place(c.motionGain, sliderX, y + (row - Ui(24)) / 2, sliderW, Ui(24));
        Place(c.motionGainReadout, sliderX + sliderW + Ui(4), y, readW, row);
        y += row + Ui(4);
        text(c.motionGainInfo, Ui(14));
        pair(c.motionGammaLabel, c.motionGamma, true);
        pair(c.motionPanelLabel, c.motionPanel, true);
    }
    if (on && MotionRuns(g_limiterExe) != core::MotionMode::Off) { Place(c.motionCompare, 0, y, w, row); y += row + Ui(8); }
    text(c.motionStrobeLine, Ui(6));
    y = FlowButtons({c.motionStrobeSetup, c.motionTest}, y, w) + Ui(14);
    return y + g_scroll[kMotionTab];
}

// ---------------------------------------------------------------------------
// HDR tab (1.41): what the display and the game do with HDR, from Windows, the
// NVIDIA profile, the game's loaded files and FlatlinePacer.dll. It only reads:
// nothing here changes a setting. "Find HDR mods" reads the RenoDX and Luma
// lists from GitHub when clicked, once per Flatline session.
// ---------------------------------------------------------------------------

constexpr UINT kHdrModsMessage = WM_APP + 11;   // lParam: new HdrModsResult, owned by the receiver.
constexpr const wchar_t* kRenoDxListUrl = L"https://raw.githubusercontent.com/wiki/clshortfuse/renodx/Mods.md";
constexpr const wchar_t* kRenoDxListPage = L"https://github.com/clshortfuse/renodx/wiki/Mods";
constexpr const wchar_t* kLumaListUrl = L"https://raw.githubusercontent.com/wiki/Filoppi/Luma-Framework/Home.md";
constexpr const wchar_t* kLumaListPage = L"https://github.com/Filoppi/Luma-Framework/wiki";

struct HdrModsResult {
    std::vector<core::HdrMod> mods;
    std::wstring error;   // Both lists failed.
};

core::HdrDisplayFacts g_hdrDisplay;
bool g_hdrDisplayStale = true;             // Read again the next time the tab shows.
DWORD g_hdrGamePid = 0;                    // Game the Auto HDR values below belong to.
bool g_hdrAutoGlobal = false, g_hdrAutoForced = false;
std::vector<core::HdrMod> g_hdrModList;    // Both lists, once fetched.
bool g_hdrModsLoaded = false, g_hdrModsBusy = false;
std::wstring g_hdrModsMessage;             // Under the button.
std::wstring g_presetMessage;              // 1.44: what the last preset import did,
std::wstring g_presetFor;                  // for this game.
std::vector<core::HdrMod> g_hdrFound;      // What the link buttons open.
std::wstring g_hdrFoundFor;                // Game the results are for.

std::wstring HdrGameExePath() { return LimiterGameRunning() ? ProcessPath(g_limiterPid) : std::wstring(); }

// Names to look a game up by: its window title, its file name and its install folder.
std::vector<std::wstring> HdrGameNames() {
    std::vector<std::wstring> names;
    if (g_snapshot.valid && g_snapshot.processId == g_limiterPid && !g_snapshot.title.empty()) names.push_back(g_snapshot.title);
    if (!g_limiterExe.empty()) names.push_back(std::filesystem::path(g_limiterExe).stem().wstring());
    // 1.58: core::HdrGameNamesFromPath (Game Pass folders, no generic "Content").
    for (auto& name : core::HdrGameNamesFromPath(HdrGameExePath())) names.push_back(std::move(name));
    return names;
}

// 1.58: the engine the running game is made with, from the files next to its exe.
core::GameEngine HdrGameEngine() {
    const std::filesystem::path path = HdrGameExePath();
    if (path.empty()) return core::GameEngine::Unknown;
    std::vector<std::wstring> siblings;
    std::error_code error;
    int seen = 0;
    for (const auto& entry : std::filesystem::directory_iterator(path.parent_path(), error)) {
        if (++seen > 400) break;   // A folder that big is no game's own.
        siblings.push_back(entry.path().filename().wstring());
    }
    return core::DetectGameEngine(path.filename().wstring(), siblings);
}

core::HdrGameFacts HdrGameNow() {
    core::HdrGameFacts g;
    g.running = LimiterGameRunning();
    if (!g.running) return g;
    g.name = g_snapshot.valid && g_snapshot.processId == g_limiterPid && !g_snapshot.title.empty() ? g_snapshot.title : g_limiterExe;
    const auto live = pc::Status();
    if (live.processId == g_limiterPid && live.dllVersion >= 14100) {
        g.signal = live.hdrSignal;
        g.signalGuessed = live.hdrGuessed;
        g.madeBy = live.hdrMadeBy;   // 1.58
    }
    if (g_overlays.pid == g_limiterPid) {
        g.tools = g_overlays.hdrTools;
        g.reshade = g_overlays.modules.count(core::OverlayId::Reshade) > 0;
    }
    g.rtxHdr = g_rtxHdr;
    // Auto HDR: read once per game (a registry walk), and again when the tab opens.
    if (g_hdrGamePid != g_limiterPid) {
        g_hdrGamePid = g_limiterPid;
        g_hdrAutoGlobal = spikebuster::hdr::AutoHdrGlobalOn();
        g_hdrAutoForced = spikebuster::hdr::AutoHdrForcedFor(HdrGameExePath());
    }
    g.autoHdrGlobal = g_hdrAutoGlobal;
    g.autoHdrForced = g_hdrAutoForced;
    return g;
}

bool WindowsHdrOn() { return g_hdrDisplay.known && g_hdrDisplay.hdrOn; }

HMONITOR HdrMonitor() {   // The game's display, or this window's.
    if (LimiterGameRunning() && g_overlays.pid == g_limiterPid && g_overlays.window && IsWindow(g_overlays.window))
        return MonitorFromWindow(g_overlays.window, MONITOR_DEFAULTTONEAREST);
    return g_settingsWindow ? MonitorFromWindow(g_settingsWindow, MONITOR_DEFAULTTOPRIMARY) : nullptr;
}

void ReadHdrDisplay() {
    g_hdrDisplay = spikebuster::hdr::ReadDisplay(HdrMonitor());
    g_hdrDisplayStale = false;
}

std::wstring HdrModLabel(const core::HdrMod& mod) {
    if (mod.group == L"list") return mod.name;   // A whole list (nothing matched).
    if (mod.group == L"engine") return L"RenoDX: " + mod.name;   // 1.58
    std::wstring label = (mod.source == core::HdrModSource::RenoDx ? L"RenoDX: " : L"Luma: ") + mod.name;
    if (!mod.group.empty()) label += L" (" + mod.group + L")";
    if (mod.inProgress) label += L", in progress";
    return label.size() > 90 ? label.substr(0, 89) + L"…" : label;
}

// --- Fixes for HDR games (1.42, core/hdr_fix.h) ---------------------------------

bool HdrFixWantedNow() { return LimiterGameRunning() && RuleFor(g_limiterExe).hdrFix; }

// The display's peak for the Brightest highlights slider (800 nits when unknown).
// Unknown: 800 nits, the value FlatlinePacer.dll uses too (motion_loop.cpp).
int HdrDisplayPeak() { return g_hdrDisplay.known && g_hdrDisplay.hdrOn && g_hdrDisplay.peakNits >= 200 ? g_hdrDisplay.peakNits : 800; }

// 1.50: "Game's peak brightness" choices: not set in the game (10,000), the
// display's own peak, then the values games' HDR menus usually offer.
constexpr std::array<int, 10> kHdrGamePeaks{400, 500, 600, 700, 800, 1000, 1200, 1500, 2000, 4000};   // 10,000 is the first item.

// "1,500 nits" (US English thousands separator).
std::wstring NitsText(int nits) {
    std::wstring n = std::to_wstring(nits);
    for (int i = static_cast<int>(n.size()) - 3; i > 0; i -= 3) n.insert(static_cast<size_t>(i), L",");
    return n + L" nits";
}
constexpr int kHdrGamePeakDisplay = -1;   // GameRule::hdrGamePeakNits: "same as this display".

// The game's own peak in nits for the fit (0: not set in the game).
int HdrGamePeakNits(const core::GameRule& rule) { return rule.hdrGamePeakNits == kHdrGamePeakDisplay ? HdrDisplayPeak() : std::max(rule.hdrGamePeakNits, 0); }

int HdrGamePeakIndex(int nits) {
    if (nits == kHdrGamePeakDisplay) return 1;
    for (size_t i = 0; i < kHdrGamePeaks.size(); ++i) if (kHdrGamePeaks[i] == nits) return static_cast<int>(i) + 2;
    return 0;
}

void FillHdrGamePeaks() {
    HWND combo = g_controls.hdrFixGamePeak;
    if (!combo) return;
    const std::wstring display = L"Same as this display (" + NitsText(HdrDisplayPeak()) + L")";
    std::vector<std::wstring> items{L"No setting in the game (10,000 nits)", display};
    for (int nits : kHdrGamePeaks) items.push_back(NitsText(nits));
    // Refilled only when the display's peak changes (the second item).
    wchar_t current[96]{};
    if (SendMessageW(combo, CB_GETCOUNT, 0, 0) == static_cast<LRESULT>(items.size()) && SendMessageW(combo, CB_GETLBTEXTLEN, 1, 0) < 95) {
        SendMessageW(combo, CB_GETLBTEXT, 1, reinterpret_cast<LPARAM>(current));
        if (display == current) return;
    }
    const int sel = static_cast<int>(SendMessageW(combo, CB_GETCURSEL, 0, 0));
    SendMessageW(combo, CB_RESETCONTENT, 0, 0);
    for (const auto& item : items) SendMessageW(combo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(item.c_str()));
    if (sel >= 0) SendMessageW(combo, CB_SETCURSEL, sel, 0);
}

// What FlatlinePacer.dll should do in the game now.
pc::HdrFixRequest HdrFixRequestNow() {
    pc::HdrFixRequest r;
    if (!HdrFixWantedNow()) return r;
    const auto rule = RuleFor(g_limiterExe);
    core::HdrFixSettings settings;
    settings.on = true;
    settings.blackFloor = rule.hdrBlackFloor;
    settings.tonemap = rule.hdrTonemap;
    settings.peakNits = rule.hdrPeakNits;
    settings.brightnessPct = rule.hdrBrightness;
    const auto params = core::MakeHdrFixParams(settings, 0);
    r.on = true;
    r.blackFloor = params.blackFloor;
    r.whiteNits = static_cast<int>(std::lround(params.whiteNits));   // 1.50: 203 nits, the HDR standard's white.
    r.brightnessPct = rule.hdrBrightness;
    r.gamePeakNits = HdrGamePeakNits(rule);
    r.targetNits = !rule.hdrTonemap ? 0 : rule.hdrPeakNits > 0 ? rule.hdrPeakNits : -1;   // -1: the display's peak, as the game's own display reports it.
    // Motion clarity has its own split screen: the two together would hide each other.
    const bool motion = MotionRuns(g_limiterExe) != core::MotionMode::Off;
    r.compare = g_hdrFixCompare && !motion;
    return r;
}

void ApplyHdrFix() { pc::SetHdrFix(HdrFixRequestNow()); }

void SaveHdrFixRule(const std::function<void(core::GameRule&)>& change) {
    if (!LimiterHasGame()) return;
    auto rule = RuleFor(g_limiterExe);
    change(rule);
    g_gameRules.Set(g_limiterExe, rule);
    SaveGameRules();
    if (rule.hdrFix && LimiterGameRunning() && g_hdrDisplayStale) ReadHdrDisplay();
    ApplyHdrFix();   // Before the tick, which may let go of the game.
    LimiterTick();   // Loads FlatlinePacer.dll into the game when it isn't there yet.
    ApplyHdrFix();
}

std::wstring HdrFixStatusText() {
    if (!LimiterHasGame()) return L"Start a game to set its HDR fixes.";
    const auto rule = RuleFor(g_limiterExe);
    if (!rule.hdrFix) return L"Off for " + g_limiterExe + L".";
    if (!LimiterGameRunning()) return L"On for " + g_limiterExe + L". They start with the game.";
    const auto live = pc::Status();
    if (live.state == pc::HostState::Blocked) return L"Not available: this game has anti-cheat, so Flatline can't draw in it.";
    if (live.state == pc::HostState::Failed) return L"Not available: " + (live.reason.empty() ? std::wstring(L"Flatline couldn't load into the game.") : live.reason);
    if (live.state != pc::HostState::Running || live.processId != g_limiterPid) return L"Starting…";
    if (live.dllVersion < 14200) return L"Restart the game: it still has an older Flatline part loaded.";
    switch (live.hdrFixState) {
    case core::kHdrFixRunning: return L"On: fixing the game's HDR.";
    case core::kHdrFixWaitingForHdr: case core::kHdrFixMadeHdr: return core::HdrFixIdleText(HdrGameNow());   // 1.58
    case core::kHdrFixUnsupported: return L"Not available in this game. The fixes work in DirectX 11, 12 and Vulkan games.";
    case core::kHdrFixLateLoad: return L"Restart the game with Flatline running: Vulkan games need Flatline from the start.";
    case core::kHdrFixFailed: return L"Flatline couldn't draw in this game.";
    default: return L"Starting…";
    }
}

void SyncHdrFixControls() {
    auto& c = g_controls;
    if (!c.hdrFixOn) return;
    const bool game = LimiterHasGame();
    const auto rule = game ? RuleFor(g_limiterExe) : core::GameRule{};
    auto enable = EnableControl;
    enable(c.hdrFixOn, game);
    const bool on = game && rule.hdrFix;
    for (HWND control : {c.hdrFixBlack, c.hdrFixTonemap, c.hdrFixGainLabel, c.hdrFixGain, c.hdrFixGainReadout}) enable(control, on);
    for (HWND control : {c.hdrFixGamePeakLabel, c.hdrFixGamePeak, c.hdrFixPeakLabel, c.hdrFixPeak, c.hdrFixPeakReadout, c.hdrFixPeakInfo}) enable(control, on && rule.hdrTonemap);
    // 1.50: the game's own peak (its HDR menu).
    FillHdrGamePeaks();
    if (!SendMessageW(c.hdrFixGamePeak, CB_GETDROPPEDSTATE, 0, 0)) SetComboSelIfChanged(c.hdrFixGamePeak, HdrGamePeakIndex(rule.hdrGamePeakNits));
    // With motion clarity on, its own split screen (Motion tab) is the one that works.
    enable(c.hdrFixCompare, on && MotionRuns(g_limiterExe) == core::MotionMode::Off);
    for (HWND check : {c.hdrFixOn, c.hdrFixBlack, c.hdrFixTonemap, c.hdrFixCompare}) InvalidateRect(check, nullptr, FALSE);
    // Peak brightness: 200 nits to the display's peak; the right end follows the display.
    const int maxPeak = HdrDisplayPeak();
    if (static_cast<int>(SendMessageW(c.hdrFixPeak, TBM_GETRANGEMAX, 0, 0)) != maxPeak) {
        SendMessageW(c.hdrFixPeak, TBM_SETRANGEMIN, FALSE, 200);
        SendMessageW(c.hdrFixPeak, TBM_SETRANGEMAX, TRUE, maxPeak);
    }
    const int peak = rule.hdrPeakNits > 0 ? std::min(rule.hdrPeakNits, maxPeak) : maxPeak;
    if (static_cast<int>(SendMessageW(c.hdrFixPeak, TBM_GETPOS, 0, 0)) != peak) SendMessageW(c.hdrFixPeak, TBM_SETPOS, TRUE, peak);
    SetTextIfChanged(c.hdrFixPeakReadout, std::to_wstring(peak) + L" nits");
    // 1.50: a game whose own peak (times the brightness) fits is left as it is.
    const double source = core::HdrFixSourceNits(HdrGamePeakNits(rule), std::clamp(rule.hdrBrightness, 50, 200) / 100.0);
    std::wstring info;
    if (!core::HdrFixNeedsFit(source, peak))
        info = L"The game's highlights already fit under " + std::to_wstring(peak) + L" nits: they are left as they are.";
    else if (peak >= maxPeak)
        info = L"Highlights are fitted under your display's peak, so they keep their detail.";
    else
        info = L"Highlights are fitted under " + std::to_wstring(peak) + L" nits, below your display's " + std::to_wstring(maxPeak) + L".";
    if (rule.hdrGamePeakNits == 0 && core::HdrFixNeedsFit(source, peak))
        info += L" Match Game's peak brightness above to the game's HDR menu.";
    SetTextIfChanged(c.hdrFixPeakInfo, info);
    const int gain = std::clamp(rule.hdrBrightness, 50, 200);
    if (static_cast<int>(SendMessageW(c.hdrFixGain, TBM_GETPOS, 0, 0)) != gain) SendMessageW(c.hdrFixGain, TBM_SETPOS, TRUE, gain);
    SetTextIfChanged(c.hdrFixGainReadout, std::to_wstring(gain) + L"%");
    std::wstring status = HdrFixStatusText();
    // A mod that already makes the game's HDR: the fixes would apply on top of it.
    if (on && g_overlays.pid == g_limiterPid && (g_overlays.hdrTools.count(core::HdrTool::RenoDx) || g_overlays.hdrTools.count(core::HdrTool::Luma)))
        status += L" A RenoDX or Luma mod already fixes this game's HDR, so these fixes may be too much.";
    SetTextIfChanged(c.hdrFixStatus, status);
}

void SyncHdrControls();

// --- SDR to HDR (1.43, core/sdr_hdr.h) -------------------------------------------

bool SdrHdrWantedNow() { return LimiterGameRunning() && RuleFor(g_limiterExe).sdrHdr; }

// SDR white: Windows' SDR content brightness (200 nits when unknown).
int SdrWhiteNits() { return g_hdrDisplay.known && g_hdrDisplay.sdrWhiteNits >= 80 ? g_hdrDisplay.sdrWhiteNits : 200; }

pc::SdrHdrRequest SdrHdrRequestFor(const std::wstring& exe) {
    pc::SdrHdrRequest r;
    const auto rule = RuleFor(exe);
    if (!rule.sdrHdr) return r;
    r.on = true;
    r.whiteNits = SdrWhiteNits();
    r.srgb = rule.sdrHdrSrgb;
    // 1.51 Highlights Off: the SDR picture at paper white with gamma 2.2 only, no
    // stretch and no bright-scene pass (peak = white works with every DLL since 1.43).
    if (rule.sdrHdrHighlights == static_cast<int>(core::SdrHdrHighlights::Off)) {
        r.highlights = static_cast<int>(core::SdrHdrHighlights::Normal);
        r.peakNits = r.whiteNits;
        r.fullFrameNits = 0;
        return r;
    }
    r.highlights = rule.sdrHdrHighlights;
    r.peakNits = core::SdrHdrPeakFor(rule.sdrHdrPeakNits, HdrDisplayPeak());
    const double fullFrame = g_hdrDisplay.known && g_hdrDisplay.hdrOn ? g_hdrDisplay.fullFrameNits : 0;
    r.fullFrameNits = static_cast<int>(std::lround(core::SdrHdrBudgetNits(rule.sdrHdrLimit, fullFrame, r.whiteNits, r.peakNits)));
    return r;
}

void ApplySdrHdrFor(const std::wstring& exe) {
    if (RuleFor(exe).sdrHdr && g_hdrDisplayStale) ReadHdrDisplay();
    pc::SetSdrHdr(SdrHdrRequestFor(exe));
}

void ApplySdrHdr() { pc::SetSdrHdr(SdrHdrWantedNow() ? SdrHdrRequestFor(g_limiterExe) : pc::SdrHdrRequest{}); }

void SaveSdrHdrRule(const std::function<void(core::GameRule&)>& change) {
    if (!LimiterHasGame()) return;
    auto rule = RuleFor(g_limiterExe);
    change(rule);
    g_gameRules.Set(g_limiterExe, rule);
    SaveGameRules();
    if (rule.sdrHdr && LimiterGameRunning() && g_hdrDisplayStale) ReadHdrDisplay();
    ApplySdrHdr();
    LimiterTick();   // Loads FlatlinePacer.dll into the game when it isn't there yet.
    ApplySdrHdr();
    SyncGameStartWatch();   // Games with SDR to HDR are joined as they start.
}

// The two switches on the HDR tab that load Flatline into the game: on only after ConfirmLoad.
void ToggleHdrRule(bool core::GameRule::*on, const wchar_t* feature, void (*save)(const std::function<void(core::GameRule&)>&)) {
    if (!LimiterHasGame()) return;
    const bool turnOn = !(RuleFor(g_limiterExe).*on);
    if (turnOn && !ConfirmLoad(feature)) return;
    save([=](core::GameRule& rule) { rule.*on = turnOn; rule.loadTold = rule.loadTold || turnOn; });
}

std::wstring SdrHdrStatusText() {
    if (!LimiterHasGame()) return L"Start a game to make it HDR.";
    const auto rule = RuleFor(g_limiterExe);
    if (!rule.sdrHdr) return L"Off for " + g_limiterExe + L".";
    if (!LimiterGameRunning()) return L"On for " + g_limiterExe + L". It starts with the game.";
    const auto live = pc::Status();
    if (live.state == pc::HostState::Blocked) return L"Not available: this game has anti-cheat, so Flatline can't draw in it.";
    if (live.state == pc::HostState::Failed) return L"Not available: " + (live.reason.empty() ? std::wstring(L"Flatline couldn't load into the game.") : live.reason);
    if (live.state != pc::HostState::Running || live.processId != g_limiterPid) return L"Starting…";
    if (live.dllVersion < 14300) return L"Restart the game: it still has an older Flatline part loaded.";
    std::wstring text;
    switch (live.sdrHdrState) {
    case core::kSdrHdrRunning: text = L"On: the game is in HDR."; break;
    case core::kSdrHdrWaiting: text = L"Waiting for the game. If this stays, change its resolution or window mode once."; break;
    case core::kSdrHdrNativeHdr:
        if (live.hdrMadeBy == core::HdrMadeBy::Phosphor) return L"Off: Phosphor's HDR switch already makes this game HDR. Turn one of them off.";   // 1.58
        return L"The game has its own HDR on. Use Fixes for HDR games above.";
    case core::kSdrHdrUnsupported:
        if (live.sdrHdrReason == core::kSdrHdrReasonApi) return L"Not available in this game: SDR to HDR works in DirectX 11 and 12 games.";
        return L"Not available: this game's picture format can't be converted.";
    case core::kSdrHdrBlocked:
        switch (live.sdrHdrReason) {
        case core::kSdrHdrReasonFrameGeneration: return L"Off: this game includes DLSS Frame Generation, which SDR to HDR doesn't work with.";
        case core::kSdrHdrReasonSpecialK: return L"Off: Special K is in this game, and it has its own HDR.";
        case core::kSdrHdrReasonHdrMod: return L"Off: an HDR mod (RenoDX, Luma or the AutoHDR add-on) is in this game already.";
        case core::kSdrHdrReasonVkd3d: return L"Not available: this game runs DirectX 12 through Vulkan (vkd3d-proton).";
        case core::kSdrHdrReasonDxvk: return L"Not available: this game runs DirectX 11 through Vulkan (DXVK).";
        case core::kSdrHdrReasonPhosphor: return L"Off: Phosphor's HDR switch already makes this game HDR. Turn one of them off.";
        case core::kSdrHdrReasonWrapper: return L"Off: ReShade or another tool wraps this game's picture. Use a ReShade HDR add-on instead.";
        default: return L"Off because of another tool in this game.";
        }
    case core::kSdrHdrDisplaySdr:
        // 1.58: Windows HDR turned on after the game set up its picture (Phosphor turns it on as a game starts).
        if (live.hdrDisplayOn || (g_hdrDisplay.known && g_hdrDisplay.hdrOn))
            return L"Windows HDR came on after the game started. Change the game's window mode once, or restart it.";
        return L"Turn on Windows HDR above, then restart the game.";
    case core::kSdrHdrFailed: return L"Flatline couldn't convert this game's picture, so it stays in SDR.";
    default: return L"Starting…";
    }
    // Two conversions at once would stack.
    if (g_rtxHdr == 1) text += L" RTX HDR is also on for this game: turn one of them off.";
    else if (g_hdrAutoGlobal || g_hdrAutoForced) text += L" Windows Auto HDR is also on: turn one of them off.";
    return text;
}

void SyncSdrHdrControls() {
    auto& c = g_controls;
    if (!c.sdrHdrOn) return;
    const bool game = LimiterHasGame();
    const auto rule = game ? RuleFor(g_limiterExe) : core::GameRule{};
    auto enable = EnableControl;
    enable(c.sdrHdrOn, game);
    const bool on = game && rule.sdrHdr;
    // 1.51: with Highlights Off only the colors are fixed: the peak and the bright-scene limit don't apply.
    const bool highlights = on && rule.sdrHdrHighlights != static_cast<int>(core::SdrHdrHighlights::Off);
    for (HWND control : {c.sdrHdrHighlightsLabel, c.sdrHdrHighlights, c.sdrHdrSrgb}) enable(control, on);
    for (HWND control : {c.sdrHdrPeakLabel, c.sdrHdrPeak, c.sdrHdrPeakReadout, c.sdrHdrPeakInfo, c.sdrHdrLimit}) enable(control, highlights);
    if (!SendMessageW(c.sdrHdrHighlights, CB_GETDROPPEDSTATE, 0, 0)) SetComboSelIfChanged(c.sdrHdrHighlights, std::clamp(rule.sdrHdrHighlights, 0, 2));
    for (HWND check : {c.sdrHdrOn, c.sdrHdrLimit, c.sdrHdrSrgb}) InvalidateRect(check, nullptr, FALSE);
    const int maxPeak = std::max(HdrDisplayPeak(), core::kSdrHdrMinPeakNits);
    if (static_cast<int>(SendMessageW(c.sdrHdrPeak, TBM_GETRANGEMAX, 0, 0)) != maxPeak) {
        SendMessageW(c.sdrHdrPeak, TBM_SETRANGEMIN, FALSE, core::kSdrHdrMinPeakNits);
        SendMessageW(c.sdrHdrPeak, TBM_SETRANGEMAX, TRUE, maxPeak);
    }
    const int peak = core::SdrHdrPeakFor(rule.sdrHdrPeakNits, maxPeak);
    if (static_cast<int>(SendMessageW(c.sdrHdrPeak, TBM_GETPOS, 0, 0)) != peak) SendMessageW(c.sdrHdrPeak, TBM_SETPOS, TRUE, peak);
    SetTextIfChanged(c.sdrHdrPeakReadout, std::to_wstring(peak) + L" nits");
    const bool highlightsOff = rule.sdrHdrHighlights == static_cast<int>(core::SdrHdrHighlights::Off);
    SetTextIfChanged(c.sdrHdrPeakInfo, !highlightsOff
        ? L"Only the brightest parts go up to this. White stays at " + std::to_wstring(SdrWhiteNits()) +
              L" nits."
        : L"Highlights are off: the game keeps its SDR brightness (" + std::to_wstring(SdrWhiteNits()) +
              L" nits).");
    SetTextIfChanged(c.sdrHdrStatus, SdrHdrStatusText());
}

// Phosphor shows this game in HDR, from its own word or from what Flatline's limiter sees in the game.
bool PhosphorMakesHdr() {
    if (!LimiterGameRunning()) return false;
    if (const auto live = pc::Status(); live.processId == g_limiterPid && live.hdrMadeBy == core::HdrMadeBy::Phosphor) return true;
    if (!g_overlays.phosphor || g_overlays.pid != g_limiterPid) return false;
    spikebuster::phosphor::StatusReader reader;
    return reader.Open(g_limiterPid) && reader.Read().makesHdr;
}

std::wstring g_hdrSwitchMessage;   // Windows refused; gone at the next click or display change.

// 2.11: Windows HDR on or off, only ever from a click. It stays that way when Flatline closes.
void ToggleWindowsHdr() {
    ReadHdrDisplay();   // It may have changed in Windows since.
    if (core::HdrSwitchFor(g_hdrDisplay, WindowsHdrOn() && PhosphorMakesHdr()).enabled) {
        const bool ok = spikebuster::hdr::SetWindowsHdr(HdrMonitor(), !g_hdrDisplay.hdrOn);
        ReadHdrDisplay();
        g_hdrDisplayStale = ok;   // Windows may take a moment: read again at the next tick.
        g_hdrSwitchMessage = ok ? L"" : L"Windows didn't allow it. Try Windows HDR settings.";
    }
    SyncHdrControls();
    LayoutSettingsControls(g_settingsWindow);
}

void SyncHdrControls() {
    auto& c = g_controls;
    if (!c.hdrDisplay) return;
    const auto hdrSwitch = core::HdrSwitchFor(g_hdrDisplay, WindowsHdrOn() && PhosphorMakesHdr());
    EnableWindow(c.hdrSwitch, hdrSwitch.enabled);
    SetTextIfChanged(c.hdrSwitchNote, hdrSwitch.note.empty() ? g_hdrSwitchMessage : hdrSwitch.note);
    static bool shownOn = false;
    if (shownOn != hdrSwitch.on) { shownOn = hdrSwitch.on; InvalidateRect(c.hdrSwitch, nullptr, FALSE); }
    SyncHdrFixControls();
    SyncSdrHdrControls();
    const auto game = HdrGameNow();
    SetTextIfChanged(c.hdrDisplay, core::HdrDisplaySummary(g_hdrDisplay));
    SetTextIfChanged(c.hdrGame, core::HdrGameSummary(game));
    std::wstring warnings, notes, gameNotes;
    for (const auto& note : core::HdrNotes(g_hdrDisplay, game)) {
        auto& text = note.warning ? warnings : note.game ? gameNotes : notes;
        text += (text.empty() ? L"" : L"\n\n") + note.text;
    }
    SetTextIfChanged(c.hdrWarnings, warnings);
    SetTextIfChanged(c.hdrNotes, notes);
    SetTextIfChanged(c.hdrGameNotes, gameNotes);
    const bool hdrOn = g_hdrDisplay.known && g_hdrDisplay.hdrOn;
    SetTextIfChanged(c.hdrCalibrate, g_hdrDisplay.calibrated == 1 ? L"Calibrate again…" : L"Get Windows HDR Calibration…");
    EnableWindow(c.hdrCalibrate, hdrOn);
    // Results belong to one game: a new game starts with a fresh button.
    if (!g_hdrFoundFor.empty() && g_hdrFoundFor != g_limiterExe) { g_hdrFound.clear(); g_hdrFoundFor.clear(); g_hdrModsMessage.clear(); }
    EnableWindow(c.hdrFind, LimiterHasGame() && !g_hdrModsBusy);
    SetTextIfChanged(c.hdrFind, g_hdrModsBusy ? L"Looking…" : L"Find HDR mods");
    SetTextIfChanged(c.hdrModsStatus, g_hdrModsMessage);
    if (!g_presetFor.empty() && g_presetFor != g_limiterExe) { g_presetMessage.clear(); g_presetFor.clear(); }
    EnableWindow(c.presetImport, LimiterHasGame());
    SetTextIfChanged(c.presetStatus, LimiterHasGame() || !g_presetMessage.empty() ? g_presetMessage : std::wstring(L"Start a game to import a preset for it."));
    for (size_t i = 0; i < c.hdrModLinks.size(); ++i)
        if (i < g_hdrFound.size()) SetTextIfChanged(c.hdrModLinks[i], HdrModLabel(g_hdrFound[i]));
    // 1.50: the lists' own warnings (online bans, anti-cheat), as plain text.
    std::wstring modWarnings;
    for (const auto& mod : g_hdrFound)
        if (!mod.warning.empty()) modWarnings += (modWarnings.empty() ? L"" : L"\n") + (mod.source == core::HdrModSource::RenoDx ? std::wstring(L"RenoDX: ") : std::wstring(L"Luma: ")) + mod.name + L": " + mod.warning;
    SetTextIfChanged(c.hdrModsWarnings, modWarnings);
}

void ShowHdrResults() {
    g_hdrFound.clear();
    g_hdrFoundFor = g_limiterExe;
    const auto names = HdrGameNames();
    const auto found = core::MatchHdrMods(g_hdrModList, names);
    const std::wstring game = names.empty() ? g_limiterExe : names.front();
    if (found.empty()) {
        core::HdrMod reno, luma;
        reno.name = L"Open the RenoDX mod list"; reno.link = kRenoDxListPage; reno.group = L"list";
        luma.source = core::HdrModSource::Luma; luma.name = L"Open the Luma mod list"; luma.link = kLumaListPage; luma.group = L"list";
        g_hdrFound = {reno, luma};
        // 1.58: a game no list names may still work with RenoDX's mod for its engine.
        const auto engine = HdrGameEngine();
        const auto engineMods = core::EngineHdrMods(engine);
        if (!engineMods.empty()) {
            g_hdrModsMessage = L"No mod made for " + game + L" is listed. It's a " + std::wstring(engine == core::GameEngine::Unity ? L"Unity" : L"Unreal") +
                               L" game, so RenoDX's mod for that engine may work.";
            g_hdrFound.insert(g_hdrFound.begin(), engineMods.front());
        } else {
            g_hdrModsMessage = L"No RenoDX or Luma mod found for " + game + L". The lists may use another name.";
        }
    } else {
        g_hdrModsMessage = found.size() == 1 ? L"1 mod found for " + game + L"." : std::to_wstring(found.size()) + L" mods found for " + game + L".";
        g_hdrModsMessage += L" The download is on the mod's page.";
        g_hdrFound.assign(found.begin(), found.begin() + std::min<size_t>(found.size(), kHdrModLinks));
    }
}

// 1.44: HDR tab > "Import a ReShade preset…" (core/reshade_preset.h). The file is only read.
void ImportReShadePresetFile() {
    if (!LimiterHasGame()) return;
    std::array<wchar_t, 32768> path{};
    std::wstring folder;
    if (const auto exe = HdrGameExePath(); !exe.empty()) folder = std::filesystem::path(exe).parent_path().wstring();
    OPENFILENAMEW dialog{sizeof(dialog)};
    dialog.hwndOwner = g_settingsWindow;
    dialog.lpstrFilter = L"ReShade presets (*.ini)\0*.ini\0All files (*.*)\0*.*\0\0";
    dialog.lpstrFile = path.data(); dialog.nMaxFile = static_cast<DWORD>(path.size());
    dialog.lpstrInitialDir = folder.empty() ? nullptr : folder.c_str();
    dialog.lpstrTitle = L"Import a ReShade preset";
    dialog.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_DONTADDTORECENT;
    if (!GetOpenFileNameW(&dialog)) return;
    const std::filesystem::path file(path.data());
    const std::wstring name = file.filename().wstring();
    std::string text;
    {
        std::ifstream in(file, std::ios::binary);
        constexpr std::streamsize kMax = 1 << 20;   // Presets are a few KB.
        text.resize(static_cast<size_t>(kMax));
        if (in) in.read(text.data(), kMax);
        text.resize(in || in.eof() ? static_cast<size_t>(in.gcount()) : 0);
    }
    g_presetFor = g_limiterExe;
    if (text.empty()) {
        g_presetMessage = L"Couldn't read " + name + L".";
    } else {
        const auto result = core::ImportReShadePreset(text);
        std::wstring message;
        if (!result.changes) {
            message = L"Nothing imported from " + name + L". " + result.note;
        } else if (const auto now = RuleFor(g_limiterExe); (result.hdrGame ? result.hdrFix && !now.hdrFix : result.sdrHdr && !now.sdrHdr) &&
                   !ConfirmLoad(result.hdrGame ? L"The HDR fix" : L"SDR to HDR")) {
            message = L"Nothing imported from " + name + L". It would turn on a feature that loads into the game.";
        } else {
            const auto change = [&](core::GameRule& r) { core::ApplyPresetImport(result, r); r.loadTold = r.loadTold || r.LoadsFeatures(); };
            if (result.hdrGame) SaveHdrFixRule(change);
            else SaveSdrHdrRule(change);
            message = L"Imported " + std::wstring(core::PresetEffectName(result.effect)) + L" from " + name + L" for " + g_limiterExe + L":";
            for (const auto& line : result.applied) message += L"\n• " + line;
            if (!result.skipped.empty()) {
                message += L"\nNot imported (Flatline has no match): ";
                for (size_t i = 0; i < result.skipped.size(); ++i) message += (i ? L", " : L"") + result.skipped[i];
                message += L".";
            }
            if (!result.note.empty()) message += L"\n" + result.note;
        }
        g_presetMessage = message;
    }
    SyncHdrControls();
    LayoutSettingsControls(g_settingsWindow);
}

void FindHdrMods() {
    if (g_hdrModsBusy || !LimiterHasGame()) return;
    if (g_hdrModsLoaded) { ShowHdrResults(); SyncHdrControls(); LayoutSettingsControls(g_settingsWindow); return; }
    g_hdrModsBusy = true;
    g_hdrModsMessage = L"Reading the RenoDX and Luma mod lists from GitHub…";
    SyncHdrControls();
    LayoutSettingsControls(g_settingsWindow);
    HWND target = g_settingsWindow;
    std::thread([target] {
        auto* result = new HdrModsResult;
        std::wstring renoError, lumaError;
        std::string body;
        if (updater::FetchText(kRenoDxListUrl, body, renoError)) {
            auto mods = core::ParseHdrModList(body, core::HdrModSource::RenoDx, kRenoDxListPage);
            result->mods.insert(result->mods.end(), mods.begin(), mods.end());
        }
        body.clear();
        if (updater::FetchText(kLumaListUrl, body, lumaError)) {
            auto mods = core::ParseHdrModList(body, core::HdrModSource::Luma, kLumaListPage);
            result->mods.insert(result->mods.end(), mods.begin(), mods.end());
        }
        if (result->mods.empty()) result->error = renoError.empty() ? lumaError : renoError;
        if (!PostMessageW(target, kHdrModsMessage, 0, reinterpret_cast<LPARAM>(result))) delete result;
    }).detach();
}

void OnHdrModsRead(LPARAM lParam) {
    std::unique_ptr<HdrModsResult> result(reinterpret_cast<HdrModsResult*>(lParam));
    g_hdrModsBusy = false;
    if (result->mods.empty()) {
        g_hdrFoundFor = g_limiterExe;   // The message belongs to this game too.
        g_hdrModsMessage = L"The mod lists couldn't be read. " + (result->error.empty() ? std::wstring(L"They may have moved.") : result->error) + L" Try again later.";
        g_hdrFound.clear();
    } else {
        g_hdrModList = std::move(result->mods);
        g_hdrModsLoaded = true;
        ShowHdrResults();
    }
    SyncHdrControls();
    LayoutSettingsControls(g_settingsWindow);
}

// Once a second: the game's part follows the game while the tab is open.
void HdrTick() {
    static DWORD lastPid = 0;
    if (g_limiterPid != lastPid) { lastPid = g_limiterPid; g_hdrDisplayStale = true; }   // A game started or closed: it may be on another display.
    const bool showing = g_controls.hdrGame && AppShowing(kHdrTab);
    // 1.42: the fixes need Windows' SDR white for the black floor, read once per game or display change.
    if (g_hdrDisplayStale && (showing || HdrFixWantedNow() || SdrHdrWantedNow())) ReadHdrDisplay();
    ApplyHdrFix();
    ApplySdrHdr();
    if (!showing) return;
    auto texts = [] {
        return ControlText(g_controls.hdrSwitchNote) + L"|" + ControlText(g_controls.hdrDisplay) + L"|" + ControlText(g_controls.hdrGame) + L"|" + ControlText(g_controls.hdrGameNotes) + L"|" +
               ControlText(g_controls.hdrWarnings) + L"|" + ControlText(g_controls.hdrNotes) + L"|" + ControlText(g_controls.hdrModsStatus) + L"|" + ControlText(g_controls.hdrModsWarnings) + L"|" +
               ControlText(g_controls.hdrFixStatus) + L"|" + ControlText(g_controls.hdrFixPeakInfo) + L"|" +
               ControlText(g_controls.sdrHdrStatus) + L"|" + ControlText(g_controls.sdrHdrPeakInfo) + L"|" + ControlText(g_controls.presetStatus) + L"|" +
               std::to_wstring(g_hdrFound.size());
    };
    const auto before = texts();
    SyncHdrControls();
    if (texts() != before) LayoutSettingsControls(g_settingsWindow);
}

// Opening the tab reads everything again: Windows settings may have changed meanwhile.
void OnHdrTabShown() {
    g_hdrGamePid = 0;   // Auto HDR again.
    ReadHdrDisplay();
    SyncHdrControls();
}

int LayoutHdrPage(int w) {
    auto& c = g_controls;
    const int row = RowH();
    const int line = UiTextHeight();
    int y = -g_scroll[kHdrTab] + Ui(4);
    auto text = [&](HWND control, int gap) {
        const auto value = ControlText(control);
        SetVisible(control, !value.empty());
        if (value.empty()) return;
        const int h = UiWrappedTextHeight(value, w);
        Place(control, 0, y, w, h);
        y += h + gap;
    };
    auto header = [&](HWND control) {
        Place(control, 0, y, w, line + Ui(4));
        y += line + Ui(6);
    };
    text(c.hdrWarnings, Ui(14));
    const int beside = w - PlaceGuide(core::Guide::Hdr, y, w, line);
    Place(c.hdrDisplayHeader, 0, y, beside, line + Ui(4));
    y += line + Ui(6);
    Place(c.hdrSwitch, 0, y, w, row);
    y += row + Ui(4);
    text(c.hdrSwitchNote, Ui(8));
    text(c.hdrDisplay, Ui(8));
    text(c.hdrNotes, Ui(10));
    y = FlowButtons({c.hdrCalibrate, c.hdrWindowsSettings}, y, w) + Ui(20);
    header(c.hdrGameHeader);
    text(c.hdrGame, Ui(8));
    text(c.hdrGameNotes, Ui(8));
    y += Ui(12);
    // Fixes for HDR games (1.42).
    {
        header(c.hdrFixHeader);
        text(c.hdrFixHint, Ui(8));
        auto check = [&](HWND control, int indent) { Place(control, indent, y, w - indent, row); y += row; };
        check(c.hdrFixOn, 0);
        const int indent = Ui(26);   // The three settings belong to "Fix this game's HDR".
        check(c.hdrFixBlack, indent);
        check(c.hdrFixTonemap, indent);
        y += Ui(4);
        const int readW = std::max(SliderReadoutWidth(), UiTextWidth(L"10000 nits") + Ui(4));
        // Both sliders share one indent and one label column.
        const int labelW = MaxTextWidth({L"Game's peak brightness", L"Brightest highlights", L"Overall brightness"}) + Ui(16);
        // 1.50: the game's own peak, a list in the same label column.
        {
            const int left = indent;
            const int comboW = ComboFitWidth(c.hdrFixGamePeak);
            const bool stacked = left + labelW + comboW > w;
            int x = left + labelW;
            if (stacked) { Place(c.hdrFixGamePeakLabel, left, y, w - left, line + Ui(4)); y += line + Ui(6); x = left; }
            else Place(c.hdrFixGamePeakLabel, left, y, labelW, row);
            Place(c.hdrFixGamePeak, x, y + (row - Ui(28)) / 2, std::min(comboW, w - x), Ui(300));
            y += row + Ui(4);
        }
        auto slider = [&](HWND label, HWND control, HWND readout, int left) {
            const bool stacked = left + labelW + Ui(120) + readW > w;
            int x = left + labelW;
            if (stacked) { Place(label, left, y, w - left, line + Ui(4)); y += line + Ui(6); x = left; }
            else Place(label, left, y, labelW, row);
            const int sliderW = std::max(Ui(80), w - x - readW - Ui(4));
            Place(control, x, y + (row - Ui(24)) / 2, sliderW, Ui(24));
            Place(readout, x + sliderW + Ui(4), y, readW, row);
            y += row + Ui(4);
        };
        slider(c.hdrFixPeakLabel, c.hdrFixPeak, c.hdrFixPeakReadout, indent);
        {
            const int x = indent;
            const auto value = ControlText(c.hdrFixPeakInfo);
            const int h = UiWrappedTextHeight(value, w - x);
            Place(c.hdrFixPeakInfo, x, y, w - x, h);
            y += h + Ui(8);
        }
        slider(c.hdrFixGainLabel, c.hdrFixGain, c.hdrFixGainReadout, indent);
        check(c.hdrFixCompare, indent);
        y += Ui(6);
        text(c.hdrFixStatus, Ui(20));
    }
    // SDR to HDR (1.43).
    {
        header(c.sdrHdrHeader);
        text(c.sdrHdrHint, Ui(8));
        Place(c.sdrHdrOn, 0, y, w, row);
        y += row + Ui(4);
        const int indent = Ui(26);   // The settings belong to "Make this game HDR".
        const int readW = std::max(SliderReadoutWidth(), UiTextWidth(L"10000 nits") + Ui(4));
        const int labelW = MaxTextWidth({L"Game's peak brightness", L"Brightest highlights", L"Overall brightness"}) + Ui(16);   // The same column as the fixes above.
        const bool stacked = indent + labelW + Ui(120) + readW > w;
        int x = indent + labelW;
        // 1.51: Highlights, a list in the same label column, above the peak.
        {
            const int comboW = ComboFitWidth(c.sdrHdrHighlights);
            const bool comboStacked = indent + labelW + comboW > w;
            int cx = indent + labelW;
            if (comboStacked) { Place(c.sdrHdrHighlightsLabel, indent, y, w - indent, line + Ui(4)); y += line + Ui(6); cx = indent; }
            else Place(c.sdrHdrHighlightsLabel, indent, y, labelW, row);
            Place(c.sdrHdrHighlights, cx, y + (row - Ui(28)) / 2, std::min(comboW, w - cx), Ui(300));
            y += row + Ui(4);
        }
        if (stacked) { Place(c.sdrHdrPeakLabel, indent, y, w - indent, line + Ui(4)); y += line + Ui(6); x = indent; }
        else Place(c.sdrHdrPeakLabel, indent, y, labelW, row);
        const int sliderW = std::max(Ui(80), w - x - readW - Ui(4));
        Place(c.sdrHdrPeak, x, y + (row - Ui(24)) / 2, sliderW, Ui(24));
        Place(c.sdrHdrPeakReadout, x + sliderW + Ui(4), y, readW, row);
        y += row + Ui(4);
        {
            const auto value = ControlText(c.sdrHdrPeakInfo);
            const int h = UiWrappedTextHeight(value, w - indent);
            Place(c.sdrHdrPeakInfo, indent, y, w - indent, h);
            y += h + Ui(8);
        }
        Place(c.sdrHdrLimit, indent, y, w - indent, row);
        y += row;
        Place(c.sdrHdrSrgb, indent, y, w - indent, row);
        y += row + Ui(6);
        text(c.sdrHdrStatus, Ui(20));
    }
    // ReShade preset import (1.44).
    header(c.presetHeader);
    text(c.presetHint, Ui(8));
    y = FlowButtons({c.presetImport}, y, w) + Ui(8);
    text(c.presetStatus, Ui(20));
    header(c.hdrModsHeader);
    text(c.hdrModsHint, Ui(8));
    y = FlowButtons({c.hdrFind}, y, w) + Ui(8);
    text(c.hdrModsStatus, Ui(8));
    for (size_t i = 0; i < c.hdrModLinks.size(); ++i) {
        const bool shown = i < g_hdrFound.size();
        SetVisible(c.hdrModLinks[i], shown);
        if (!shown) continue;
        // As wide as its text, up to the page: longer names end in "…".
        Place(c.hdrModLinks[i], 0, y, std::min(w, ButtonW(ControlText(c.hdrModLinks[i]).c_str())), row);
        y += row + Ui(4);
    }
    text(c.hdrModsWarnings, Ui(8));
    y += Ui(12);
    return y + g_scroll[kHdrTab];
}

int LayoutScrollContent(int tab, int w) {
    switch (tab) {
    case kOverlayTab: return LayoutOverlayPage(w);
    case kAnalyzerTab: return LayoutAnalyzerPage(w);
    case kGsyncTab: return LayoutGsyncPage(w);
    case kMotionTab: return LayoutMotionPage(w);
    case kHdrTab: return LayoutHdrPage(w);
    case kSettingsTab: return LayoutSettingsPage(w);
    default: return 0;
    }
}

// Lays a scrolling page out if it is the one on screen (ShowActiveTab does it for the others when they open), then
// sets its scroll bar. A second pass runs when
// the scroll bar appeared or disappeared or the position was clamped.
void LayoutScrollPage(int tab) {
    HWND page = g_controls.pages[static_cast<size_t>(tab)];
    if (!page || tab != g_activeTab) return;
    auto& scroll = g_scroll[static_cast<size_t>(tab)];
    for (int pass = 0; pass < 3; ++pass) {
        RECT before{}, whole{};
        GetClientRect(page, &before);
        GetWindowRect(page, &whole);
        // The scroll bar hides when everything fits, but keeps its width, so nothing moves sideways when a
        // section opens. Content stops 16 DIP short of it, so right-aligned text never touches it.
        const int beside = static_cast<int>(whole.right - whole.left) - GetSystemMetricsForDpi(SM_CXVSCROLL, g_windowDpi);
        const int content = LayoutScrollContent(tab, std::max(Ui(40), beside - Ui(16)));
        g_contentHeight[static_cast<size_t>(tab)] = content;
        const int clamped = std::clamp(scroll, 0, std::max(0, content - static_cast<int>(before.bottom)));
        SCROLLINFO info{sizeof(info), SIF_RANGE | SIF_PAGE | SIF_POS};
        info.nMin = 0;
        info.nMax = std::max(0, content - 1);
        info.nPage = static_cast<UINT>(std::max(0, static_cast<int>(before.bottom)));
        info.nPos = clamped;
        SetScrollInfo(page, SB_VERT, &info, TRUE);
        RECT after{}; GetClientRect(page, &after);
        const bool stable = after.right == before.right && clamped == scroll;
        scroll = clamped;
        if (stable) break;
    }
}

void ScrollPage(int tab, int position) {
    if (tab < kOverviewTab || tab >= kTabCount) return;
    HWND page = g_controls.pages[static_cast<size_t>(tab)];
    RECT client{}; GetClientRect(page, &client);
    const int next = std::clamp(position, 0, std::max(0, g_contentHeight[static_cast<size_t>(tab)] - static_cast<int>(client.bottom)));
    if (next == g_scroll[static_cast<size_t>(tab)]) return;
    const int delta = g_scroll[static_cast<size_t>(tab)] - next;
    g_scroll[static_cast<size_t>(tab)] = next;
    // Move what is already drawn and repaint only the strip that came into view,
    // at once. Laying every control out again on each scroll step left the page
    // blank while the thumb was dragged at normal speed.
    SCROLLINFO info{sizeof(info), SIF_POS};
    info.nPos = next;
    SetScrollInfo(page, SB_VERT, &info, TRUE);
    ScrollWindowEx(page, 0, delta, nullptr, nullptr, nullptr, nullptr, SW_SCROLLCHILDREN | SW_INVALIDATE | SW_ERASE);
    RedrawWindow(page, nullptr, nullptr, RDW_UPDATENOW | RDW_ALLCHILDREN);
}

void LayoutSettingsControls(HWND window) {
    if (!g_controls.tabs[0]) return;
    RECT client{}; GetClientRect(window, &client);
    const int width = client.right, height = client.bottom;
    const int pad = Ui(12), row = RowH();
    // Each tab as wide as its bold label, plus an equal share of what is left.
    std::array<int, kTabCount> labelW{};
    int used = 0;
    for (int i = 0; i < kTabCount; ++i) { labelW[static_cast<size_t>(i)] = TextWidth(TabLabel(i), g_boldFont); used += labelW[static_cast<size_t>(i)]; }
    const int spare = std::max(0, width - pad * 2 - used) / kTabCount;
    int x = pad;
    for (int i = 0; i < kTabCount; ++i) {
        const int tabW = i == kTabCount - 1 ? width - pad - x : labelW[static_cast<size_t>(i)] + spare;
        Place(g_controls.tabs[static_cast<size_t>(i)], x, pad, tabW, row);
        x += tabW;
    }
    const int pageY = pad + row + Ui(12);
    // 16 DIP under the pages (1.36): room for the resize grip in the bottom-right corner.
    const int pageW = width - pad * 2, pageH = std::max(0, height - pageY - Ui(16));
    // Scrolling pages run to the window's right edge, so their scroll bar sits there.
    // The Overview reaches the right edge too when it scrolls (1.36: large text on a small screen).
    const bool overviewScrolls = pageH < OverviewMinHeight();
    for (int i = 0; i < kTabCount; ++i)
        Place(g_controls.pages[static_cast<size_t>(i)], pad, pageY, i == kOverviewTab && !overviewScrolls ? pageW : width - pad, pageH);
    // 2.10: only the page on screen. The others are laid out when they are opened (ShowActiveTab).
    if (g_activeTab == kOverviewTab) LayoutOverview(pageW, pageH);
    else LayoutScrollPage(g_activeTab);
}

// After Tab moves focus on a scrolling page, bring the focused control into view.
void ScrollFocusIntoView() {
    HWND focus = GetFocus();
    if (!focus) return;
    HWND page = GetParent(focus);
    int tab = -1;
    for (int i = kOverviewTab; i < kTabCount; ++i) if (g_controls.pages[static_cast<size_t>(i)] == page) tab = i;
    if (tab < 0) return;
    RECT r{}, pageRect{};
    GetWindowRect(focus, &r);
    MapWindowPoints(nullptr, page, reinterpret_cast<POINT*>(&r), 2);
    GetClientRect(page, &pageRect);
    int scroll = g_scroll[static_cast<size_t>(tab)];
    if (r.top < Ui(8)) scroll += r.top - Ui(8);
    else if (r.bottom > pageRect.bottom - Ui(8)) scroll += r.bottom - pageRect.bottom + Ui(8);
    ScrollPage(tab, scroll);
}

void ApplyDarkMode() {
    spikebuster::dialogs::SetDark(g_settings.darkMode);
    const BOOL enabled = g_settings.darkMode ? TRUE : FALSE;
    // Menus (tray, app picker) follow the theme: 2 = force dark, 3 = force light.
    if (g_setPreferredAppMode) g_setPreferredAppMode(g_settings.darkMode ? 2 : 3);
    if (g_flushMenuThemes) g_flushMenuThemes();
    constexpr DWORD immersiveDarkMode = 20;
    DwmSetWindowAttribute(g_settingsWindow, immersiveDarkMode, &enabled, sizeof(enabled));
    if (g_allowDarkModeForWindow) g_allowDarkModeForWindow(g_settingsWindow, enabled);
    if (g_pageBrush) DeleteObject(g_pageBrush);
    if (g_editBrush) DeleteObject(g_editBrush);
    g_pageBrush = CreateSolidBrush(PageBg());
    g_editBrush = CreateSolidBrush(g_settings.darkMode ? RGB(22, 24, 29) : RGB(255, 255, 255));
    ApplyTooltipTheme(g_tooltip);
    EnumChildWindows(g_settingsWindow, [](HWND child, LPARAM) -> BOOL {
        wchar_t cls[32]{};
        GetClassNameW(child, cls, 32);
        const bool field = _wcsicmp(cls, WC_COMBOBOXW) == 0 || _wcsicmp(cls, L"Edit") == 0;
        if (g_allowDarkModeForWindow) g_allowDarkModeForWindow(child, g_settings.darkMode ? TRUE : FALSE);
        SetWindowTheme(child, g_settings.darkMode ? (field ? L"DarkMode_CFD" : L"DarkMode_Explorer") : L"Explorer", nullptr);
        return TRUE;
    }, 0);
    RedrawWindow(g_settingsWindow, nullptr, nullptr, RDW_INVALIDATE | RDW_ALLCHILDREN | RDW_ERASE | RDW_FRAME);
    SetWindowPos(g_settingsWindow, nullptr, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);
}

// ---------------------------------------------------------------------------
// Controls.
// ---------------------------------------------------------------------------

std::vector<HWND> g_mutedText;   // Hints and secondary labels.

HWND AddButton(HWND parent, int id, const wchar_t* text) {
    HWND button = AddControl(L"BUTTON", text, BS_OWNERDRAW | WS_TABSTOP, 0, 0, 10, 10, parent, id);
    SetWindowSubclass(button, ButtonSubclassProc, 1, 0);
    return button;
}

HWND AddLabel(HWND parent, int id, const wchar_t* text, DWORD extra = SS_LEFT | SS_CENTERIMAGE) {
    return AddControl(L"STATIC", text, extra | SS_NOPREFIX, 0, 0, 10, 10, parent, id);
}

HWND AddText(HWND parent, int id, const wchar_t* text, bool muted) {
    HWND label = AddControl(L"STATIC", text, SS_LEFT | SS_NOPREFIX, 0, 0, 10, 10, parent, id);
    if (muted) g_mutedText.push_back(label);
    return label;
}

HWND AddSlider(HWND parent, int id, int low, int high, int position, int step) {
    HWND slider = AddControl(TRACKBAR_CLASSW, L"", TBS_HORZ | TBS_NOTICKS | TBS_FIXEDLENGTH | WS_TABSTOP, 0, 0, 10, 10, parent, id);
    SendMessageW(slider, TBM_SETRANGEMIN, FALSE, low);
    SendMessageW(slider, TBM_SETRANGEMAX, FALSE, high);
    SendMessageW(slider, TBM_SETLINESIZE, 0, step);
    SendMessageW(slider, TBM_SETPAGESIZE, 0, step * 4);
    SendMessageW(slider, TBM_SETPOS, TRUE, position);
    SetWindowSubclass(slider, WheelToPageSubclassProc, 1, 1);
    return slider;
}

// ---------------------------------------------------------------------------
// G-SYNC tab: apps that flicker (1.38). Windowed apps that redraw at uneven rates
// (the Xbox app, browsers, Electron apps) make OLED VRR screens flicker: their
// brightness follows the changing refresh rate. A checked app gets "Monitor
// Technology: Fixed Refresh" in its NVIDIA driver profile (nvidia_drs.h), so it
// always runs at the screen's full refresh rate with G-SYNC off. Games are not
// touched. The driver backup file is the list of what is fixed.
// ---------------------------------------------------------------------------

struct FlickerApp { std::wstring exe, name; };
constexpr std::array<std::pair<const wchar_t*, const wchar_t*>, 4> kCommonFlickerApps{{
    {L"xboxpcapp.exe", L"Xbox app"}, {L"msedge.exe", L"Microsoft Edge"}, {L"chrome.exe", L"Google Chrome"}, {L"discord.exe", L"Discord"}}};
constexpr const wchar_t* kFlickerTipAmd = L"Turns FreeSync off while this app is in front. The screen may go black for a moment.";
constexpr const wchar_t* kFlickerTip = L"Runs this app at a fixed refresh rate. Applies the next time it starts.";

std::vector<FlickerApp> g_flickerList;    // What the check boxes show, in order.
std::set<std::wstring> g_flickerFixed;    // Lower-case exe names with fixed refresh set (from the backup file).
std::map<std::wstring, bool> g_flickerPending;   // Waiting for the driver: exe -> the state asked for.
std::wstring g_flickerMessage;

std::wstring FlickerAppName(const std::wstring& exe) {
    const auto lower = core::LowerName(exe);
    for (const auto& [file, name] : kCommonFlickerApps) if (lower == file) return name;
    std::wstring name = lower.size() > 4 && lower.compare(lower.size() - 4, 4, L".exe") == 0 ? exe.substr(0, exe.size() - 4) : exe;
    if (!name.empty()) name[0] = static_cast<wchar_t>(std::towupper(name[0]));   // "spotify.exe" -> "Spotify".
    return name;
}

std::vector<FlickerApp> MakeFlickerList() {
    std::vector<std::wstring> common;
    for (const auto& [file, name] : kCommonFlickerApps) common.push_back(file);
    std::vector<FlickerApp> list;
    for (const auto& exe : core::FlickerAppList(common, g_settings.flickerApps, g_settings.flickerHidden, g_flickerFixed, static_cast<size_t>(kMaxFlickerApps)))
        list.push_back({exe, FlickerAppName(exe)});
    return list;
}

bool FlickerChecked(const std::wstring& exe) {
    const auto pending = g_flickerPending.find(exe);
    return pending != g_flickerPending.end() ? pending->second : g_flickerFixed.count(exe) != 0;
}

bool FlickerAvailable() { return g_gsync.nvidia || AmdSwitchesAvailable(); }

std::wstring FlickerExeAt(int index) {
    return index >= 0 && index < static_cast<int>(g_flickerList.size()) ? g_flickerList[static_cast<size_t>(index)].exe : std::wstring();
}

std::wstring FlickerStatusText() {
    if (!FlickerAvailable()) return L"Needs an NVIDIA graphics card and driver.";
    // 1.65: always say plainly which apps are set, so the list can be checked at a glance; news goes under it.
    std::wstring on;
    for (const auto& app : g_flickerList) if (g_flickerFixed.count(app.exe)) on += (on.empty() ? L"" : L", ") + app.name;
    if (OtherCard()) {
        std::wstring text = on.empty() ? L"No apps turn FreeSync off." : L"FreeSync turns off for: " + on + L".";
        if (!g_freeSyncOffOn.empty()) text += L"\nIt is off right now.";
        if (!g_flickerMessage.empty()) text += L"\n" + g_flickerMessage;
        return text;
    }
    std::wstring text = on.empty() ? L"No apps are set to fixed refresh." : L"Fixed refresh is on for: " + on + L".";
    if (!g_flickerPending.empty()) text += L"\nSaving to the NVIDIA driver…";
    else if (!g_flickerMessage.empty()) text += L"\n" + g_flickerMessage;
    return text;
}

bool FlickerIsCommon(const std::wstring& exe) {
    for (const auto& [file, name] : kCommonFlickerApps) if (exe == file) return true;
    return false;
}

// 1.69: any app can be removed from the list; the built-in ones come back with "Restore built-in apps".
bool FlickerRemovable() { return !g_flickerList.empty() || !g_settings.flickerHidden.empty(); }

void SyncFlickerControls() {
    auto& c = g_controls;
    if (!c.flickerStatus) return;
    const bool on = FlickerAvailable();
    for (HWND check : c.flickerApps) {
        if ((IsWindowEnabled(check) != FALSE) != on) EnableWindow(check, on);
        InvalidateRect(check, nullptr, FALSE);
    }
    if ((IsWindowEnabled(c.flickerAdd) != FALSE) != on) EnableWindow(c.flickerAdd, on);
    if (c.flickerRemove && (IsWindowEnabled(c.flickerRemove) != FALSE) != on) EnableWindow(c.flickerRemove, on);
    SetTextIfChanged(c.flickerStatus, FlickerStatusText());
}

// The check boxes follow g_flickerList; rebuilt when an app is added.
void RebuildFlickerChecks() {
    auto& c = g_controls;
    HWND page = c.pages[kGsyncTab];
    if (!page) return;
    g_flickerList = MakeFlickerList();
    for (HWND check : c.flickerApps) {
        TOOLINFOW info{sizeof(info)};
        info.hwnd = page; info.uId = reinterpret_cast<UINT_PTR>(check);
        if (g_tooltip) SendMessageW(g_tooltip, TTM_DELTOOLW, 0, reinterpret_cast<LPARAM>(&info));
        DestroyWindow(check);
    }
    c.flickerApps.clear();
    for (size_t i = 0; i < g_flickerList.size(); ++i) {
        HWND check = AddButton(page, kIdFlickerAppFirst + static_cast<int>(i), g_flickerList[i].name.c_str());
        if (g_uiFont) SendMessageW(check, WM_SETFONT, reinterpret_cast<WPARAM>(g_uiFont), FALSE);
        if (g_tooltip) AddTooltip(check, OtherCard() ? kFlickerTipAmd : kFlickerTip);
        c.flickerApps.push_back(check);
    }
    // Keep the tab order: the list, then Add an app.
    HWND after = c.flickerHint;
    for (HWND check : c.flickerApps) { SetWindowPos(check, after, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE); after = check; }
    SetWindowPos(c.flickerAdd, after, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
    if (c.flickerRemove) SetWindowPos(c.flickerRemove, c.flickerAdd, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
    SyncFlickerControls();
}

void ReadFlickerApps() {
    const auto apps = OtherCard() ? SplitList(ExpValue(kExpAmdFlicker)) : nv::FixedRefreshApps();
    g_flickerFixed = std::set<std::wstring>(apps.begin(), apps.end());
}

// The display FreeSync should be off on now.
std::wstring FreeSyncOffWanted() {
    if (!AmdSwitchesAvailable() || g_flickerFixed.empty()) return {};
    const HWND front = GetForegroundWindow();
    DWORD pid = 0;
    if (front) GetWindowThreadProcessId(front, &pid);
    if (!pid || !g_flickerFixed.count(core::LowerName(std::filesystem::path(ProcessPath(pid)).filename().wstring()))) return {};
    MONITORINFOEXW monitor{};
    monitor.cbSize = sizeof(monitor);
    return GetMonitorInfoW(MonitorFromWindow(front, MONITOR_DEFAULTTONEAREST), &monitor) ? monitor.szDevice : L"";
}

// When another window comes to the front, or the list changed: waits a moment (core::FreeSyncSwitchDelay).
void SyncFreeSync() {
    const auto wait = core::FreeSyncSwitchDelay(g_freeSyncOffOn, FreeSyncOffWanted());
    if (wait) SetTimer(g_settingsWindow, kFreeSyncTimer, wait, nullptr);
    else KillTimer(g_settingsWindow, kFreeSyncTimer);
}

void SwitchFreeSync() {
    KillTimer(g_settingsWindow, kFreeSyncTimer);
    const auto wanted = FreeSyncOffWanted();
    if (wanted == g_freeSyncOffOn) return;
    g_flickerMessage.clear();
    std::wstring error;
    if (!g_freeSyncOffOn.empty()) {
        if (!flatline::othergpu::RestoreFreeSync(error)) g_flickerMessage = error;   // Its note stays: tried again when Flatline closes and starts.
        g_freeSyncOffOn.clear();
    }
    bool changed = false;
    if (!wanted.empty()) {
        if (flatline::othergpu::FreeSyncOff(wanted, changed, error)) g_freeSyncOffOn = wanted;
        else g_flickerMessage = error;
    }
    SyncFlickerControls();
    if (g_activeTab == kGsyncTab) LayoutSettingsControls(g_settingsWindow);
}

void SetFlickerFix(const std::wstring& exe, bool on) {
    const auto lower = core::LowerName(exe);
    if (!on && !g_settings.motionFixedApps.empty()) {   // 1.80: no longer one motion clarity set (SyncMotionFixedRefresh).
        const auto left = core::RemoveFromList(g_settings.motionFixedApps, lower);
        if (left != g_settings.motionFixedApps) { g_settings.motionFixedApps = left; SaveSettings(); }
    }
    if (lower.empty() || FlickerChecked(lower) == on) return;
    if (OtherCard()) {
        if (!AmdSwitchesAvailable()) return;
        const auto list = ExpValue(kExpAmdFlicker);
        SetExpValue(kExpAmdFlicker, on ? list + (list.empty() ? L"" : L", ") + lower : core::RemoveFromList(list, lower));
        SaveSettings();
        g_flickerMessage.clear();
        ReadFlickerApps();
        SyncFreeSync();
        SyncFlickerControls();
        LayoutSettingsControls(g_settingsWindow);
        return;
    }
    g_flickerPending[lower] = on;   // The driver worker takes requests in order, so the last one wins.
    g_flickerMessage.clear();
    nv::RequestFixedRefresh(lower, on);
    SyncFlickerControls();
}

void ToggleFlickerApp(int index) {
    if (index < 0 || index >= static_cast<int>(g_flickerList.size()) || !FlickerAvailable()) return;
    const auto& exe = g_flickerList[static_cast<size_t>(index)].exe;
    if (FlickerChecked(exe)) NoteMotionFixedDeclined(exe);
    SetFlickerFix(exe, !FlickerChecked(exe));
}

// A driver answer for one app (or all of them).
void HandleFlickerResult(const nv::DrsResult& r) {
    const auto lower = core::LowerName(r.exe);
    ReadFlickerApps();
    if (r.kind == nv::DrsResult::Kind::FixedRefreshAll) g_flickerPending.clear();
    else if (const auto it = g_flickerPending.find(lower); it != g_flickerPending.end() && it->second == (r.requestedFps != 0)) g_flickerPending.erase(it);
    if (!r.ok) {
        g_flickerPending.erase(lower);
        g_flickerMessage = r.message.empty() ? L"The NVIDIA driver did not take the change." : r.message;
    } else if (r.kind == nv::DrsResult::Kind::FixedRefresh && g_flickerPending.empty()) {
        g_flickerMessage = (r.requestedFps ? L"Done. Restart " : L"G-SYNC is back on. Restart ") + FlickerAppName(lower) + L" to apply it.";
    }
    if (MakeFlickerList().size() != g_flickerList.size()) RebuildFlickerChecks();
    SyncFlickerControls();
    if (g_settingsWindow) LayoutSettingsControls(g_settingsWindow);
}

// "Add an app…": open windowed apps (browsers too), or any program on disk.
// 1.69: a pop-up menu from a button closes when the same button is clicked again. The click that
// closes the menu would otherwise land on the button and open it again; it is swallowed here.
bool g_swallowFlickerClick = false;
bool FlickerMenuClickSwallowed() {
    if (!g_swallowFlickerClick) return false;
    g_swallowFlickerClick = false;
    return true;
}
void NoteFlickerMenuClosed(HWND button) {
    POINT cursor{}; GetCursorPos(&cursor);
    RECT r{}; GetWindowRect(button, &r);
    g_swallowFlickerClick = PtInRect(&r, cursor) && (GetAsyncKeyState(VK_LBUTTON) & 0x8000);
}

void AddFlickerApp() {
    struct Open { std::wstring exe, title; };
    std::vector<Open> open;
    EnumWindows([](HWND window, LPARAM data) -> BOOL {
        auto& list = *reinterpret_cast<std::vector<Open>*>(data);
        if (!IsWindowVisible(window) || GetWindow(window, GW_OWNER) || (GetWindowLongPtrW(window, GWL_EXSTYLE) & WS_EX_TOOLWINDOW)) return TRUE;
        BOOL cloaked = FALSE;
        if (SUCCEEDED(DwmGetWindowAttribute(window, DWMWA_CLOAKED, &cloaked, sizeof(cloaked))) && cloaked) return TRUE;
        DWORD pid = 0;
        GetWindowThreadProcessId(window, &pid);
        if (!pid || pid == GetCurrentProcessId()) return TRUE;
        wchar_t title[256]{};
        if (GetWindowTextW(window, title, static_cast<int>(std::size(title))) <= 0) return TRUE;
        const auto path = ProcessPath(pid);
        if (path.empty()) return TRUE;
        const auto exe = core::LowerName(std::filesystem::path(path).filename().wstring());
        if (exe == L"explorer.exe" || exe == L"applicationframehost.exe") return TRUE;   // Windows' own shell and app frames.
        for (const auto& app : list) if (app.exe == exe) return TRUE;
        list.push_back({exe, title});
        return TRUE;
    }, reinterpret_cast<LPARAM>(&open));
    std::erase_if(open, [](const Open& app) { for (const auto& listed : g_flickerList) if (listed.exe == app.exe) return true; return false; });
    std::sort(open.begin(), open.end(), [](const Open& a, const Open& b) { return a.exe < b.exe; });
    HMENU menu = CreatePopupMenu();
    AppendMenuW(menu, MF_STRING | MF_GRAYED, 0, open.empty() ? L"No other apps are open" : L"Open apps:");
    for (size_t i = 0; i < open.size() && i < 40; ++i) {
        std::wstring title = open[i].title;
        if (title.size() > 40) title = title.substr(0, 39) + L"…";
        std::wstring text = open[i].exe + L"\t" + title;
        for (size_t at = text.find(L'&'); at != std::wstring::npos; at = text.find(L'&', at + 2)) text.insert(at, 1, L'&');   // No mnemonics.
        AppendMenuW(menu, MF_STRING, 100 + i, text.c_str());
    }
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING, 1, L"Browse for a program…");
    RECT r{}; GetWindowRect(g_controls.flickerAdd, &r);
    const int chosen = static_cast<int>(TrackPopupMenu(menu, TPM_RETURNCMD | TPM_LEFTALIGN | TPM_TOPALIGN | TPM_NONOTIFY, r.left, r.bottom, 0, g_settingsWindow, nullptr));
    DestroyMenu(menu);
    if (chosen == 0) NoteFlickerMenuClosed(g_controls.flickerAdd);
    std::wstring exe;
    if (chosen >= 100 && chosen - 100 < static_cast<int>(open.size())) {
        exe = open[static_cast<size_t>(chosen - 100)].exe;
    } else if (chosen == 1) {
        std::array<wchar_t, 32768> path{};
        OPENFILENAMEW dialog{sizeof(dialog)};
        dialog.hwndOwner = g_settingsWindow; dialog.lpstrFilter = L"Applications (*.exe)\0*.exe\0\0";
        dialog.lpstrFile = path.data(); dialog.nMaxFile = static_cast<DWORD>(path.size());
        dialog.lpstrTitle = L"Fix flicker in this app";
        dialog.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_DONTADDTORECENT;
        if (GetOpenFileNameW(&dialog)) exe = core::LowerName(std::filesystem::path(path.data()).filename().wstring());
    }
    if (exe.empty()) return;
    const bool common = FlickerIsCommon(exe);
    const auto items = SplitList(g_settings.flickerApps);
    if (common) {
        g_settings.flickerHidden = core::RemoveFromList(g_settings.flickerHidden, exe);   // Adding a built-in app again shows it again.
        SaveSettings();
    } else if (std::find(items.begin(), items.end(), exe) == items.end()) {
        g_settings.flickerApps += (g_settings.flickerApps.empty() ? L"" : L", ") + exe;
        SaveSettings();
    }
    RebuildFlickerChecks();
    if (g_settingsWindow) LayoutSettingsControls(g_settingsWindow);
    // Picking an app means "fix it": turn it on at once, unless it looks like a game.
    if (core::IsBuiltInBlocked(exe) || !g_gameRules.All().count(exe)) SetFlickerFix(exe, true);
    else g_flickerMessage = FlickerAppName(exe) + L" looks like a game: " + core::VrrTabLabel(g_otherGpu.vendor) + L", so it was added unchecked.";
    SyncFlickerControls();
}

// 1.65: "Remove an app…": takes an app off the list, and gives it G-SYNC back first if it was on.
// 1.69: the built-in apps can go too; they are hidden, and "Restore built-in apps" brings them back.
void RemoveFlickerApp(const std::wstring& exe) {
    const auto lower = core::LowerName(exe);
    if (lower.empty()) return;
    const auto name = FlickerAppName(lower);
    if (FlickerIsCommon(lower)) {
        const auto hidden = SplitList(g_settings.flickerHidden);
        if (std::find(hidden.begin(), hidden.end(), lower) == hidden.end()) g_settings.flickerHidden += (g_settings.flickerHidden.empty() ? L"" : L", ") + lower;
    } else {
        g_settings.flickerApps = core::RemoveFromList(g_settings.flickerApps, lower);
    }
    SaveSettings();
    if (FlickerChecked(lower)) { NoteMotionFixedDeclined(lower); SetFlickerFix(lower, false); }   // Leaves the list once the driver has undone it.
    g_flickerMessage = name + L" was removed from the list.";
    RebuildFlickerChecks();
    if (g_settingsWindow) LayoutSettingsControls(g_settingsWindow);
}

void RestoreFlickerBuiltIns() {
    g_settings.flickerHidden.clear();
    SaveSettings();
    g_flickerMessage = L"The built-in apps are back on the list.";
    RebuildFlickerChecks();
    if (g_settingsWindow) LayoutSettingsControls(g_settingsWindow);
}

void PickFlickerAppToRemove() {
    HMENU menu = CreatePopupMenu();
    AppendMenuW(menu, MF_STRING | MF_GRAYED, 0, g_flickerList.empty() ? L"The list is empty" : L"Remove from the list:");
    for (size_t i = 0; i < g_flickerList.size(); ++i) {
        std::wstring text = g_flickerList[i].name + L"\t" + g_flickerList[i].exe;
        for (size_t at = text.find(L'&'); at != std::wstring::npos; at = text.find(L'&', at + 2)) text.insert(at, 1, L'&');   // No mnemonics.
        AppendMenuW(menu, MF_STRING, 100 + i, text.c_str());
    }
    if (!g_settings.flickerHidden.empty()) {
        AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
        AppendMenuW(menu, MF_STRING, 1, L"Restore built-in apps");
    }
    RECT r{}; GetWindowRect(g_controls.flickerRemove, &r);
    const int chosen = static_cast<int>(TrackPopupMenu(menu, TPM_RETURNCMD | TPM_LEFTALIGN | TPM_TOPALIGN | TPM_NONOTIFY, r.left, r.bottom, 0, g_settingsWindow, nullptr));
    DestroyMenu(menu);
    if (chosen == 0) NoteFlickerMenuClosed(g_controls.flickerRemove);
    else if (chosen == 1) RestoreFlickerBuiltIns();
    else if (chosen >= 100 && chosen - 100 < static_cast<int>(g_flickerList.size())) RemoveFlickerApp(g_flickerList[static_cast<size_t>(chosen - 100)].exe);
}


HWND AddHotkeyField(HWND parent, int id, const std::wstring& value) {
    HWND field = AddControl(L"EDIT", value.c_str(), ES_AUTOHSCROLL | WS_TABSTOP, 0, 0, 10, 10, parent, id);
    SetWindowLongPtrW(field, GWL_EXSTYLE, GetWindowLongPtrW(field, GWL_EXSTYLE) | WS_EX_CLIENTEDGE);
    SetWindowPos(field, nullptr, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_FRAMECHANGED);
    SetWindowSubclass(field, HotkeySubclassProc, 1, 0);
    CenterEditText(field);
    SendMessageW(field, EM_SETCUEBANNER, TRUE, reinterpret_cast<LPARAM>(L"Press keys"));
    return field;
}

HWND AddCombo(HWND parent, int id) {
    HWND combo = AddControl(WC_COMBOBOXW, L"", CBS_DROPDOWNLIST | CBS_OWNERDRAWFIXED | CBS_HASSTRINGS | WS_TABSTOP | WS_VSCROLL, 0, 0, 10, 10, parent, id);
    SetWindowSubclass(combo, WheelToPageSubclassProc, 1, 0);
    return combo;
}

// Manual cap: click the number to type one. Enter or clicking elsewhere saves it, Esc cancels.
bool ManualModeActive() {
    return LimiterHasGame() && RuleFor(g_limiterExe).mode == core::LimiterMode::Manual;
}

// 1.38: the cap slider, or a number typed on it, switches the limiter to Manual at that
// value; Off and Recommended keep the last manual cap for when the user comes back.
void SwitchToManualCap(int fps) {
    if (!LimiterHasGame() || ManualModeActive()) return;
    auto rule = RuleFor(g_limiterExe);
    if (fps > 0) rule.manualFps = std::clamp(fps, 20, 500);
    g_gameRules.Set(g_limiterExe, rule);
    SetLimiterMode(core::LimiterMode::Manual);
}

void BeginCapEdit() {
    auto& c = g_controls;
    if (!ManualModeActive() && LimiterHasGame()) SwitchToManualCap(static_cast<int>(SendMessageW(c.capSlider, TBM_GETPOS, 0, 0)));
    if (!ManualModeActive() || IsWindowVisible(c.capEdit)) return;
    const int fps = g_capPreviewFps > 0 ? g_capPreviewFps : DesiredCapFps();
    SetWindowTextW(c.capEdit, fps > 0 ? std::to_wstring(fps).c_str() : L"");
    SendMessageW(c.capEdit, EM_SETMARGINS, EC_LEFTMARGIN | EC_RIGHTMARGIN, MAKELONG(Ui(4), Ui(4)));
    ShowWindow(c.capReadout, SW_HIDE);
    ShowWindow(c.capEdit, SW_SHOW);
    SetFocus(c.capEdit);
    SendMessageW(c.capEdit, EM_SETSEL, 0, -1);
}

void CommitCapEdit(bool save) {
    auto& c = g_controls;
    if (!c.capEdit || !IsWindowVisible(c.capEdit)) return;
    const std::wstring text = Trim(ControlText(c.capEdit));
    ShowWindow(c.capEdit, SW_HIDE);
    ShowWindow(c.capReadout, SW_SHOW);
    if (GetFocus() == c.capEdit) SetFocus(c.capSlider);
    if (save && !text.empty()) {
        int fps = 0;
        try { fps = std::stoi(text); } catch (...) { fps = 0; }
        if (fps > 0) {
            fps = std::clamp(fps, 20, 500);
            const int high = static_cast<int>(SendMessageW(c.capSlider, TBM_GETRANGEMAX, 0, 0));
            if (fps > high) SendMessageW(c.capSlider, TBM_SETRANGEMAX, TRUE, fps);
            CommitManualCap(fps);
        }
    }
    UpdateLimiterUi();
}

LRESULT CALLBACK CapEditSubclassProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam, UINT_PTR, DWORD_PTR) {
    switch (message) {
    case WM_GETDLGCODE: {
        const auto* msg = reinterpret_cast<const MSG*>(lParam);
        if (msg && msg->message == WM_KEYDOWN && (msg->wParam == VK_RETURN || msg->wParam == VK_ESCAPE)) return DLGC_WANTALLKEYS;
        break;
    }
    case WM_KEYDOWN:
        if (wParam == VK_RETURN) { CommitCapEdit(true); return 0; }
        if (wParam == VK_ESCAPE) { CommitCapEdit(false); return 0; }
        break;
    case WM_CHAR:
        if (wParam == VK_RETURN || wParam == VK_ESCAPE) return 0;   // No beep.
        break;
    case WM_KILLFOCUS:
        PostMessageW(g_settingsWindow, WM_APP + 6, 0, 0);   // Save after the focus change finishes.
        break;
    default:
        break;
    }
    return DefSubclassProc(window, message, wParam, lParam);
}

// A group's drag handle on the Overlay tab. Dragging lifts a faded copy of the
// group that follows the pointer, leaves a dashed gap where it will land, and
// slides the other groups out of the way; the overlay follows on drop. Esc or a
// right click cancels. With the handle focused, Alt+Up and Alt+Down move the group.
void RefreshOverlayPage() {
    LayoutScrollPage(kOverlayTab);
    RedrawWindow(g_controls.pages[kOverlayTab], nullptr, nullptr, RDW_INVALIDATE | RDW_ALLCHILDREN | RDW_ERASE);
}

void MoveOverlayGroup(core::OsdGroup group, int slot, bool live = true) {
    auto& order = g_settings.overlayOrder;
    const auto at = std::find(order.begin(), order.end(), group);
    const int from = static_cast<int>(at - order.begin());
    slot = std::clamp(slot, 0, static_cast<int>(order.size()) - 1);
    if (from == slot) return;
    std::array<int, core::kOsdGroupCount> before{};
    for (size_t g = 0; g < before.size(); ++g) before[g] = g_groupTop[g] + GroupAnimOffset(g);
    if (from < slot) std::rotate(at, at + 1, order.begin() + slot + 1);
    else std::rotate(order.begin() + slot, at, at + 1);
    g_groupAnimStart = 0;
    LayoutScrollPage(kOverlayTab);
    // The others slide from where they were to their new places.
    if (AnimationsOn()) {
        for (size_t g = 0; g < before.size(); ++g) g_groupAnimFrom[g] = before[g] - g_groupTop[g];
        g_groupAnimStart = GetTickCount64();
        SetTimer(g_controls.pages[kOverlayTab], kGroupAnimTimer, 15, nullptr);
    }
    RefreshOverlayPage();
    if (live) { RenderOverlay(); ScheduleSave(); }
}

// The overlay page's animation tick (from PageSubclassProc).
void GroupAnimTick() {
    if (g_groupAnimStart && GetTickCount64() - g_groupAnimStart >= kGroupAnimMs) {
        g_groupAnimStart = 0;
        KillTimer(g_controls.pages[kOverlayTab], kGroupAnimTimer);
    }
    RefreshOverlayPage();
}

// Dashed outline of the gap the dragged group will land in (page erase).
void PaintGroupDragGap(HDC dc) {
    if (!g_groupDrag.active) return;
    const size_t g = static_cast<size_t>(g_groupDrag.group);
    RECT page{}; GetClientRect(g_controls.pages[kOverlayTab], &page);
    const int top = g_groupTop[g] + GroupAnimOffset(g) - g_scroll[kOverlayTab] + Ui(4);
    const RECT gap{0, top, page.right, top + g_groupDrag.groupH - Ui(4)};
    const COLORREF a = AccentColor(), b = PageBg();
    const COLORREF color = RGB((GetRValue(a) * 4 + GetRValue(b) * 6) / 10, (GetGValue(a) * 4 + GetGValue(b) * 6) / 10, (GetBValue(a) * 4 + GetBValue(b) * 6) / 10);
    const int t = std::max(1, Ui(1)), dash = Ui(4), space = Ui(3);
    for (int x = gap.left; x < gap.right; x += dash + space) {
        RECT top1{x, gap.top, std::min(x + dash, static_cast<int>(gap.right)), gap.top + t};
        RECT bottom1{x, gap.bottom - t, std::min(x + dash, static_cast<int>(gap.right)), gap.bottom};
        Fill(dc, top1, color); Fill(dc, bottom1, color);
    }
    for (int y = gap.top; y < gap.bottom; y += dash + space) {
        RECT left1{gap.left, y, gap.left + t, std::min(y + dash, static_cast<int>(gap.bottom))};
        RECT right1{gap.right - t, y, gap.right, std::min(y + dash, static_cast<int>(gap.bottom))};
        Fill(dc, left1, color); Fill(dc, right1, color);
    }
}

// A faded copy of the group with a soft shadow, as a layered window.
HWND CreateGroupGhost(const RECT& screen) {
    const int w = screen.right - screen.left, h = screen.bottom - screen.top;
    const int m = Ui(12), offset = Ui(4);
    const int bw = w + m * 2, bh = h + m * 2;
    HDC screenDc = GetDC(nullptr);
    HDC grab = CreateCompatibleDC(screenDc);
    HBITMAP grabBitmap = CreateCompatibleBitmap(screenDc, w, h);
    HGDIOBJ oldGrab = SelectObject(grab, grabBitmap);
    BitBlt(grab, 0, 0, w, h, screenDc, screen.left, screen.top, SRCCOPY);
    BITMAPINFO info{};
    info.bmiHeader = {sizeof(BITMAPINFOHEADER), bw, -bh, 1, 32, BI_RGB};
    void* bits = nullptr;
    HDC out = CreateCompatibleDC(screenDc);
    HBITMAP outBitmap = CreateDIBSection(screenDc, &info, DIB_RGB_COLORS, &bits, nullptr, 0);
    HGDIOBJ oldOut = SelectObject(out, outBitmap);
    std::vector<uint32_t> content(static_cast<size_t>(w) * h);
    BITMAPINFO grabInfo{};
    grabInfo.bmiHeader = {sizeof(BITMAPINFOHEADER), w, -h, 1, 32, BI_RGB};
    SelectObject(grab, oldGrab);
    GetDIBits(grab, grabBitmap, 0, h, content.data(), &grabInfo, DIB_RGB_COLORS);
    auto* px = static_cast<uint32_t*>(bits);
    const double sigma = Ui(8) / 2.0;
    for (int y = 0; y < bh; ++y)
        for (int x = 0; x < bw; ++x) {
            const int cx = x - m, cy = y - m;
            uint32_t value = 0;
            if (cx >= 0 && cy >= 0 && cx < w && cy < h) {
                // Content at 85%, premultiplied.
                const uint32_t c = content[static_cast<size_t>(cy) * w + cx];
                const uint32_t a = 217;
                value = (a << 24) | ((((c >> 16) & 255) * a / 255) << 16) | ((((c >> 8) & 255) * a / 255) << 8) | ((c & 255) * a / 255);
            } else {
                // Shadow: 30% black, offset down, fading over the margin.
                const int sy = cy - offset;
                const double dx = cx < 0 ? -cx : cx >= w ? cx - w + 1 : 0;
                const double dy = sy < 0 ? -sy : sy >= h ? sy - h + 1 : 0;
                const double d = std::sqrt(dx * dx + dy * dy);
                const uint32_t a = static_cast<uint32_t>(77.0 * std::exp(-(d * d) / (2.0 * sigma * sigma)));
                value = a << 24;
            }
            px[static_cast<size_t>(y) * bw + x] = value;
        }
    HWND ghost = CreateWindowExW(WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_TOPMOST,
        L"Flatline.Page", L"", WS_POPUP, screen.left - m, screen.top - m, bw, bh, nullptr, nullptr, g_instance, nullptr);
    if (ghost) {
        POINT origin{0, 0}, at{screen.left - m, screen.top - m};
        SIZE size{bw, bh};
        BLENDFUNCTION blend{AC_SRC_OVER, 0, 255, AC_SRC_ALPHA};
        UpdateLayeredWindow(ghost, screenDc, &at, &size, out, &origin, 0, &blend, ULW_ALPHA);
        ShowWindow(ghost, SW_SHOWNOACTIVATE);
    }
    SelectObject(out, oldOut);
    DeleteObject(outBitmap); DeleteDC(out);
    DeleteObject(grabBitmap); DeleteDC(grab);
    ReleaseDC(nullptr, screenDc);
    g_groupDrag.shadow = m;
    return ghost;
}

void BeginGroupDrag() {
    auto& d = g_groupDrag;
    const size_t g = static_cast<size_t>(d.group);
    HWND page = g_controls.pages[kOverlayTab];
    RECT page_{}; GetClientRect(page, &page_);
    RECT r{0, g_groupTop[g] - g_scroll[kOverlayTab] + Ui(4), page_.right, g_groupBottom[g] - g_scroll[kOverlayTab]};
    d.groupH = g_groupBottom[g] - g_groupTop[g];
    MapWindowPoints(page, nullptr, reinterpret_cast<POINT*>(&r), 2);
    d.grabY = d.press.y - r.top;
    d.ghostOrigin = {r.left, r.top};
    d.ghost = CreateGroupGhost(r);
    d.active = true;
    RefreshOverlayPage();   // The group's controls leave; its gap is drawn instead.
}

void EndGroupDrag(bool cancel) {
    auto& d = g_groupDrag;
    const bool was = d.active;
    d.pressed = false;
    d.active = false;
    if (d.ghost) { DestroyWindow(d.ghost); d.ghost = nullptr; }
    if (!was) return;
    if (cancel) { g_settings.overlayOrder = d.original; g_groupAnimStart = 0; }
    RefreshOverlayPage();
    if (!cancel || g_settings.overlayOrder != d.original) { RenderOverlay(); ScheduleSave(); }
}

void DragGroupTo(POINT screen) {
    auto& d = g_groupDrag;
    if (d.ghost) SetWindowPos(d.ghost, nullptr, d.ghostOrigin.x - d.shadow, screen.y - d.grabY - d.shadow, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
    // The ghost's middle, in content coordinates, against the neighbors' middles.
    POINT p{0, screen.y - d.grabY};
    ScreenToClient(g_controls.pages[kOverlayTab], &p);
    const int center = p.y + g_scroll[kOverlayTab] + d.groupH / 2;
    const auto& order = g_settings.overlayOrder;
    const int from = static_cast<int>(std::find(order.begin(), order.end(), d.group) - order.begin());
    int slot = from;
    auto mid = [&](int s) { const size_t g = static_cast<size_t>(order[static_cast<size_t>(s)]); return (g_groupTop[g] + g_groupBottom[g]) / 2; };
    if (slot > 0 && center < mid(slot - 1)) --slot;
    else if (slot + 1 < static_cast<int>(order.size()) && center > mid(slot + 1)) ++slot;
    if (slot != from) MoveOverlayGroup(d.group, slot, false);
}

void ShowGroupMenu(HWND grip, core::OsdGroup group, POINT at) {
    const auto& order = g_settings.overlayOrder;
    const int slot = static_cast<int>(std::find(order.begin(), order.end(), group) - order.begin());
    HMENU menu = CreatePopupMenu();
    AppendMenuW(menu, MF_STRING | (slot == 0 ? MF_GRAYED : 0), 1, L"Move up\tAlt+Up");
    AppendMenuW(menu, MF_STRING | (slot + 1 == static_cast<int>(order.size()) ? MF_GRAYED : 0), 2, L"Move down\tAlt+Down");
    if (at.x == -1 && at.y == -1) { RECT r{}; GetWindowRect(grip, &r); at = {r.left, r.bottom}; }
    const int pressed = static_cast<int>(TrackPopupMenu(menu, TPM_RETURNCMD | TPM_NONOTIFY | TPM_RIGHTBUTTON, at.x, at.y, 0, g_settingsWindow, nullptr));
    DestroyMenu(menu);
    if (pressed == 1) MoveOverlayGroup(group, slot - 1);
    else if (pressed == 2) MoveOverlayGroup(group, slot + 1);
}

LRESULT CALLBACK GroupGripSubclassProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam, UINT_PTR, DWORD_PTR data) {
    const auto group = static_cast<core::OsdGroup>(data);
    auto& d = g_groupDrag;
    switch (message) {
    case WM_SETCURSOR: SetCursor(LoadCursorW(nullptr, IDC_SIZEALL)); return TRUE;
    case WM_GETDLGCODE: return DLGC_WANTARROWS | (d.pressed ? DLGC_WANTALLKEYS : 0);
    case WM_LBUTTONDOWN:
        SetFocus(window);
        SetCapture(window);
        d = GroupDrag{};
        d.pressed = true;
        d.group = group;
        d.original = g_settings.overlayOrder;
        GetCursorPos(&d.press);
        return 0;
    case WM_MOUSEMOVE: {
        if (g_hoverButton != window) {
            if (g_hoverButton) InvalidateRect(g_hoverButton, nullptr, TRUE);
            g_hoverButton = window;
            TRACKMOUSEEVENT track{sizeof(track), TME_LEAVE, window, 0};
            TrackMouseEvent(&track);
            InvalidateRect(window, nullptr, TRUE);
        }
        if (GetCapture() != window || !d.pressed) return 0;
        POINT now{}; GetCursorPos(&now);
        if (!d.active && std::abs(now.y - d.press.y) < GetSystemMetrics(SM_CYDRAG) && std::abs(now.x - d.press.x) < GetSystemMetrics(SM_CXDRAG)) return 0;
        if (!d.active) BeginGroupDrag();
        DragGroupTo(now);
        return 0;
    }
    case WM_MOUSELEAVE:
        if (g_hoverButton == window) g_hoverButton = nullptr;
        InvalidateRect(window, nullptr, TRUE);
        return 0;
    case WM_LBUTTONUP:
        if (GetCapture() == window) ReleaseCapture();   // WM_CAPTURECHANGED ends the drag.
        EndGroupDrag(false);
        return 0;
    case WM_RBUTTONDOWN:
        if (d.pressed) { EndGroupDrag(true); if (GetCapture() == window) ReleaseCapture(); return 0; }
        break;
    case WM_CAPTURECHANGED:
        if (d.pressed) EndGroupDrag(d.active && GetCapture() != nullptr);
        return 0;
    case WM_KEYDOWN:
    case WM_SYSKEYDOWN:
        if (wParam == VK_ESCAPE && d.pressed) { EndGroupDrag(true); if (GetCapture() == window) ReleaseCapture(); return 0; }
        if ((wParam == VK_UP || wParam == VK_DOWN) && (GetKeyState(VK_MENU) & 0x8000) && !d.pressed) {
            const auto& order = g_settings.overlayOrder;
            const int slot = static_cast<int>(std::find(order.begin(), order.end(), group) - order.begin());
            MoveOverlayGroup(group, slot + (wParam == VK_UP ? -1 : 1));
            SetFocus(window);
            return 0;
        }
        break;
    case WM_CONTEXTMENU:
        if (!d.pressed) ShowGroupMenu(window, group, {GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)});
        return 0;
    case WM_SETFOCUS:
    case WM_KILLFOCUS:
        InvalidateRect(window, nullptr, TRUE);
        break;
    case WM_ERASEBKGND: return 1;
    case WM_PAINT: {
        PAINTSTRUCT ps{};
        HDC dc = BeginPaint(window, &ps);
        RECT r{}; GetClientRect(window, &r);
        Fill(dc, r, PageBg());
        const bool hot = GetCapture() == window || window == g_hoverButton;
        if (hot) {
            // A subtle fill behind the dots while it can be grabbed.
            const COLORREF a = TextColor(), b = PageBg();
            const COLORREF fill = RGB((GetRValue(a) + GetRValue(b) * 9) / 10, (GetGValue(a) + GetGValue(b) * 9) / 10, (GetBValue(a) + GetBValue(b) * 9) / 10);
            HBRUSH brush = CreateSolidBrush(fill);
            HGDIOBJ oldBrush = SelectObject(dc, brush), oldPen = SelectObject(dc, GetStockObject(NULL_PEN));
            RoundRect(dc, r.left, r.top, r.right + 1, r.bottom + 1, Ui(6), Ui(6));
            SelectObject(dc, oldBrush); SelectObject(dc, oldPen);
            DeleteObject(brush);
        }
        // Six dots in two columns: the usual drag handle.
        const int dot = std::max(2, Ui(3)), gap = Ui(3);
        const int cx = (r.right - dot * 2 - gap) / 2, cy = (r.bottom - dot * 3 - gap * 2) / 2;
        for (int row = 0; row < 3; ++row)
            for (int col = 0; col < 2; ++col) {
                RECT dotRect{cx + col * (dot + gap), cy + row * (dot + gap), cx + col * (dot + gap) + dot, cy + row * (dot + gap) + dot};
                Fill(dc, dotRect, hot ? TextColor() : MutedColor());
            }
        if (GetFocus() == window && FocusVisible(window)) {
            RECT focus = r;
            InflateRect(&focus, -1, -1);
            DrawFocusRect(dc, &focus);
        }
        EndPaint(window, &ps);
        return 0;
    }
    }
    return DefSubclassProc(window, message, wParam, lParam);
}

// Clickable labels (the app picker, the anti-cheat status): a hand cursor.
LRESULT CALLBACK HandCursorSubclassProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam, UINT_PTR, DWORD_PTR) {
    if (message == WM_SETCURSOR && ControlEnabled(window)) { SetCursor(LoadCursorW(nullptr, IDC_HAND)); return TRUE; }
    return DefSubclassProc(window, message, wParam, lParam);
}

// A link: clicked, or reached with Tab and opened with Enter or Space.
LRESULT CALLBACK LinkSubclassProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam, UINT_PTR id, DWORD_PTR data) {
    if (message == WM_GETDLGCODE && wParam == VK_RETURN) return DLGC_WANTALLKEYS;
    if (message == WM_KEYDOWN && (wParam == VK_RETURN || wParam == VK_SPACE)) {
        PostMessageW(GetParent(window), WM_COMMAND, MAKEWPARAM(GetDlgCtrlID(window), STN_CLICKED), reinterpret_cast<LPARAM>(window));
        return 0;
    }
    if (message == WM_SETFOCUS || message == WM_KILLFOCUS || message == WM_UPDATEUISTATE) InvalidateRect(window, nullptr, TRUE);
    const LRESULT result = HandCursorSubclassProc(window, message, wParam, lParam, id, data);
    if (message == WM_PAINT && FocusVisible(window)) {
        RECT r{};
        GetClientRect(window, &r);
        HDC dc = GetDC(window);
        FocusRing(dc, r, CLR_INVALID, 0);
        ReleaseDC(window, dc);
    }
    return result;
}

// The number shows a text cursor and an accent color while it can be edited.
// In Manual it also gets a dotted accent underline, the usual sign of an editable value.
LRESULT CALLBACK CapReadoutSubclassProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam, UINT_PTR, DWORD_PTR) {
    if (message == WM_SETCURSOR && ManualModeActive()) { SetCursor(LoadCursorW(nullptr, IDC_IBEAM)); return TRUE; }
    if (message == WM_ERASEBKGND) return 1;
    if (message == WM_PAINT) {
        PAINTSTRUCT ps{};
        HDC target = BeginPaint(window, &ps);
        PaintBuffered(window, target, [&](HDC dc, const RECT& client) {
            const bool manual = ManualModeActive();
            const std::wstring text = ControlText(window);
            HGDIOBJ old = SelectObject(dc, g_uiFont);
            SetTextColor(dc, manual ? AccentColor() : TextColor());
            RECT r = client;
            DrawTextW(dc, text.c_str(), -1, &r, DT_RIGHT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
            if (manual && !text.empty()) {
                SIZE size{}; GetTextExtentPoint32W(dc, text.c_str(), static_cast<int>(text.size()), &size);
                TEXTMETRICW metrics{}; GetTextMetricsW(dc, &metrics);
                const int y = (client.top + client.bottom + metrics.tmHeight) / 2;
                const int dot = std::max(1, Ui(1));
                HBRUSH brush = CreateSolidBrush(AccentColor());
                for (int x = client.right - size.cx; x < client.right; x += dot * 3) {
                    RECT d{x, y, std::min(static_cast<int>(client.right), x + dot * 2), y + dot};
                    FillRect(dc, &d, brush);
                }
                DeleteObject(brush);
            }
            SelectObject(dc, old);
        });
        EndPaint(window, &ps);
        return 0;
    }
    return DefSubclassProc(window, message, wParam, lParam);
}

void SetSliderReadouts() {
    auto& c = g_controls;
    HMONITOR monitor = g_snapshot.valid && g_snapshot.monitor ? g_snapshot.monitor : MonitorFromWindow(g_settingsWindow, MONITOR_DEFAULTTOPRIMARY);
    SetTextIfChanged(c.marginReadout, std::to_wstring(MulDiv(g_settings.overlayMargin, static_cast<int>(MonitorDpi(monitor)), 96)) + L" px");
    SetTextIfChanged(c.textReadout, std::to_wstring(g_settings.overlayPt) + L" pt");
    SetTextIfChanged(c.bgReadout, std::to_wstring(g_settings.overlayOpacityPct) + L"%");
    SetTextIfChanged(c.vrrReadout, std::to_wstring(g_settings.vrrMinHz) + L" Hz");
    SetTextIfChanged(c.textSizeReadout, std::to_wstring(kTextSizes[static_cast<size_t>(TextSizeStop(g_settings.textSize))]) + L"%");
    for (size_t g = 0; g < c.groupScaleReadouts.size(); ++g) SetTextIfChanged(c.groupScaleReadouts[g], std::to_wstring(g_settings.groupScale[g]) + L"%");
}

void InvalidateAll(std::initializer_list<HWND> controls) {
    for (HWND control : controls) if (control) InvalidateRect(control, nullptr, FALSE);
}

template <size_t N>
void InvalidateAll(const std::array<HWND, N>& controls) {
    for (HWND control : controls) if (control) InvalidateRect(control, nullptr, FALSE);
}

// The Overlay tab's appearance controls show the current preset's values.
// Colors list for the style in use: Tiles' themes, or Classic's with Original (the
// 1.14 grays) first. Refilled only when the style changes.
void FillColorList() {
    HWND combo = g_controls.tileTheme;
    if (!combo) return;
    const bool tiles = g_settings.overlayDesign == static_cast<int>(core::OsdDesign::Tiles);
    const int count = tiles ? core::kOsdThemeCount : core::kOsdThemeCount + 1;
    static int filledFor = -1;
    if (filledFor != g_settings.overlayDesign || SendMessageW(combo, CB_GETCOUNT, 0, 0) != count) {
        filledFor = g_settings.overlayDesign;
        SendMessageW(combo, CB_RESETCONTENT, 0, 0);
        if (!tiles) SendMessageW(combo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"Original"));
        for (int i = 0; i < core::kOsdThemeCount; ++i) SendMessageW(combo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(core::OsdThemeName(static_cast<core::OsdTheme>(i))));
    }
    const int selected = tiles ? std::clamp(g_settings.overlayTheme, 0, core::kOsdThemeCount - 1) : std::clamp(g_settings.classicTheme, 0, core::kOsdThemeCount);
    if (SendMessageW(combo, CB_GETCURSEL, 0, 0) != selected) SendMessageW(combo, CB_SETCURSEL, static_cast<WPARAM>(selected), 0);
    InvalidateRect(combo, nullptr, FALSE);
}

void SyncOverlayStyleControls() {
    auto& c = g_controls;
    if (!c.styleHeader) return;
    const int slot = core::OsdStyleSlot(g_settings.overlayItems);
    const std::wstring name = slot < core::kOsdPresetCount ? core::OsdPresetName(static_cast<core::OsdPreset>(slot)) : L"Custom";
    SetTextIfChanged(c.styleHeader, L"Appearance: " + name);
    SendMessageW(c.textSlider, TBM_SETPOS, TRUE, g_settings.overlayPt);
    SendMessageW(c.bgSlider, TBM_SETPOS, TRUE, g_settings.overlayOpacityPct);
    SetSliderReadouts();
    // FPS only and Standard are short lists: one column only. Two columns always show FPS large.
    // Tiles have their own grid: layout, FPS size and compact rows are Classic's.
    const bool tiles = g_settings.overlayDesign == static_cast<int>(core::OsdDesign::Tiles);
    const bool layoutFree = slot >= 2 && !tiles;
    for (HWND b : c.layouts) if (IsWindowEnabled(b) != (layoutFree ? TRUE : FALSE)) EnableWindow(b, layoutFree);
    const bool sizeFree = g_settings.overlayLayout == 0 && !tiles;
    for (HWND b : c.fpsSizes) if (IsWindowEnabled(b) != (sizeFree ? TRUE : FALSE)) EnableWindow(b, sizeFree);
    FillColorList();
    if (c.cardsOnly && IsWindowEnabled(c.cardsOnly) != (tiles ? FALSE : TRUE)) { EnableWindow(c.cardsOnly, !tiles); InvalidateRect(c.cardsOnly, nullptr, FALSE); }
    const bool compactFree = slot != 0 && !tiles;
    if (IsWindowEnabled(c.compactRows) != (compactFree ? TRUE : FALSE)) EnableWindow(c.compactRows, compactFree);
    InvalidateAll(c.layouts); InvalidateAll(c.fpsSizes);
    InvalidateAll({c.textSlider, c.bgSlider, c.compactRows});
}

// After the items change: keep the old preset's appearance and load the new one's.
// Moving to Custom starts it from the appearance in use.
void SwitchOverlayStyle(core::OsdMask oldItems) {
    const int from = core::OsdStyleSlot(oldItems), to = core::OsdStyleSlot(g_settings.overlayItems);
    if (from == to) return;
    auto& styles = g_settings.overlayStyles;
    styles[static_cast<size_t>(from)] = {g_settings.overlayPt, g_settings.overlayOpacityPct, g_settings.overlayLayout};
    if (to == 3) styles[3] = styles[static_cast<size_t>(from)];
    auto st = styles[static_cast<size_t>(to)];
    if (to < 2) st.layout = 0;
    g_settings.overlayPt = st.pt; g_settings.overlayOpacityPct = st.opacityPct; g_settings.overlayLayout = st.layout;
    SyncOverlayStyleControls();
}

void SelectRenderScale() {
    HWND combo = g_controls.renderScale;
    int index = -1;
    for (size_t i = 0; i < kRenderScaleValues.size(); ++i) if (kRenderScaleValues[i] == g_settings.knownRenderScalePercent) index = static_cast<int>(i);
    if (index < 0) {
        // A value typed in an older version: keep it as an extra choice.
        const std::wstring text = std::to_wstring(g_settings.knownRenderScalePercent) + L"%";
        index = static_cast<int>(SendMessageW(combo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(text.c_str())));
    }
    SendMessageW(combo, CB_SETCURSEL, static_cast<WPARAM>(index), 0);
}

void CreateSettingsControls(HWND window) {
    g_settingsWindow = window;
    // Clip children (1.35): erasing the window or a page leaves its controls alone, so a
    // resize or layout change repaints each control once, with no flash of background.
    SetWindowLongPtrW(window, GWL_STYLE, GetWindowLongPtrW(window, GWL_STYLE) | WS_CLIPCHILDREN);
    g_windowDpi = g_forcedUiDpi ? g_forcedUiDpi : GetDpiForWindow(window); if (!g_windowDpi) g_windowDpi = 96;
    g_uiDpi = static_cast<UINT>(MulDiv(static_cast<int>(g_windowDpi), g_uiZoom, 100));
    auto& c = g_controls;
    for (int i = 0; i < kTabCount; ++i) {
        c.tabs[static_cast<size_t>(i)] = AddButton(window, kIdTabFirst + i, TabLabel(i));
    }
    for (int i = 0; i < kTabCount; ++i) {
        // Pages are plain windows of their own class: a STATIC with WS_VSCROLL ignored
        // clicks on its scroll bar (arrows and thumb), so only the wheel scrolled.
        HWND page = AddControl(L"Flatline.Page", L"", (i == kOverviewTab ? 0 : WS_VSCROLL), 0, 0, 10, 10, window, kIdPageFirst + i);
        SetWindowLongPtrW(page, GWL_EXSTYLE, GetWindowLongPtrW(page, GWL_EXSTYLE) | WS_EX_CONTROLPARENT);
        SetWindowLongPtrW(page, GWL_STYLE, GetWindowLongPtrW(page, GWL_STYLE) | WS_CLIPCHILDREN);
        SetWindowSubclass(page, PageSubclassProc, 1, static_cast<DWORD_PTR>(i));
        c.pages[static_cast<size_t>(i)] = page;
    }

    const auto link = [](HWND page, int id, const wchar_t* text, DWORD align = SS_LEFT) {
        HWND control = AddLabel(page, id, text, align | SS_CENTERIMAGE | SS_NOTIFY | WS_TABSTOP);
        SetWindowSubclass(control, LinkSubclassProc, 1, 0);
        g_links.push_back(control);
        return control;
    };
    for (const auto [section, tab] : {std::pair{core::Guide::Limiter, kSettingsTab}, {core::Guide::Gsync, kGsyncTab}, {core::Guide::Motion, kMotionTab},
                                      {core::Guide::Hdr, kHdrTab}, {core::Guide::Experimental, kSettingsTab}})
        c.guides[static_cast<size_t>(section)] = link(c.pages[static_cast<size_t>(tab)], kIdGuideFirst + static_cast<int>(section), L"Guide");

    // Overview.
    {
        HWND p = c.pages[kOverviewTab];
        c.gameName = AddLabel(p, kIdGameName, L"No game yet", SS_LEFT | SS_CENTERIMAGE | SS_ENDELLIPSIS | SS_NOTIFY);
        SetWindowSubclass(c.gameName, HandCursorSubclassProc, 1, 0);
        c.notGame = link(p, kIdNotGame, L"Not a game", SS_RIGHT);
        c.liveBadge = AddControl(L"STATIC", L"", SS_LEFT, 0, 0, 10, 10, p, kIdLiveBadge);
        SetWindowSubclass(c.liveBadge, CustomPaintSubclassProc, 1, 0);
        c.pause = AddButton(p, kIdPause, L"Pause");
        c.tiles = AddControl(L"STATIC", L"", SS_LEFT, 0, 0, 10, 10, p, kIdTiles);
        SetWindowSubclass(c.tiles, CustomPaintSubclassProc, 1, 0);
        c.sparkline = AddControl(L"STATIC", L"", SS_LEFT, 0, 0, 10, 10, p, kIdSparkline);
        SetWindowSubclass(c.sparkline, CustomPaintSubclassProc, 1, 0);
        c.limiterLabel = AddLabel(p, kIdLimiterLabel, L"Limiter");
        const std::array<const wchar_t*, 3> modes{L"Off", L"Recommended", L"Manual"};
        for (int i = 0; i < 3; ++i) c.modes[static_cast<size_t>(i)] = AddButton(p, kIdModeFirst + i, modes[static_cast<size_t>(i)]);
        c.engineLabel = AddLabel(p, kIdEngineLabel, L"Method");
        const std::array<const wchar_t*, 3> engines{L"Flatline", L"Driver", L"Game"};
        for (int i = 0; i < 3; ++i) c.engines[static_cast<size_t>(i)] = AddButton(p, kIdEngineFirst + i, engines[static_cast<size_t>(i)]);
        c.pacingLabel = AddLabel(p, kIdPacingLabel, L"Pacing");
        c.pacings[0] = AddButton(p, kIdPacingFirst, L"Smooth");
        c.pacings[1] = AddButton(p, kIdPacingFirst + 1, L"Low latency");
        c.pacings[2] = AddButton(p, kIdPacingFirst + 2, L"NVIDIA");
        ShowWindow(c.pacings[2], SW_HIDE);   // UpdateLimiterUi shows it once an NVIDIA driver answers.
        if (kExperimentalBuild) {
            c.loadCap = AddButton(p, kIdLoadCap, kLoadCapText);
            c.loadCapLow = AddCombo(p, kIdLoadCapLow);
            SyncLoadCapLow(core::kLoadCapDefaultLowFps);
        }
        c.capLabel = AddLabel(p, kIdCapLabel, L"Cap");
        c.capSlider = AddSlider(p, kIdCapSlider, 30, 240, 138, 1);
        SendMessageW(c.capSlider, TBM_SETLINESIZE, 0, 1);
        SendMessageW(c.capSlider, TBM_SETPAGESIZE, 0, 10);
        c.capReadout = AddLabel(p, kIdCapReadout, L"—", SS_RIGHT | SS_CENTERIMAGE | SS_NOTIFY);
        SetWindowSubclass(c.capReadout, CapReadoutSubclassProc, 1, 0);
        c.capEdit = AddControl(L"EDIT", L"", ES_NUMBER | ES_RIGHT | ES_AUTOHSCROLL | WS_TABSTOP, 0, 0, 10, 10, p, kIdCapEdit);
        SetWindowLongPtrW(c.capEdit, GWL_EXSTYLE, GetWindowLongPtrW(c.capEdit, GWL_EXSTYLE) | WS_EX_CLIENTEDGE);
        SetWindowPos(c.capEdit, nullptr, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_FRAMECHANGED);
        SendMessageW(c.capEdit, EM_SETLIMITTEXT, 3, 0);
        SetWindowSubclass(c.capEdit, CapEditSubclassProc, 1, 0);
        CenterEditText(c.capEdit);
        ShowWindow(c.capEdit, SW_HIDE);
        c.updateLine = AddLabel(p, kIdUpdateLine, FLATLINE_TITLE_W, SS_LEFT | SS_CENTERIMAGE | SS_ENDELLIPSIS);
        g_mutedText.push_back(c.updateLine);
        c.updateLink = link(p, kIdUpdateLink, L"Check for updates", SS_RIGHT);
        c.limiterStatus = AddLabel(p, kIdLimiterStatus, L"", SS_LEFT | SS_CENTERIMAGE | SS_ENDELLIPSIS | SS_NOTIFY);
        c.showOverlay = AddButton(p, kIdShowOverlay, L"Show overlay");
        c.checkOverlays = AddButton(p, kIdCheckOverlays, L"Check other apps");
        c.exportReport = AddButton(p, kIdExport, L"Export report");
    }
    // Overlay.
    {
        HWND p = c.pages[kOverlayTab];
        c.cornerLabel = AddLabel(p, kIdCornerLabel, L"Corner");
        for (int i = 0; i < 4; ++i) c.corners[static_cast<size_t>(i)] = AddButton(p, kIdCornerFirst + i, L"");
        c.marginLabel = AddLabel(p, kIdMarginLabel, L"Margin");
        c.marginSlider = AddSlider(p, kIdMarginSlider, 0, 64, g_settings.overlayMargin, 2);
        c.marginReadout = AddLabel(p, kIdMarginReadout, L"", SS_RIGHT | SS_CENTERIMAGE);
        c.spanLabel = AddLabel(p, kIdSpanLabel, L"Graph span");
        {
            const std::array<const wchar_t*, 3> spans{L"5 s", L"10 s", L"20 s"};
            for (int i = 0; i < 3; ++i) c.spans[static_cast<size_t>(i)] = AddButton(p, kIdSpanFirst + i, spans[static_cast<size_t>(i)]);
        }
        c.designLabel = AddLabel(p, kIdDesignLabel, L"Style");
        c.designs[0] = AddButton(p, kIdDesignFirst, L"Classic");
        c.designs[1] = AddButton(p, kIdDesignFirst + 1, L"Tiles");
        c.tileThemeLabel = AddLabel(p, kIdTileThemeLabel, L"Colors");
        c.tileTheme = AddCombo(p, kIdTileTheme);   // Filled for the style in use (FillColorList).
        c.cardsOnly = AddButton(p, kIdCardsOnly, L"Cards only, no panel (Classic only)");
        c.hwTitleLabel = AddLabel(p, kIdHwTitleLabel, L"Titles");
        c.hwTitle = AddCombo(p, kIdHwTitle);
        for (int i = 0; i < core::kOsdHwTitleCount; ++i) SendMessageW(c.hwTitle, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(core::OsdHwTitleName(static_cast<core::OsdHwTitle>(i))));
        SendMessageW(c.hwTitle, CB_SETCURSEL, static_cast<WPARAM>(g_settings.hwTitle), 0);
        c.brandColors = AddButton(p, kIdBrandColors, L"Vendor colors in GPU and CPU titles");
        c.rateLabel = AddLabel(p, kIdRateLabel, L"Updates");
        for (int i = 0; i < core::kOsdRateCount; ++i) c.rates[static_cast<size_t>(i)] = AddButton(p, kIdRateFirst + i, core::OsdRateName(i));
        c.rateHint = AddText(p, kIdRateHint, L"Fewer updates keep frame times flatter.", true);
        c.oledShift = AddButton(p, kIdOledShift, L"OLED care: shift 1 px every 3 min");
        c.styleHeader = AddLabel(p, kIdStyleHeader, L"Appearance");
        c.layoutLabel = AddLabel(p, kIdLayoutLabel, L"Layout");
        c.layouts[0] = AddButton(p, kIdLayoutFirst, L"One column");
        c.layouts[1] = AddButton(p, kIdLayoutFirst + 1, L"Two columns");
        c.textLabel = AddLabel(p, kIdTextLabel, L"Text size");
        c.textSlider = AddSlider(p, kIdTextSlider, 8, 24, g_settings.overlayPt, 1);
        c.textReadout = AddLabel(p, kIdTextReadout, L"", SS_RIGHT | SS_CENTERIMAGE);
        c.bgLabel = AddLabel(p, kIdBgLabel, L"Background");
        c.bgSlider = AddSlider(p, kIdBgSlider, 0, 100, g_settings.overlayOpacityPct, 5);
        c.bgReadout = AddLabel(p, kIdBgReadout, L"", SS_RIGHT | SS_CENTERIMAGE);
        c.fpsSizeLabel = AddLabel(p, kIdFpsSizeLabel, L"FPS number");
        c.fpsSizes[0] = AddButton(p, kIdFpsSizeFirst, L"Regular");
        c.fpsSizes[1] = AddButton(p, kIdFpsSizeFirst + 1, L"Large");
        c.compactRows = AddButton(p, kIdCompactRows, L"Compact rows");
        c.tooTall = AddText(p, kIdTooTall, L"Taller than the screen: turn on Compact rows or hide items.", true);
        c.itemsHeader = AddLabel(p, kIdItemsHeader, L"Show in overlay");
        c.resetItems = AddButton(p, kIdResetItems, L"Reset to defaults");
        for (int i = 0; i < core::kOsdItemCount; ++i) {
            if (static_cast<OsdItem>(i) == OsdItem::Motion && !kOsdMotionOffered) continue;   // No such box in the Stable build.
            c.items[static_cast<size_t>(i)] = AddButton(p, kIdItemFirst + i, core::OsdItemName(static_cast<OsdItem>(i)));
        }
        for (int g = 0; g < core::kOsdGroupCount; ++g) {
            c.groups[static_cast<size_t>(g)] = AddLabel(p, kIdGroupFirst + g, core::OsdGroupName(static_cast<core::OsdGroup>(g)), SS_LEFT | SS_CENTERIMAGE | SS_NOTIFY);
            g_mutedText.push_back(c.groups[static_cast<size_t>(g)]);
            c.groupAll[static_cast<size_t>(g)] = AddButton(p, kIdGroupAllFirst + g, core::OsdGroupName(static_cast<core::OsdGroup>(g)));
            c.groupLines[static_cast<size_t>(g)] = AddLabel(p, kIdGroupLineFirst + g, L"");
            c.groupGrips[static_cast<size_t>(g)] = AddLabel(p, kIdGroupGripFirst + g, L"", SS_NOTIFY);
            SetWindowSubclass(c.groupGrips[static_cast<size_t>(g)], GroupGripSubclassProc, 1, static_cast<DWORD_PTR>(g));
            SetWindowLongPtrW(c.groupGrips[static_cast<size_t>(g)], GWL_STYLE, GetWindowLongPtrW(c.groupGrips[static_cast<size_t>(g)], GWL_STYLE) | WS_TABSTOP);
            c.groupScaleLabels[static_cast<size_t>(g)] = AddLabel(p, kIdGroupScaleLabelFirst + g, L"Size");
            c.groupScales[static_cast<size_t>(g)] = AddSlider(p, kIdGroupScaleFirst + g, core::kOsdGroupScaleMin, core::kOsdGroupScaleMax,
                g_settings.groupScale[static_cast<size_t>(g)], core::kOsdGroupScaleStep);
            c.groupScaleReadouts[static_cast<size_t>(g)] = AddLabel(p, kIdGroupScaleReadoutFirst + g, L"", SS_RIGHT | SS_CENTERIMAGE);
        }
        c.latencySourceLabel = AddLabel(p, kIdLatencySourceLabel, L"Latency shows");
        c.latencyShow[0] = AddButton(p, kIdLatencyShowFirst, L"Automatic");
        for (int i = 0; i < core::kLatencyMetricCount; ++i)
            c.latencyShow[static_cast<size_t>(i + 1)] = AddButton(p, kIdLatencyShowFirst + 1 + i, core::LatencyMetricName(static_cast<core::LatencyMetric>(i)));
        c.overlayLatencyInput = AddButton(p, kIdOverlayLatencyInput, L"Measure input (for PC latency, input and click lag)");
        for (int i = 0; i < core::kOsdPresetCount; ++i)
            c.presets[static_cast<size_t>(i)] = AddButton(p, kIdPresetFirst + i, core::OsdPresetName(static_cast<core::OsdPreset>(i)));
    }
    // Analyzer.
    {
        HWND p = c.pages[kAnalyzerTab];
        c.analyzerStatus = AddText(p, kIdAnalyzerStatus, L"", true);
        c.analyzerGraph = AddControl(L"STATIC", L"", SS_LEFT, 0, 0, 10, 10, p, kIdAnalyzerGraph);
        SetWindowSubclass(c.analyzerGraph, FrameGraphSubclassProc, 1, 0);
        c.analyzerLive = AddControl(L"STATIC", L"", SS_LEFT, 0, 0, 10, 10, p, kIdAnalyzerStats);
        SetWindowSubclass(c.analyzerLive, StatsTableSubclassProc, 1, 0);
        c.analyzerVerify = AddButton(p, kIdVerify, L"Verify");
        c.analyzerExport = AddButton(p, kIdExportCsv, L"Export CSV");
        c.analyzerOpenLog = AddButton(p, kIdSessionLog, L"Session log");
        c.analyzerReset = AddButton(p, kIdNewSession, L"New session");
        c.latencyHeader = AddButton(p, kIdLatencyHeader, L"Latency");
        c.latencyInput = AddButton(p, kIdLatencyInput, L"Measure input lag (uses a little CPU)");
        c.latencyTable = AddControl(L"STATIC", L"", SS_LEFT, 0, 0, 10, 10, p, kIdLatencyTable);
        SetWindowSubclass(c.latencyTable, LatencyTableSubclassProc, 1, 0);
        c.latencyHint = AddText(p, kIdLatencyHint, L"", true);
        c.latencyBefore = AddButton(p, kIdLatencyBefore, L"Record before");
        c.latencyAfter = AddButton(p, kIdLatencyAfter, L"Record after");
        c.latencyClear = AddButton(p, kIdLatencyClear, L"Clear results");
        c.presentationHeader = AddButton(p, kIdPresentationHeader, L"Presentation");
        c.presentationGrade = AddText(p, kIdPresentationGrade, L"", false);
        SendMessageW(c.presentationGrade, WM_SETFONT, reinterpret_cast<WPARAM>(g_boldFont), FALSE);
        c.presentationSummary = AddText(p, kIdPresentationSummary, L"", true);
        const std::array<const wchar_t*, 5> labels{L"Model", L"Runtime", L"MPO", L"MPO policy", L"Collector"};
        for (size_t i = 0; i < labels.size(); ++i) {
            c.presentationLabels[i] = AddLabel(p, kIdPresentationLabelFirst + static_cast<int>(i), labels[i]);
            g_mutedText.push_back(c.presentationLabels[i]);
            c.presentationValues[i] = AddLabel(p, kIdPresentationValueFirst + static_cast<int>(i), L"Unavailable", SS_LEFT | SS_CENTERIMAGE | SS_ENDELLIPSIS);
        }
    }
    // Settings.
    {
        HWND p = c.pages[kSettingsTab];
        auto section = [&](int index) {
            c.sections[static_cast<size_t>(index)] = AddButton(p, kIdSectionFirst + index, kSectionTitles[static_cast<size_t>(index)]);
        };
        section(0);
        c.themeLabel = AddLabel(p, kIdThemeLabel, L"Theme");
        c.themes[0] = AddButton(p, kIdThemeFirst, L"Dark");
        c.themes[1] = AddButton(p, kIdThemeFirst + 1, L"Light");
        c.themes[2] = AddButton(p, kIdThemeFirst + 2, L"Match Windows");
        c.textSizeLabel = AddLabel(p, kIdTextSizeLabel, L"Text size");
        c.textSizeSlider = AddSlider(p, kIdTextSizeSlider, 0, static_cast<int>(kTextSizes.size()) - 1, TextSizeStop(g_settings.textSize), 1);
        c.textSizeReadout = AddLabel(p, kIdTextSizeReadout, L"", SS_RIGHT | SS_CENTERIMAGE);
        c.resetWindowSize = AddButton(p, kIdResetWindowSize, L"Reset window size");
        c.closeToTray = AddButton(p, kIdCloseToTray, L"Keep running in the tray when closed");
        c.startWithWindows = AddButton(p, kIdStartWithWindows, L"Start with Windows");
        c.openProfiles = AddButton(p, kIdOpenProfiles, L"Open profiles folder");
        c.storageInfo = AddText(p, kIdStorageInfo, StorageText().c_str(), true);
        c.settingsCopyLabel = AddLabel(p, kIdSettingsCopyLabel, L"Settings copy");
        c.settingsCopy = AddCombo(p, kIdSettingsCopy);
        for (const auto* item : {L"None", L"AppData (recommended)", L"A folder I choose…"}) SendMessageW(c.settingsCopy, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(item));
        SendMessageW(c.settingsCopy, CB_SETCURSEL, static_cast<WPARAM>(SettingsCopyChoice()), 0);
        c.restoreSettings = AddButton(p, kIdRestoreSettings, L"Restore from a folder…");
        c.uninstall = AddButton(p, kIdUninstall, L"Uninstall Flatline");
        section(1);
        c.hotkeyLabel = AddLabel(p, kIdHotkeyLabel, L"Overlay");
        c.hotkey = AddHotkeyField(p, kIdHotkey, g_settings.hotkey);
        c.reportHotkeyLabel = AddLabel(p, kIdReportHotkeyLabel, L"Report");
        c.reportHotkey = AddHotkeyField(p, kIdReportHotkey, g_settings.reportHotkey);
        c.notGameHotkeyLabel = AddLabel(p, kIdNotGameHotkeyLabel, L"Not a game");
        c.notGameHotkey = AddHotkeyField(p, kIdNotGameHotkey, g_settings.notGameHotkey);
        c.reportActionLabel = AddLabel(p, kIdReportActionLabel, L"Report action");
        c.reportAction = AddCombo(p, kIdReportAction);
        for (const auto* item : {L"Copy", L"Save to folder", L"Copy and save"}) SendMessageW(c.reportAction, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(item));
        SendMessageW(c.reportAction, CB_SETCURSEL, static_cast<WPARAM>(std::clamp(g_settings.reportGameAction, 0, 2)), 0);
        c.inGameKeysOn = AddButton(p, kIdInGameKeysOn, L"In-game shortcuts for the cap and pacing");
        for (size_t i = 0; i < std::size(kInGameKeys); ++i) {
            c.inGameKeyLabels[i] = AddLabel(p, kIdInGameKeyLabelFirst + static_cast<int>(i), kInGameKeys[i].label);
            c.inGameKeys[i] = AddHotkeyField(p, kIdInGameKeyFirst + static_cast<int>(i), InGameKeyText(i));
        }
        section(2);
        c.vrrLabel = AddLabel(p, kIdVrrLabel, L"VRR minimum");
        c.vrrSlider = AddSlider(p, kIdVrrSlider, 30, 90, g_settings.vrrMinHz, 1);
        c.vrrReadout = AddLabel(p, kIdVrrReadout, L"", SS_RIGHT | SS_CENTERIMAGE);
        c.vrrHint = AddText(p, kIdVrrHint, L"Bottom of your screen's VRR range, 48 Hz on most HDMI TVs. Below it, frames get doubled.", true);
        section(3);
        c.renderScaleLabel = AddLabel(p, kIdRenderScaleLabel, L"Render scale");
        c.renderScale = AddCombo(p, kIdRenderScale);
        for (int value : kRenderScaleValues) {
            const std::wstring text = value ? std::to_wstring(value) + L"%" : std::wstring(L"Off");
            SendMessageW(c.renderScale, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(text.c_str()));
        }
        SelectRenderScale();
        auto listField = [&](int id, const std::wstring& text) {
            // No scroll bar (it stays light in Dark): the field scrolls with the wheel and keys.
            HWND field = AddControl(L"EDIT", text.c_str(), ES_MULTILINE | ES_AUTOVSCROLL | WS_TABSTOP, 0, 0, 10, 10, p, id);
            SetWindowLongPtrW(field, GWL_EXSTYLE, GetWindowLongPtrW(field, GWL_EXSTYLE) | WS_EX_CLIENTEDGE);
            SetWindowPos(field, nullptr, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_FRAMECHANGED);
            return field;
        };
        c.exclusionsLabel = AddLabel(p, kIdExclusionsLabel, L"Never treat as games");
        c.exclusionsHint = AddText(p, kIdExclusionsHint, ExclusionsHintText().c_str(), true);
        c.exclusions = listField(kIdExclusions, g_settings.exclusions);
        c.showBuiltIn = AddButton(p, kIdShowBuiltIn, L"See built-in list…");
        c.browse = AddButton(p, kIdBrowseExe, L"Add app…");
        c.allowLabel = AddLabel(p, kIdAllowLabel, L"Always treat as games");
        c.allowHint = AddText(p, kIdAllowHint, L"Always measured, even if a list above includes them. One per line.", true);
        c.allow = listField(kIdAllow, g_settings.alwaysGames);
        c.browseAllow = AddButton(p, kIdBrowseAllow, L"Add app…");
        section(4);
        c.reportFolderLabel = AddLabel(p, kIdReportFolderLabel, L"Folder");
        g_mutedText.push_back(c.reportFolderLabel);
        c.reportFolder = AddLabel(p, kIdReportFolder, L"", SS_LEFT | SS_CENTERIMAGE | SS_PATHELLIPSIS | SS_NOTIFY);
        c.reportBrowse = AddButton(p, kIdReportBrowse, L"Change");
        c.reportOpen = AddButton(p, kIdReportOpen, L"Open folder");
        c.reportDelete = AddButton(p, kIdReportDelete, L"Delete all reports");
        section(5);
        c.capNewGames = AddButton(p, kIdCapNewGames, L"Cap new games at the recommended rate");
        c.gpuCut = AddButton(p, kIdGpuCut, L"Cut extra lag when the GPU is maxed out");
        c.antiCheatLabel = AddLabel(p, kIdAntiCheatLabel, L"Anti-cheat");
        c.antiCheatEngine = AddCombo(p, kIdAntiCheatEngine);
        for (const auto* item : {L"Driver cap", L"Game's own limiter"}) SendMessageW(c.antiCheatEngine, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(item));
        SendMessageW(c.antiCheatEngine, CB_SETCURSEL, g_settings.antiCheatEngine == static_cast<int>(core::LimiterEngine::Game) ? 1 : 0, 0);
        c.driverHint = AddText(p, kIdDriverHint, L"Driver caps stay in each game's NVIDIA profile until you pick Off or remove them here.", true);
        c.removeCaps = AddButton(p, kIdRemoveCaps, L"Remove all Flatline caps");
        SetWindowPos(GuideLink(core::Guide::Limiter), c.removeCaps, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);   // Tab reaches it here.
        section(6);
        auto wattCombo = [&](HWND& label, HWND& combo, int labelId, int comboId, const wchar_t* text, int value) {
            label = AddLabel(p, labelId, text);
            combo = AddCombo(p, comboId);
            for (int w : kPowerAlertValues) {
                const std::wstring item = w ? std::to_wstring(w) + L" W" : std::wstring(L"Off");
                SendMessageW(combo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(item.c_str()));
            }
            SendMessageW(combo, CB_SETCURSEL, static_cast<WPARAM>(IndexOf(kPowerAlertValues, value)), 0);
        };
        wattCombo(c.powerYellowLabel, c.powerYellow, kIdPowerYellowLabel, kIdPowerYellow, L"Yellow from", g_settings.powerYellowW);
        wattCombo(c.powerRedLabel, c.powerRed, kIdPowerRedLabel, kIdPowerRed, L"Red from", g_settings.powerRedW);
        wattCombo(c.powerAlertLabel, c.powerAlert, kIdPowerAlertLabel, kIdPowerAlert, L"Alert at", g_settings.powerAlertW);
        auto secondsCombo = [&](int id, const auto& values, int value, const wchar_t* zero) {
            HWND combo = AddCombo(p, id);
            for (int v : values) {
                const std::wstring item = v ? std::to_wstring(v) + L" s" : std::wstring(zero);
                SendMessageW(combo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(item.c_str()));
            }
            SendMessageW(combo, CB_SETCURSEL, static_cast<WPARAM>(IndexOf(values, value)), 0);
            return combo;
        };
        c.powerAlertAfter = AddLabel(p, kIdPowerAlertAfter, L"after");
        c.powerAlertDelay = secondsCombo(kIdPowerAlertDelay, kPowerAlertDelays, g_settings.powerAlertDelay, L"");
        c.powerOverlayAlert = AddButton(p, kIdPowerOverlayAlert, L"Alert in the overlay");
        c.powerSound = AddButton(p, kIdPowerSound, L"Alert sound");
        c.powerCapGuard = AddButton(p, kIdPowerCapGuard, L"Lower FPS cap to");
        c.powerCapFps = AddCombo(p, kIdPowerCapFps);
        for (int fps : kPowerCapValues) {
            const std::wstring text = std::to_wstring(fps) + L" FPS";
            SendMessageW(c.powerCapFps, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(text.c_str()));
        }
        SendMessageW(c.powerCapFps, CB_SETCURSEL, static_cast<WPARAM>(IndexOf(kPowerCapValues, g_settings.powerCapFps)), 0);
        c.powerCapAfter = AddLabel(p, kIdPowerCapAfter, L"after");
        c.powerCapDelay = secondsCombo(kIdPowerCapDelay, kPowerCapDelays, g_settings.powerCapDelay, L"");
        c.powerClose = AddButton(p, kIdPowerClose, L"Close the game");
        c.powerCloseAfter = AddLabel(p, kIdPowerCloseAfter, L"after");
        c.powerCloseDelay = secondsCombo(kIdPowerCloseDelay, kPowerCloseDelays, g_settings.powerCloseDelay, L"");
        c.powerCountdownLabel = AddLabel(p, kIdPowerCountdownLabel, L"Close countdown");
        c.powerCountdown = secondsCombo(kIdPowerCountdown, kPowerCountdowns, g_settings.powerCountdown, L"Off");
        c.powerHint = AddText(p, kIdPowerHint, PowerHintText().c_str(), true);
        section(kExperimentalSection);
        c.expHint = AddText(p, kIdExpHint, (std::wstring(L"These features are still being tested. Turning one off, going back to Stable or uninstalling undoes its changes.\n\nWhere to turn them on: here (overlays, RGB and sensor apps)") +
                                            (AmdSwitchesAvailable() ? L", the Motion tab (motion clarity) and the FreeSync tab (AMD switches)." : L" and the Motion tab (motion clarity).")).c_str(), true);
        SetWindowPos(GuideLink(core::Guide::Experimental), c.expHint, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);   // Tab reaches it here.
        c.expOverlayBlock = AddButton(p, kIdExpOverlayBlock, L"Keep overlays out of games (experimental)");
        c.expOverlayChoose = AddButton(p, kIdExpOverlayChoose, L"Choose overlays…");
        c.expBgApps = AddButton(p, kIdExpBgApps, L"Stop RGB and sensor apps (experimental)");
        c.expBgChoose = AddButton(p, kIdExpBgChoose, L"Choose apps…");
        c.expCompare = AddButton(p, kIdExpCompare, L"Before and after…");
        SyncExperimentalControls();
        section(kAboutSection);
        c.aboutText = AddText(p, kIdAboutText, FLATLINE_TITLE_W L"\n\u00A9 2026 EeK9X", false);
        c.aboutSource = link(p, kIdAboutSource, L"Source code");
        c.aboutLicense = link(p, kIdAboutLicense, L"License");
        c.aboutFeedback = link(p, kIdAboutFeedback, kFeedbackText);
        c.aboutSupport = AddButton(p, kIdAboutSupport, kSupportText);
        c.aboutChannelLabel = AddLabel(p, kIdAboutChannelLabel, L"Update channel");
        c.aboutChannel = AddCombo(p, kIdAboutChannel);
        for (const auto* item : {L"Stable", L"Experimental"}) SendMessageW(c.aboutChannel, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(item));
        SyncChannelCombo();
        c.aboutChannelNote = AddText(p, kIdAboutChannelNote, L"Click Check for updates on the Overview to get it.", true);
        c.aboutAuto = AddButton(p, kIdAboutAuto, L"Check at startup");
        c.aboutAdmin = AddButton(p, kIdAboutAdmin, L"Why administrator rights?");
        c.aboutCreditsToggle = link(p, kIdAboutCreditsToggle, L"Show credits");
        c.aboutCredits = AddText(p, kIdAboutCredits, kAboutCredits, true);
        c.aboutNotices = link(p, kIdAboutNotices, L"Third-party licenses");
    }
    // G-SYNC.
    {
        HWND p = c.pages[kGsyncTab];
        c.gsyncHint = AddText(p, kIdGsyncHint, GsyncHintText().c_str(), true);
        const auto& tweaks = core::GsyncTweaks();
        for (size_t i = 0; i < tweaks.size(); ++i) {
            c.gsyncLabels[i] = AddLabel(p, kIdGsyncLabelFirst + static_cast<int>(i), tweaks[i].label);
            c.gsyncCombos[i] = AddCombo(p, kIdGsyncComboFirst + static_cast<int>(i));
            for (const auto& choice : tweaks[i].choices) SendMessageW(c.gsyncCombos[i], CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(choice.label));
        }
        c.gsyncStatus = AddText(p, kIdGsyncStatus, L"", false);
        c.gsyncApplyAgain = AddButton(p, kIdGsyncApplyAgain, L"Apply again");
        c.gsyncRestart = AddButton(p, kIdGsyncRestart, L"Restart graphics driver…");
        c.gsyncDefaults = AddButton(p, kIdGsyncDefaults, L"Restore NVIDIA defaults");
        // 1.53: Vulkan/OpenGL present method.
        c.presentHeader = AddLabel(p, kIdPresentHeader, L"Vulkan and OpenGL games", SS_LEFT | SS_CENTERIMAGE | SS_NOTIFY);
        c.presentStatus = AddText(p, kIdPresentStatus, L"", true);
        SetWindowLongPtrW(c.presentStatus, GWL_STYLE, GetWindowLongPtrW(c.presentStatus, GWL_STYLE) | SS_NOTIFY);   // Hover shows why.
        c.presentLayered = AddButton(p, kIdPresentLayered, L"Prefer layered on DXGI swapchain");
        // 1.38: apps that flicker.
        c.flickerHeader = AddLabel(p, kIdFlickerHeader, OtherCard() ? L"Apps that flicker (experimental)" : L"Apps that flicker");
        c.flickerHint = AddText(p, kIdFlickerHint, OtherCard() ? L"FreeSync turns off while a checked app is in front. Not tried on a real AMD card yet." : L"Checked apps run at a fixed refresh rate, which stops their flicker. Applies when each app next starts.", true);
        c.flickerAdd = AddButton(p, kIdFlickerAdd, L"Add an app…");
        c.flickerRemove = AddButton(p, kIdFlickerRemove, L"Remove an app…");
        c.flickerStatus = AddText(p, kIdFlickerStatus, L"", false);
        if (kExperimentalBuild) {   // 1.93: shown on an AMD card.
            c.amdCapHeader = AddLabel(p, kIdAmdCapHeader, L"Driver frame cap");
            c.amdCapHint = AddText(p, kIdAmdCapHint, L"Radeon Chill holds the cap for the whole card in anti-cheat games and games set to Driver. Your own Chill setting comes back after. Not tried on a real AMD card yet.", true);
            c.amdCap = AddButton(p, kIdAmdCap, L"Cap with Radeon Chill (experimental)");
        }
        ReadFlickerApps();
        RebuildFlickerChecks();
        SyncGsyncControls();
        nv::RequestPresentMethodRead();
    }
    // Motion (1.24).
    {
        HWND p = c.pages[kMotionTab];
        // 1.84 (EeK): the box only makes motion clarity available; it is turned on per game, right under it.
        if (kExperimentalBuild) c.expMotion = AddButton(p, kIdExpMotion, L"Allow motion clarity in games (experimental)");
        c.motionGame = AddLabel(p, kIdMotionGame, L"", SS_LEFT | SS_CENTERIMAGE | SS_ENDELLIPSIS);
        c.motionModeLabel = AddLabel(p, kIdMotionModeLabel, L"Mode");
        c.motionMode = AddCombo(p, kIdMotionMode);
        for (auto mode : kMotionModes) if (mode != core::MotionMode::Display) SendMessageW(c.motionMode, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(MotionModeLabel(mode)));
        c.motionDriver = AddText(p, kIdMotionDriver, L"", false);
        c.motionGames = AddText(p, kIdMotionGames, L"", false);
        c.motionGamesOff = AddButton(p, kIdMotionGamesOff, L"Turn off in a game\u2026");
        c.motionHint = AddText(p, kIdMotionHint, MotionHintText().c_str(), true);
        c.motionWarning = AddText(p, kIdMotionWarning, MotionWarningText().c_str(), false);
        c.motionModeInfo = AddText(p, kIdMotionModeInfo, L"", true);
        c.motionRateLabel = AddLabel(p, kIdMotionRateLabel, L"Frame rate");
        c.motionRate = AddCombo(p, kIdMotionRate);
        c.motionRateInfo = AddText(p, kIdMotionRateInfo, L"", true);
        c.motionScanLabel = AddLabel(p, kIdMotionScanLabel, L"Scan");
        c.motionScan = AddCombo(p, kIdMotionScan);
        for (const wchar_t* label : {L"Top to bottom (softer flicker)", L"Whole screen at once (no bands)", L"Top to bottom, sharper"}) SendMessageW(c.motionScan, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(label));
        c.motionScanInfo = AddText(p, kIdMotionScanInfo, L"", true);
        c.motionGainLabel = AddLabel(p, kIdMotionGainLabel, L"Brightness");
        c.motionGain = AddSlider(p, kIdMotionGain, 50, 100, 50, 1);
        c.motionGainReadout = AddLabel(p, kIdMotionGainReadout, L"", SS_RIGHT | SS_CENTERIMAGE);
        c.motionGainInfo = AddText(p, kIdMotionGainInfo, L"", true);
        c.motionGammaLabel = AddLabel(p, kIdMotionGammaLabel, L"Display gamma");
        c.motionGamma = AddCombo(p, kIdMotionGamma);
        for (const wchar_t* label : {L"2.2 (Windows, most TVs)", L"2.4 (dark room)", L"2.0"}) SendMessageW(c.motionGamma, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(label));
        c.motionPanelLabel = AddLabel(p, kIdMotionPanelLabel, L"Display type");
        c.motionPanel = AddCombo(p, kIdMotionPanel);
        for (const wchar_t* label : {L"OLED, plasma or CRT", L"LCD (IPS, VA, TN or mini-LED)"}) SendMessageW(c.motionPanel, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(label));
        c.motionCompare = AddButton(p, kIdMotionCompare, L"Split screen: left half off, right half on");
        c.motionStatus = AddText(p, kIdMotionStatus, L"", false);
        c.motionStrobeLine = AddText(p, kIdMotionStrobeLine, L"", false);
        c.motionStrobeSetup = AddButton(p, kIdMotionStrobeSetup, L"Change display strobing\u2026");
        c.motionTest = AddButton(p, kIdMotionTest, L"Open test pattern…");
        c.motionHotkeyLabel = AddLabel(p, kIdMotionHotkeyLabel, L"On/off shortcut");
        c.motionHotkey = AddHotkeyField(p, kIdMotionHotkey, g_settings.motionHotkey);
        SyncMotionControls();
    }
    // HDR (1.41).
    {
        HWND p = c.pages[kHdrTab];
        c.hdrWarnings = AddText(p, kIdHdrWarnings, L"", false);
        c.hdrDisplayHeader = AddLabel(p, kIdHdrDisplayHeader, L"Display");
        c.hdrSwitch = AddButton(p, kIdHdrSwitch, L"Windows HDR");
        c.hdrSwitchNote = AddText(p, kIdHdrSwitchNote, L"", true);
        c.hdrDisplay = AddText(p, kIdHdrDisplay, L"", true);
        c.hdrNotes = AddText(p, kIdHdrNotes, L"", true);
        c.hdrCalibrate = AddButton(p, kIdHdrCalibrate, L"Get Windows HDR Calibration…");
        c.hdrWindowsSettings = AddButton(p, kIdHdrWindowsSettings, L"Windows HDR settings…");
        c.hdrGameHeader = AddLabel(p, kIdHdrGameHeader, L"Game");
        c.hdrGame = AddText(p, kIdHdrGame, L"", false);
        c.hdrGameNotes = AddText(p, kIdHdrGameNotes, L"", true);
        // 1.42: fixes for HDR games.
        c.hdrFixHeader = AddLabel(p, kIdHdrFixHeader, L"Fixes for HDR games");
        c.hdrFixHint = AddText(p, kIdHdrFixHint, L"Fixes gray blacks and blown-out highlights in HDR games. Not with anti-cheat.", true);
        c.hdrFixOn = AddButton(p, kIdHdrFixOn, L"Fix this game's HDR");
        c.hdrFixBlack = AddButton(p, kIdHdrFixBlack, L"Deeper blacks (gamma 2.2)");
        c.hdrFixTonemap = AddButton(p, kIdHdrFixTonemap, L"Fit highlights to the display");
        c.hdrFixGamePeakLabel = AddLabel(p, kIdHdrFixGamePeakLabel, L"Game's peak brightness");
        c.hdrFixGamePeak = AddCombo(p, kIdHdrFixGamePeak);   // Filled by FillHdrGamePeaks.
        c.hdrFixPeakLabel = AddLabel(p, kIdHdrFixPeakLabel, L"Brightest highlights");
        c.hdrFixPeak = AddSlider(p, kIdHdrFixPeak, 200, 1000, 1000, 50);
        c.hdrFixPeakReadout = AddLabel(p, kIdHdrFixPeakReadout, L"", SS_RIGHT | SS_CENTERIMAGE);
        c.hdrFixPeakInfo = AddText(p, kIdHdrFixPeakInfo, L"", true);
        c.hdrFixGainLabel = AddLabel(p, kIdHdrFixGainLabel, L"Overall brightness");
        c.hdrFixGain = AddSlider(p, kIdHdrFixGain, 50, 200, 100, 5);
        c.hdrFixGainReadout = AddLabel(p, kIdHdrFixGainReadout, L"", SS_RIGHT | SS_CENTERIMAGE);
        c.hdrFixCompare = AddButton(p, kIdHdrFixCompare, L"Split screen: left half without the fixes");
        c.hdrFixStatus = AddText(p, kIdHdrFixStatus, L"", false);
        // 1.43: SDR to HDR.
        c.sdrHdrHeader = AddLabel(p, kIdSdrHdrHeader, L"SDR games in HDR");
        c.sdrHdrHint = AddText(p, kIdSdrHdrHint, L"Shows SDR games in HDR. DirectX 11 and 12, not with anti-cheat.", true);
        c.sdrHdrOn = AddButton(p, kIdSdrHdrOn, L"Make this game HDR");
        c.sdrHdrHighlightsLabel = AddLabel(p, kIdSdrHdrHighlightsLabel, L"Highlights");
        c.sdrHdrHighlights = AddCombo(p, kIdSdrHdrHighlights);
        for (const wchar_t* label : {L"Off (SDR brightness)", L"Brighter highlights", L"Brighter highlights and colors"}) SendMessageW(c.sdrHdrHighlights, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(label));
        c.sdrHdrPeakLabel = AddLabel(p, kIdSdrHdrPeakLabel, L"Brightest highlights");
        c.sdrHdrPeak = AddSlider(p, kIdSdrHdrPeak, core::kSdrHdrMinPeakNits, 1000, core::kSdrHdrDefaultPeakNits, 50);
        c.sdrHdrPeakReadout = AddLabel(p, kIdSdrHdrPeakReadout, L"", SS_RIGHT | SS_CENTERIMAGE);
        c.sdrHdrPeakInfo = AddText(p, kIdSdrHdrPeakInfo, L"", true);
        c.sdrHdrLimit = AddButton(p, kIdSdrHdrLimit, L"Limit bright scenes");
        c.sdrHdrSrgb = AddButton(p, kIdSdrHdrSrgb, L"Lighter shadows (sRGB curve)");
        c.sdrHdrStatus = AddText(p, kIdSdrHdrStatus, L"", false);
        // ReShade preset import (1.44).
        c.presetHeader = AddLabel(p, kIdPresetHeader, L"ReShade presets");
        c.presetHint = AddText(p, kIdPresetHint, L"Copies a ReShade preset's HDR settings into this game's settings above.", true);
        c.presetImport = AddButton(p, kIdPresetImport, L"Import a ReShade preset…");
        c.presetStatus = AddText(p, kIdPresetStatus, L"", true);
        c.hdrModsHeader = AddLabel(p, kIdHdrModsHeader, L"HDR mods");
        c.hdrModsHint = AddText(p, kIdHdrModsHint, L"Looks this game up in the RenoDX and Luma mod lists on GitHub.", true);
        c.hdrFind = AddButton(p, kIdHdrFind, L"Find HDR mods");
        c.hdrModsStatus = AddText(p, kIdHdrModsStatus, L"", true);
        c.hdrModsWarnings = AddText(p, kIdHdrModsWarnings, L"", true);
        for (int i = 0; i < kHdrModLinks; ++i) c.hdrModLinks[static_cast<size_t>(i)] = AddButton(p, kIdHdrModLinkFirst + i, L"");
        SyncHdrControls();
    }

    g_tooltip = CreateWindowExW(WS_EX_TOPMOST, TOOLTIPS_CLASSW, nullptr, WS_POPUP | TTS_ALWAYSTIP | TTS_NOPREFIX,
        CW_USEDEFAULT, CW_USEDEFAULT, CW_USEDEFAULT, CW_USEDEFAULT, window, nullptr, g_instance, nullptr);
    SendMessageW(g_tooltip, TTM_SETMAXTIPWIDTH, 0, Ui(kTooltipWidth));
    ApplyTooltipTheme(g_tooltip);
    g_latencyTipRows = 0;   // A new tooltip window has no row tools yet.
    AddTooltip(c.limiterStatus, L" ");
    AddTooltip(c.pause, L"Pause measuring and the overlay. Caps stay on.");
    AddTooltip(c.modes[0], OffTooltip());
    AddTooltip(c.modes[1], L"Just under your top refresh rate (138 fps at 144 Hz), as NVIDIA Reflex does.");
    AddTooltip(c.modes[2], L"Your own cap.");
    AddTooltip(c.pacings[0], L"Most even motion, with a little more input lag. Best for slower games.");
    AddTooltip(c.pacings[1], L"Fastest response, on any graphics card. Costs a few % fps when the GPU is maxed out.");
    if (c.loadCap) {
        AddTooltip(c.loadCap, L"Lowers the cap when the game can't hold it, and raises it again when it can.");
        AddTooltip(c.loadCapLow, L"The lowest cap Flatline goes down to. G-SYNC Pulsar needs 90 fps or more.");
    }
    AddTooltip(c.engines[0], L"Flatline's own limiter, loaded into the game. Changes apply at once. Not for games with anti-cheat.");
    AddTooltip(c.engines[1], !OtherCard() ? L"NVIDIA driver cap. Safe with anti-cheat.\nApplies on the next game start."
                             : AmdSwitchesAvailable() ? L"Radeon Chill holds the cap (experimental). Turn it on in the FreeSync tab first."
                                                      : L"Needs an NVIDIA graphics card. Flatline's own limiter works on any card.");
    AddTooltip(c.engines[2], L"Flatline sets no cap: set it in the game's own settings, and Flatline checks that it holds.");
    AddTooltip(c.aboutSupport, L"Opens ko-fi.com/eek9x in your browser.");
    AddTooltip(c.aboutFeedback, L"Opens a new GitHub issue with your Flatline and Windows versions filled in. You decide what to send.");
    AddTooltip(c.notGame, L"No overlay, measuring or cap for this app. Undo in Settings > Detection.");
    AddTooltip(c.capSlider, L"Drag to set your own cap. Switches Limiter to Manual.");
    AddTooltip(c.capReadout, L"In Manual, click to type a cap.");
    AddTooltip(c.exportReport, L"Copy or save a text report.");
    AddTooltip(c.motionRate, L"The rate the game runs at. Auto leaves it to the game.");
    AddTooltip(c.motionGain, L"Lower: sharper and dimmer. Higher: brighter, with more blur on bright areas. SDR games only.");
    AddTooltip(c.motionGamma, L"Match your TV's gamma, to keep SDR games free of bands.");
    AddTooltip(c.hdrFixBlack, L"Gives dark scenes that look gray the depth they have in SDR.");
    AddTooltip(c.hdrFixTonemap, L"Keeps detail in highlights brighter than your display can show, such as the sky or the sun.");
    AddTooltip(c.hdrFixGain, L"Brightens or darkens the whole picture. Try the game's own HDR brightness first.");
    AddTooltip(c.hdrFixGamePeak, L"The peak brightness set in the game's own HDR menu.");
    AddTooltip(c.sdrHdrLimit, L"Keeps mostly bright screens, such as snow or menus, from getting too bright.");
    AddTooltip(c.presetImport, L"Copies AdvancedAutoHDR or RenoFX HDR Toolkit settings from a ReShade preset. The file is only read.");
    AddTooltip(c.sdrHdrSrgb, L"Makes dark areas a little lighter, for games made for the sRGB curve.");
    AddTooltip(c.sdrHdrHighlights, L"Off: SDR brightness with correct colors. Brighter highlights: up to the value below. And colors: bright reds and blues glow too.");
    AddTooltip(c.motionScan, L"How CRT beam draws each frame. Same for all games.");
    AddTooltip(c.motionPanel, L"On an LCD, Flatline shifts which refresh is lit now and then, so no ghost image stays.");
    AddTooltip(c.motionStrobeSetup, L"A test picture shows if this display really flashes. Saved for this display model.");
    AddTooltip(c.motionTest, L"Moving lines, full screen. 1 to 4: mode. C: split screen. F: frame rate. G: scan. Up, Down: speed. Esc: close.");
    AddTooltip(c.motionCompare, L"The left half shows the game without motion clarity, at the same brightness.");
    AddTooltip(c.motionHotkey, L"Turns motion clarity on and off in the game in front. Backspace clears.");
    AddTooltip(c.checkOverlays, L"Finds other limiters and overlays in the game, and says how to fix any that get in the way.");
    AddTooltip(c.resetItems, L"Restores the default items and appearance. The corner stays.");
    for (int i = 0; i < core::kOsdPresetCount; ++i) {
        static constexpr const wchar_t* kPresetTips[] = {L"FPS only.", L"FPS, 1% low, frame time and graph.", L"Standard plus GPU, CPU and time."};
        AddTooltip(c.presets[static_cast<size_t>(i)], kPresetTips[i]);
    }
    AddTooltip(c.groupAll[static_cast<size_t>(core::OsdGroup::Gpu)], L"All except power and voltage.");
    AddTooltip(c.items[static_cast<size_t>(OsdItem::GpuPower)], L"Can cause stutter on some drivers.");
    AddTooltip(c.items[static_cast<size_t>(OsdItem::GpuVoltage)], L"Can cause stutter on some drivers.");
    AddTooltip(c.items[static_cast<size_t>(OsdItem::CpuTemp)], L"Motherboard sensor. Often not the CPU core temperature.");
    {
        static std::wstring frameGenTip;
        frameGenTip = FrameGenTip();
        AddTooltip(c.items[static_cast<size_t>(OsdItem::RealFps)], frameGenTip.c_str());
    }
    AddTooltip(c.items[static_cast<size_t>(OsdItem::Latency)], L"Shows the readings you tick under Latency shows.");
    AddTooltip(c.overlayLatencyInput, L"Only PC latency, input lag and click lag need this.");
    AddTooltip(c.tileTheme, L"Original: slate gray with a blue graph (Classic only). Mono: grays, with amber and red warnings only.");
    AddTooltip(c.hwTitle, L"Automatic: GPU and CPU in one column, model names in two, both in Tiles.");
    AddTooltip(c.latencyShow[0], L"PC latency in Reflex games, else input lag while the mouse moves, else render lag.");
    for (int i = 0; i < core::kLatencyMetricCount; ++i) {
        if (static_cast<core::LatencyMetric>(i) == core::LatencyMetric::Pc) {
            static std::wstring pcTip;
            pcTip = PcLatencyTip();
            AddTooltip(c.latencyShow[static_cast<size_t>(i + 1)], pcTip.c_str());
        } else {
            AddTooltip(c.latencyShow[static_cast<size_t>(i + 1)], core::LatencyMetricTip(static_cast<core::LatencyMetric>(i)));
        }
    }
    AddTooltip(c.latencyInput, L"For input lag, click lag and PC latency. Costs a little CPU while the mouse moves.");
    AddTooltip(c.latencyBefore, L"Records 10 s of play without the overlay or filter, once the game is in front.");
    AddTooltip(c.latencyAfter, L"Records 10 s of play with the overlay or filter, once the game is in front.");
    AddTooltip(c.items[static_cast<size_t>(OsdItem::CpuUsage)], L"Whole CPU.");
    AddTooltip(c.items[static_cast<size_t>(OsdItem::Warnings)], L"Lower display mode, anti-cheat, RTSS and similar tools.");
    AddTooltip(c.items[static_cast<size_t>(OsdItem::Notices)], L"Shows briefly after a report is saved.");
    if (kOsdMotionOffered) AddTooltip(c.items[static_cast<size_t>(OsdItem::Motion)], L"The motion clarity mode and frame rate, in games that use it.");
    AddTooltip(c.marginSlider, L"Distance from the screen edge.");
    AddTooltip(c.gameName, L"Choose the app the limiter controls.");
    AddTooltip(c.capNewGames, L"Games without their own setting start at NVIDIA recommended.");
    if (c.expMotion) {
        // 1.84: it does change something outside the game (G-SYNC off in the NVIDIA driver).
        AddTooltip(c.expMotion, L"Off by default for every game. In each game you turn it on for, Flatline turns G-SYNC off, and back on after.");
    }
    AddTooltip(c.pacings[2], L"The NVIDIA driver paces the game, with the least input lag. For 64-bit DirectX 11 and 12 games without Reflex.");
    AddTooltip(c.gpuCut, L"Less waiting in line for the GPU, for Low latency pacing. Costs a few % fps and can rarely stutter.");
    AddTooltip(c.powerYellow, L"The overlay's POWER value turns yellow from here. No alert.");
    AddTooltip(c.powerRed, L"The overlay's POWER value turns red from here. No alert.");
    AddTooltip(c.powerAlertDelay, L"How long power must stay that high first.");
    AddTooltip(c.powerCapDelay, L"How long power must stay that high first.");
    AddTooltip(c.powerCloseDelay, L"How long power must stay that high before the countdown starts.");
    AddTooltip(c.powerCountdown, L"A warning in the overlay before the game is asked to close. The overlay shortcut cancels it.");
    AddTooltip(c.powerOverlayAlert, L"Red line in the overlay while power is over the alert.");
    AddTooltip(c.powerAlert, L"Starts the alert and safeguards below. Reading power can cause stutter on some drivers.");
    AddTooltip(c.powerSound, L"Plays the Windows warning sound once when the alert starts.");
    AddTooltip(c.powerCapGuard, L"Caps the game until it exits. Needs the frame limiter on for this game.");
    AddTooltip(c.powerClose, L"Asks the game to close. Unsaved progress may be lost.");
    AddTooltip(c.startWithWindows, L"Opens Flatline in the tray when you sign in to Windows.");
    AddTooltip(c.aboutAuto, L"Asks GitHub for a newer version once a day. Never installs by itself.");
    AddTooltip(c.textSizeSlider, L"Sets the size of Flatline's text and window.");
    AddTooltip(c.resetWindowSize, L"Undoes dragging the window's edges.");
    AddTooltip(c.openProfiles, L"App settings and one file per game.");
    AddTooltip(c.settingsCopy, L"Kept outside this folder, so your settings survive deleting it.");
    AddTooltip(c.restoreSettings, L"Loads settings and per-game caps from a folder with Flatline.ini.");
    AddTooltip(c.uninstall, L"Removes Flatline and everything it wrote. Asks about your settings, reports and driver caps first.");
    AddTooltip(c.layouts[0], L"One list.");
    AddTooltip(c.layouts[1], L"GPU and CPU side by side.");
    for (HWND span : c.spans) AddTooltip(span, L"Graph history.");
    AddTooltip(c.analyzerVerify, L"Compare with PresentMon for 60 s.");
    AddTooltip(c.analyzerExport, L"Save every frame to a CSV file.");
    AddTooltip(c.analyzerReset, L"Log this session and start a new one.");
    AddTooltip(c.hotkey, L"Works while a game is in front. Click, then press keys. Backspace clears.");
    AddTooltip(c.reportHotkey, L"Click, then press keys. Backspace clears.");
    AddTooltip(c.inGameKeysOn, L"Changes this game's cap and pacing without leaving the game. Unchecking frees the keys.");
    const wchar_t* tips[]{L"Raises this game's cap by 1 fps. Hold to keep going.",
                          L"Lowers this game's cap by 1 fps. Hold to keep going.",
                          L"Turns this game's cap off, and back on at the same number.",
                          L"Switches this game's pacing."};
    for (size_t i = 0; i < std::size(kInGameKeys); ++i) AddTooltip(c.inGameKeys[i], tips[i]);
    AddTooltip(c.reportAction, L"What the report shortcut does.");
    AddTooltip(c.notGameHotkey, L"Stops treating the app in front as a game, or undoes it. Backspace clears.");
    AddTooltip(c.antiCheatEngine, (L"What games with anti-cheat use. Driver cap: " + DriverCapText() + L" Game's own limiter: you set the cap in the game.").c_str());
    AddTooltip(c.renderScale, L"Used for the render size when the game doesn't report it.");
    AddTooltip(c.fpsSizes[1], L"Larger FPS number in one column.");
    AddTooltip(c.compactRows, L"Pairs share a line when they fit.");
    for (HWND grip : c.groupGrips) AddTooltip(grip, L"Drag to move, or Alt+Up and Alt+Down.");
    AddTooltip(c.removeCaps, L"Restore every NVIDIA profile Flatline changed.");
    for (size_t i = 0; i < c.gsyncCombos.size(); ++i) {
        AddTooltip(c.gsyncCombos[i], core::GsyncTweaks()[i].tip);
        AddTooltip(c.gsyncLabels[i], core::GsyncTweaks()[i].tip);
    }
    AddTooltip(c.gsyncRestart, L"The driver reads these settings when it starts, so this saves you restarting Windows.");
    AddTooltip(c.presentHeader, core::PresentMethodTip());
    AddTooltip(c.presentStatus, core::PresentMethodTip());
    AddTooltip(c.presentLayered, L"Sets the NVIDIA driver's global setting for all games. Unchecking or uninstalling puts it back.");
    AddTooltip(c.gsyncDefaults, L"Goes back to NVIDIA's own values. Apps that flicker stay as they are.");
    AddTooltip(c.flickerAdd, L"Adds an open app or a program on disk, and fixes it.");
    if (c.amdCap) AddTooltip(c.amdCap, L"Radeon Chill with both limits at the game's cap. Turn off Radeon Anti-Lag and Boost first.");
    AddTooltip(c.flickerRemove, L"Takes an app off the list and gives it G-SYNC back.");
    for (HWND check : c.flickerApps) AddTooltip(check, OtherCard() ? kFlickerTipAmd : kFlickerTip);
    RecreateUiFont();
    SendMessageW(c.presentationGrade, WM_SETFONT, reinterpret_cast<WPARAM>(g_boldFont), FALSE);
    SetSliderReadouts();
    SyncOverlayStyleControls();
    UpdateReportControls();
    // Focus rings only after keyboard use, not after mouse clicks.
    SendMessageW(window, WM_CHANGEUISTATE, MAKEWPARAM(UIS_INITIALIZE, UISF_HIDEFOCUS), 0);
    ApplyDarkMode();
    ShowActiveTab();
    UpdateHeader();
    UpdatePresentationPage();
    UpdateAnalyzerPage(true);
    UpdateLimiterUi();
}

bool RegisterNotGameHotkey(bool showError);
bool RegisterMotionHotkey(bool showError);

void CommitHotkey(HWND field, const std::wstring& text) {
    const int inGame = InGameKeyIndex(field);
    const bool report = field == g_controls.reportHotkey;
    const bool notGame = field == g_controls.notGameHotkey;
    const bool motion = field == g_controls.motionHotkey;
    std::wstring* setting = inGame >= 0 ? nullptr : &(report ? g_settings.reportHotkey : notGame ? g_settings.notGameHotkey : motion ? g_settings.motionHotkey : g_settings.hotkey);
    auto current = [&] { return setting ? *setting : InGameKeyText(static_cast<size_t>(inGame)); };
    auto store = [&](const std::wstring& keys) { if (setting) *setting = keys; else SetInGameKeyText(static_cast<size_t>(inGame), keys); };
    const std::wstring previous = current();
    auto registerIt = [&](bool showError) {
        return inGame >= 0 ? RegisterInGameKey(static_cast<size_t>(inGame), showError)
             : report ? RegisterReportHotkey(showError) : notGame ? RegisterNotGameHotkey(showError) : motion ? RegisterMotionHotkey(showError) : RegisterConfiguredHotkey(showError);
    };
    if (text != previous) {
        if (const wchar_t* taken = ShortcutTakenBy(field, text)) {
            spikebuster::dialogs::ThemedMessageBox(g_settingsWindow, taken, L"Flatline — Shortcut unavailable", MB_OK | MB_ICONWARNING);
        } else {
            store(text);
            const bool ok = registerIt(true);
            if (!ok) { store(previous); registerIt(false); }
            SaveSettings();
        }
    }
    const std::wstring shown = current();
    SetWindowTextW(field, shown.c_str());
    SendMessageW(field, EM_SETSEL, shown.size(), shown.size());
    if (motion) {
        SyncMotionControls();
        if (g_settingsWindow && g_activeTab == kMotionTab) LayoutSettingsControls(g_settingsWindow);
    }
    UpdateHeader();
    LayoutSettingsControls(g_settingsWindow);
}

// Start with Windows: a Task Scheduler logon task, because Windows doesn't start
// an administrator app from the Run key. It runs Flatline elevated with no UAC
// prompt and no time limit, in the tray (--startup).
constexpr wchar_t kStartupTaskName[] = L"Flatline";
std::wstring XmlEscape(const std::wstring& text) {
    std::wstring out;
    for (wchar_t ch : text) {
        if (ch == L'&') out += L"&amp;"; else if (ch == L'<') out += L"&lt;"; else if (ch == L'>') out += L"&gt;"; else out += ch;
    }
    return out;
}

template <typename F> bool WithTaskFolder(F f) {
    const HRESULT init = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    bool ok = false;
    ITaskService* service = nullptr;
    static const CLSID kTaskScheduler{0x0f87369f, 0xa4e5, 0x4cfc, {0xbd, 0x3e, 0x73, 0xe6, 0x15, 0x45, 0x72, 0xdd}};
    if (SUCCEEDED(CoCreateInstance(kTaskScheduler, nullptr, CLSCTX_INPROC_SERVER, __uuidof(ITaskService), reinterpret_cast<void**>(&service))) && service) {
        VARIANT empty{}; VariantInit(&empty);
        ITaskFolder* folder = nullptr;
        BSTR root = SysAllocString(L"\\");
        if (SUCCEEDED(service->Connect(empty, empty, empty, empty)) && SUCCEEDED(service->GetFolder(root, &folder)) && folder) {
            ok = f(folder);
            folder->Release();
        }
        SysFreeString(root);
        service->Release();
    }
    if (SUCCEEDED(init)) CoUninitialize();
    return ok;
}

// Program Files, 64-bit and 32-bit: only an administrator can change what is in them.
bool InProgramFiles(const std::filesystem::path& path) {
    std::error_code ec;   // The real path: a link in Program Files can lead out of it.
    const auto real = std::filesystem::weakly_canonical(path, ec);
    if (ec) return false;
    return core::PathInside(KnownFolder(FOLDERID_ProgramFiles).wstring(), real.wstring()) ||
           core::PathInside(KnownFolder(FOLDERID_ProgramFilesX86).wstring(), real.wstring());
}

// Whether there is a Start with Windows task and it is this copy's to change. Since 1.94 a copy in Program Files
// keeps its task when another copy starts or is uninstalled (core/safe_paths.h).
bool StartupTaskIsOurs() {
    std::wstring xml;
    const bool found = WithTaskFolder([&](ITaskFolder* folder) {
        IRegisteredTask* task = nullptr;
        BSTR name = SysAllocString(kStartupTaskName);
        const bool ok = SUCCEEDED(folder->GetTask(name, &task)) && task;
        BSTR text = nullptr;
        if (ok && SUCCEEDED(task->get_Xml(&text)) && text) xml = text;
        SysFreeString(text);
        if (task) task->Release();
        SysFreeString(name);
        return ok;
    });
    if (!found) return false;
    const std::filesystem::path program = core::TaskCommand(xml);
    std::error_code ec;
    return core::TaskFollowsThisCopy(InProgramFiles(program), std::filesystem::exists(program, ec), InProgramFiles(ExeFolder()));
}

bool RegisterStartupTask() {
    wchar_t exe[MAX_PATH * 2]{};
    GetModuleFileNameW(nullptr, exe, static_cast<DWORD>(std::size(exe)));
    wchar_t domain[256]{}, user[256]{};
    GetEnvironmentVariableW(L"USERDOMAIN", domain, 256);
    GetEnvironmentVariableW(L"USERNAME", user, 256);
    const std::wstring account = XmlEscape(std::wstring(domain) + L"\\" + user);
    const std::wstring xml =
        L"<?xml version=\"1.0\" encoding=\"UTF-16\"?>"
        L"<Task version=\"1.2\" xmlns=\"http://schemas.microsoft.com/windows/2004/02/mit/task\">"
        L"<RegistrationInfo><Description>Starts Flatline in the tray when you sign in.</Description></RegistrationInfo>"
        L"<Triggers><LogonTrigger><Enabled>true</Enabled><UserId>" + account + L"</UserId><Delay>PT5S</Delay></LogonTrigger></Triggers>"
        L"<Principals><Principal id=\"Author\"><UserId>" + account + L"</UserId><LogonType>InteractiveToken</LogonType><RunLevel>HighestAvailable</RunLevel></Principal></Principals>"
        L"<Settings><MultipleInstancesPolicy>IgnoreNew</MultipleInstancesPolicy><DisallowStartIfOnBatteries>false</DisallowStartIfOnBatteries>"
        L"<StopIfGoingOnBatteries>false</StopIfGoingOnBatteries><ExecutionTimeLimit>PT0S</ExecutionTimeLimit><Priority>5</Priority></Settings>"
        L"<Actions Context=\"Author\"><Exec><Command>\"" + XmlEscape(exe) + L"\"</Command><Arguments>--startup</Arguments></Exec></Actions></Task>";
    return WithTaskFolder([&](ITaskFolder* folder) {
        BSTR name = SysAllocString(kStartupTaskName);
        BSTR text = SysAllocString(xml.c_str());
        VARIANT empty{}; VariantInit(&empty);
        IRegisteredTask* task = nullptr;
        const bool ok = SUCCEEDED(folder->RegisterTask(name, text, TASK_CREATE_OR_UPDATE, empty, empty, TASK_LOGON_INTERACTIVE_TOKEN, empty, &task));
        if (task) task->Release();
        SysFreeString(text);
        SysFreeString(name);
        return ok;
    });
}

bool SetStartWithWindows(bool on) {
    bool ok;
    if (on) ok = RegisterStartupTask();
    else ok = WithTaskFolder([](ITaskFolder* folder) {
        BSTR name = SysAllocString(kStartupTaskName);
        const HRESULT hr = folder->DeleteTask(name, 0);
        SysFreeString(name);
        return SUCCEEDED(hr) || hr == HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND);
    });
    if (ok) g_startWithWindows = on;
    return ok;
}

void StartupTaskRefused() {
    spikebuster::dialogs::ThemedMessageBox(g_settingsWindow, L"Windows didn't accept the startup task.", L"Start with Windows", MB_OK | MB_ICONWARNING);
}

// 1.79: the tray tip also says when the check at start found a newer build.
std::wstring TrayTipText() {
    std::wstring text = L"Flatline — monitoring";
    if (!g_updateNoticeVersion.empty()) text += L". Update " + g_updateNoticeVersion + L" available";
    return text.substr(0, 127);
}

void SetTrayTip() {
    if (!g_trayAdded || !g_settingsWindow) return;
    NOTIFYICONDATAW data{};
    data.cbSize = sizeof(data); data.hWnd = g_settingsWindow; data.uID = kTrayId;
    data.uFlags = NIF_TIP | NIF_SHOWTIP;
    wcscpy_s(data.szTip, TrayTipText().c_str());
    Shell_NotifyIconW(NIM_MODIFY, &data);
}

void AddTrayIcon() {
    if (g_trayAdded || !g_settingsWindow) return;
    NOTIFYICONDATAW data{};
    data.cbSize = sizeof(data); data.hWnd = g_settingsWindow; data.uID = kTrayId;
    data.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP | NIF_SHOWTIP;
    data.uCallbackMessage = kTrayMessage;
    // Tray icons follow the tray's DPI: LoadIconMetric picks the right size from the .ico.
    if (FAILED(LoadIconMetric(g_instance, MAKEINTRESOURCEW(IDI_SPIKEBUSTER), LIM_SMALL, &data.hIcon))) data.hIcon = LoadIconW(nullptr, IDI_APPLICATION);
    wcscpy_s(data.szTip, TrayTipText().c_str());
    g_trayAdded = Shell_NotifyIconW(NIM_ADD, &data) != FALSE;
    if (g_trayAdded) { data.uVersion = NOTIFYICON_VERSION_4; Shell_NotifyIconW(NIM_SETVERSION, &data); }
}

void RemoveTrayIcon() {
    if (!g_trayAdded) return;
    NOTIFYICONDATAW data{}; data.cbSize = sizeof(data); data.hWnd = g_settingsWindow; data.uID = kTrayId;
    Shell_NotifyIconW(NIM_DELETE, &data); g_trayAdded = false;
}

// Explorer sends this to every window when it starts, so also after a crash: the icons next to the clock are gone then (2.06).
// It sends it for a new display scale too, with the icon still there: that is why the old one is removed first.
const UINT kTaskbarCreated = RegisterWindowMessageW(L"TaskbarCreated");
void PutTrayIconBack() {
    g_trayAdded = true;
    RemoveTrayIcon();
    AddTrayIcon();
}

void ShowSettings() {
    PostMessageW(g_settingsWindow, kStartupPlaceMessage, 0, 0);
    ShowWindow(g_settingsWindow, SW_RESTORE);
    SetWindowPos(g_settingsWindow, HWND_TOPMOST, 0, 0, 0, 0,
        SWP_NOMOVE | SWP_NOSIZE | SWP_SHOWWINDOW);
    SetWindowPos(g_settingsWindow, HWND_NOTOPMOST, 0, 0, 0, 0,
        SWP_NOMOVE | SWP_NOSIZE | SWP_SHOWWINDOW);
    SetForegroundWindow(g_settingsWindow);
}

void ShowTrayMenu() {
    HMENU menu = CreatePopupMenu();
    AppendMenuW(menu, MF_STRING, 2001, L"Open Flatline");
    AppendMenuW(menu, MF_STRING | (g_settings.overlayShown ? MF_CHECKED : MF_UNCHECKED), 2002, L"Show overlay");
    AppendMenuW(menu, MF_STRING, 2005, g_monitoring ? L"Pause monitoring" : L"Resume monitoring");
    AppendMenuW(menu, MF_STRING, 2004, L"Export report");
    {
        // 1.21: the game Flatline shows now; picking it again (from Settings) undoes it.
        const auto target = NotAGameTarget();
        std::wstring text = target.empty() ? std::wstring(L"Not a game") : L"Not a game: " + std::filesystem::path(target).filename().wstring();
        for (size_t at = text.find(L'&'); at != std::wstring::npos; at = text.find(L'&', at + 2)) text.insert(at, 1, L'&');
        AppendMenuW(menu, MF_STRING | (target.empty() ? MF_GRAYED : 0), 2007, text.c_str());
    }
    AppendMenuW(menu, MF_STRING | (UpdateBusy() ? MF_GRAYED : 0), 2006, L"Check for updates");
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING, 2003, L"Exit Flatline");
    POINT point{}; GetCursorPos(&point); SetForegroundWindow(g_settingsWindow);
    TrackPopupMenu(menu, TPM_RIGHTBUTTON | TPM_BOTTOMALIGN | TPM_LEFTALIGN, point.x, point.y, 0, g_settingsWindow, nullptr);
    DestroyMenu(menu); PostMessageW(g_settingsWindow, WM_NULL, 0, 0);
}

// Monitoring runs while Flatline runs; Pause stops measuring and hides the overlay.
void StartMonitoring() {
    if (g_monitoring) return;
    g_monitoring = true;
    spikebuster::SetPresentationEtwInputTracking(g_settings.latencyInput);
    spikebuster::StartPresentationEtw();
    g_gameForeground = false;
    g_analyzerMessage.clear();
    SetSamplingTimer(kActiveSampleMs);
    g_analyzerIntervalMs = kAnalyzerTickMs;
    SetTimer(g_settingsWindow, kAnalyzerTimer, kAnalyzerTickMs, nullptr);
    UpdateHeader();
    UpdateAnalyzerPage(true);
    UpdateLimiterUi();
    RenderOverlay();
}

void StopMonitoring() {
    if (!g_monitoring) return;
    KillTimer(g_settingsWindow, kAnalyzerTimer);
    if (g_verifyProcess) AbortVerification(L"Verification stopped: monitoring was paused.");
    {
        auto batch = spikebuster::TakePresentationFrames();
        if (batch.processId == g_sessionPid) AddMeasuredFrames(batch.processId, batch.frames);
    }
    EndSession();
    spikebuster::StopPresentationEtw();
    flatline::gamestart::Stop();
    g_monitoring = false;
    RestoreMotionDisplay();
    g_gameForeground = false;
    g_snapshot = {};
    g_limiterPid = 0;
    SyncAmdCap();   // Flatline no longer sees the game close.
    g_limiterNeedsRestart = false;
    g_limiterOverSince = 0;
    g_candidateWindow = nullptr; g_candidateSamples = 0; g_ineligibleSamples = 0;
    KillTimer(g_settingsWindow, kSampleTimer);
    UpdateHeader();
    UpdateAnalyzerPage(true);
    UpdateLimiterUi();
    RenderOverlay();
    InvalidateRect(g_controls.tiles, nullptr, FALSE);
    InvalidateRect(g_controls.sparkline, nullptr, FALSE);
}

LRESULT CALLBACK OverlayProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam) {
    if (message == WM_NCHITTEST) return HTTRANSPARENT;
    return DefWindowProcW(window, message, wParam, lParam);
}

// ---------------------------------------------------------------------------
// Report: one plain-text report, copied to the clipboard and/or saved as a
// TXT file in the reports folder (Documents\Flatline by default).
// ---------------------------------------------------------------------------

std::wstring WindowsVersionText() {
    using RtlGetVersionFn = LONG (WINAPI*)(OSVERSIONINFOW*);
    OSVERSIONINFOW version{sizeof(version)};
    if (auto rtl = reinterpret_cast<RtlGetVersionFn>(GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "RtlGetVersion"))) rtl(&version);
    DWORD ubr = 0, size = sizeof(ubr);
    RegGetValueW(HKEY_LOCAL_MACHINE, L"SOFTWARE\\Microsoft\\Windows NT\\CurrentVersion", L"UBR", RRF_RT_REG_DWORD, nullptr, &ubr, &size);
    return std::to_wstring(version.dwMajorVersion) + L"." + std::to_wstring(version.dwMinorVersion) + L"." +
        std::to_wstring(version.dwBuildNumber) + L"." + std::to_wstring(ubr);
}

// A web page in the browser, or a Store or Windows Settings page, without Flatline's administrator rights (1.94). When
// that can't be done, the address is shown instead. FLATLINE_TEST_LINKS (tests only): it is added to that file.
void OpenLink(const std::wstring& url) {
    const std::wstring testFile = updater::TestSwitchPath(L"FLATLINE_TEST_LINKS");
    if (!testFile.empty()) { std::wofstream(std::filesystem::path(testFile), std::ios::app) << url << L"\n"; return; }
    if (spikebuster::hdr::OpenLink(url)) return;
    spikebuster::dialogs::ThemedMessageBox(g_settingsWindow, (L"Flatline couldn't open this page. You can open it yourself:\n\n" + url).c_str(), kAppName, MB_OK | MB_ICONINFORMATION);
}

// 1.86: Settings > About > Send feedback. Only the Flatline and Windows versions; nothing is sent from here.
std::wstring FeedbackLink() {
    return Widen(core::FeedbackUrl(Utf8(updater::kRepo), SPIKEBUSTER_VERSION, kExperimentalBuild, core::WindowsName(Utf8(WindowsVersionText()))));
}

BOOL CALLBACK AppendMonitorInfo(HMONITOR monitor, HDC, LPRECT, LPARAM data) {
    auto& out = *reinterpret_cast<std::wstringstream*>(data);
    MONITORINFOEXW info{}; info.cbSize = sizeof(info);
    if (!GetMonitorInfoW(monitor, &info)) return TRUE;
    DEVMODEW mode{}; mode.dmSize = sizeof(mode);
    EnumDisplaySettingsExW(info.szDevice, ENUM_CURRENT_SETTINGS, &mode, 0);
    UINT dpiX = 96, dpiY = 96; GetDpiForMonitor(monitor, MDT_EFFECTIVE_DPI, &dpiX, &dpiY);
    DISPLAY_DEVICEW device{}; device.cb = sizeof(device);
    EnumDisplayDevicesW(info.szDevice, 0, &device, 0);
    out << L"  " << info.szDevice << L": " << mode.dmPelsWidth << L"x" << mode.dmPelsHeight << L" @ " << mode.dmDisplayFrequency
        << L" Hz, scaling " << MulDiv(static_cast<int>(dpiX), 100, 96) << L"% (" << dpiX << L" dpi)"
        << ((info.dwFlags & MONITORINFOF_PRIMARY) ? L", primary" : L"") << L", " << device.DeviceString << L"\n";
    return TRUE;
}

std::wstring GpuText() {
    std::wstring out;
    DISPLAY_DEVICEW device{}; device.cb = sizeof(device);
    for (DWORD i = 0; EnumDisplayDevicesW(nullptr, i, &device, 0); ++i) {
        const std::wstring name = device.DeviceString;
        if ((device.StateFlags & DISPLAY_DEVICE_ACTIVE) && out.find(name) == std::wstring::npos) out += (out.empty() ? L"" : L", ") + name;
        device = {}; device.cb = sizeof(device);
    }
    return out.empty() ? L"unknown" : out;
}

std::wstring ReadTextFile(const std::filesystem::path& path) {
    std::ifstream file(path, std::ios::binary);
    std::string bytes((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
    return Widen(bytes);
}

std::filesystem::path NewestFile(const std::filesystem::path& folder, const wchar_t* extension) {
    std::error_code ec;
    std::filesystem::path best;
    std::filesystem::file_time_type bestTime{};
    for (const auto& entry : std::filesystem::directory_iterator(folder, ec)) {
        if (entry.path().extension() != extension) continue;
        const auto time = entry.last_write_time(ec);
        if (best.empty() || time > bestTime) { best = entry.path(); bestTime = time; }
    }
    return best;
}

std::wstring DiagnosticsReport() {
    std::wstringstream out;
    out << L"Flatline report\n";
    out << L"Created: " << Widen(LocalTimeText()) << L"\n";
    out << L"Version: " << SPIKEBUSTER_VERSION_W << (kExperimentalBuild ? L" Experimental" : L"") << L", commit " << Widen(SPIKEBUSTER_BUILD_ID) << L" (compiled " << Widen(__DATE__ " " __TIME__) << L")\n";
    out << L"Windows: " << WindowsVersionText() << L", running as administrator: " << (IsUserAnAdmin() ? L"yes" : L"no") << L"\n";
    out << L"GPU: " << GpuText() << L"\n";
    out << L"Displays:\n";
    EnumDisplayMonitors(nullptr, nullptr, AppendMonitorInfo, reinterpret_cast<LPARAM>(&out));
    RECT window{}; GetClientRect(g_settingsWindow, &window);
    out << L"Flatline window: client " << MulDiv(window.right, 96, static_cast<int>(g_uiDpi)) << L"x"
        << MulDiv(window.bottom, 96, static_cast<int>(g_uiDpi)) << L" DIP at " << MulDiv(static_cast<int>(g_uiDpi), 100, 96)
        << L"%, " << (IsWindowVisible(g_settingsWindow) ? (IsIconic(g_settingsWindow) ? L"minimized" : L"visible") : L"in tray") << L"\n";
    out << L"Monitoring: " << (g_monitoring ? L"on" : L"paused") << L", game in front: " << (g_gameForeground ? L"yes" : L"no") << L"\n";
    out << L"Not games: " << core::BuiltInBlockCount() << L" built in, yours: " << SplitList(g_settings.exclusions).size()
        << L", always games: " << SplitList(g_settings.alwaysGames).size() << L", last skipped: "
        << (g_lastSkippedApp.empty() ? std::wstring(L"none") : g_lastSkippedApp + L" (" + core::VerdictText(g_lastSkippedVerdict, g_lastSkippedApp) + L")") << L"\n";
    if (g_snapshot.valid) {
        const auto path = ProcessPath(g_snapshot.processId);
        const auto signs = core::FindGameSignals(path.empty() ? g_snapshot.processName : path, GameModules(g_snapshot.processId).paths);
        out << L"Game signs: " << (signs.evidence == core::GameEvidence::Strong ? L"strong (" + signs.sign + L")"
                                   : signs.evidence == core::GameEvidence::Weak ? std::to_wstring(signs.weak) + L" weak (" + signs.sign + L"...)" : std::wstring(L"none"))
            << L", " << core::VerdictText(AppVerdictFor(path.empty() ? g_snapshot.processName : path), g_snapshot.processName) << L"\n";
        out << L"NVIDIA Reflex: " << ReflexStatusText() << L"\n";
    }
    out << L"Overlay: " << (g_settings.overlayShown ? L"shown" : L"hidden") << L", corner " << static_cast<int>(g_settings.corner)
        << L", " << g_settings.overlayPt << L" pt, margin " << g_settings.overlayMargin << L", background " << g_settings.overlayOpacityPct
        << L"%, graph " << g_settings.graphSpan << L" s, items 0x" << std::hex << g_settings.overlayItems << std::dec
        << L", style " << (g_settings.overlayDesign ? L"Tiles " : L"Classic") << (g_settings.overlayDesign ? core::OsdThemeName(static_cast<core::OsdTheme>(g_settings.overlayTheme)) : L"")
        << L", updates " << core::OsdRateName(g_settings.overlayRate) << L", OLED shift " << (g_settings.oledShift ? L"on" : L"off") << L"\n";

    out << L"\n== Game ==\n";
    out << (g_snapshot.valid ? OsdBlocksText(BuildOsdBlocks(g_snapshot, core::kOsdAllItems, false)) : std::wstring(L"No game in front")) << L"\n";
    out << L"Title: " << g_snapshot.title << L"\n";
    out << L"Highest refresh rate: " << g_snapshot.maxRefreshHz << L" Hz\n";
    out << L"Snapshot: " << SnapshotJson(g_snapshot) << L"\n";
    if (const auto live = spikebuster::pacer::Status(); live.upscaleTickMs && live.upscaler != core::kPacerUpscalerXess) {
        // What DLSS was given and what the driver sets, for a quality or preset that looks wrong.
        const auto name = [](const std::wstring& text) { return text.empty() ? std::wstring(L"unknown") : text; };
        out << L"DLSS in the game: mode given " << name(core::UpscalerQualityName(live.upscalerGivenQuality, true))
            << L", preset given " << name(core::DlssPresetName(live.upscalerPreset))
            << L", turned from FSR by a mod: " << (live.upscalerTranslated ? L"yes" : L"no") << L"\n";
        out << L"DLSS in the driver: preset set " << (g_dlssPresetOverride < 0 ? std::wstring(L"none") : name(core::DlssPresetName(g_dlssPresetOverride)))
            << L", preset applied " << (g_ngx.srPreset < 0 ? std::wstring(L"none") : name(core::DlssPresetName(g_ngx.srPreset)))
            << (g_ngx.read ? L"" : L" (the driver didn't say)") << L", the game's profile " << (g_dlssProfile.empty() ? std::wstring(L"none") : g_dlssProfile) << L"\n";
    }

    out << L"\n== Presentation ==\n" << PresentationHeading(g_snapshot) << L"\n" << PresentationSummary(g_snapshot) << L"\n"
        << PresentationPathText(g_snapshot) << L"\n";

    out << L"\n== Frame analysis ==\n";
    out << L"Session: " << (g_sessionPid ? g_sessionProcess + L" (PID " + std::to_wstring(g_sessionPid) + L"), started " + Widen(g_sessionStarted) : L"none") << L"\n";
    out << L"VRR minimum: " << g_settings.vrrMinHz << L" Hz" << (g_analyzer.Truncated() ? L", oldest frames dropped" : L"") << L"\n";
    out << core::TraceLossReport(g_traceLoss) << L"\n";
    if (g_gsync.nvidia) {
        out << L"G-SYNC driver values:";
        const auto& tweaks = core::GsyncTweaks();
        for (size_t i = 0; i < tweaks.size(); ++i) {
            out << L" " << tweaks[i].valueName << L"=";
            if (g_gsync.registry[i]) { wchar_t hex[16]{}; swprintf_s(hex, L"0x%X", *g_gsync.registry[i]); out << hex; } else out << L"default";
        }
        out << (g_settings.gsyncPending ? L" (waiting for a driver restart)" : L"") << L"\n";
        const auto doubling = core::LfcDoubling(GsyncDisplayHz(), g_settings.vrrMinHz, GsyncFrameSplit());
        if (doubling.onFps > 0) out << L"Frame doubling starts below " << core::FormatFps(doubling.onFps) << L" FPS, stops above " << core::FormatFps(doubling.offFps) << L" FPS\n";
        for (const auto& other : g_gsync.others) out << L"Changed outside Flatline: " << other << L"\n";
    }
    if (OtherCard()) {
        g_otherGpu = flatline::othergpu::Read();   // The values now, for the report.
        out << core::OtherGpuReport(g_otherGpu);
        if (AmdSwitchesAvailable()) {
            const auto apps = ExpValue(kExpAmdFlicker);
            out << L"AMD switches (experimental): FreeSync off for " << (apps.empty() ? L"no apps" : apps) << (g_freeSyncOffOn.empty() ? L"" : L" (off now)")
                << L"; Radeon Chill cap " << (AmdCapOn() ? L"on" : L"off") << (g_amdCapFps > 0 ? L", holding " + std::to_wstring(g_amdCapFps) + L" fps" : L"")
                << (g_amdCapError.empty() ? L"" : L", " + g_amdCapError) << (g_flickerMessage.empty() ? L"" : L"; " + g_flickerMessage) << L"\n";
        }
    }
    out << core::FrameStatsReport(g_liveStats, L"LAST 10 SECONDS", g_frameGenHistory.Recent(kLiveWindowSeconds, g_analyzer.QpcFrequency())) << L"\n\n";
    out << core::FrameStatsReport(g_analyzer.Stats(), L"WHOLE SESSION", g_frameGenHistory.Summary()) << L"\n";
    out << L"\n== Latency ==\n" << LatencyReport();

    {
        const auto v = spikebuster::sensors::Latest();
        out << L"\n== GPU and CPU (overlay readings, once a second) ==\n";
        if (!v.tick) out << L"Not read: no GPU or CPU item is shown in the overlay.\n";
        else {
            out << L"GPU: " << (v.gpuAvailable ? v.gpuName : L"unavailable: " + v.gpuError) << L"\n";
            out << L"GPU usage " << v.gpuUsagePct << L"%, " << v.gpuTempC << L" C, core " << v.gpuClockMhz << L" MHz, memory " << v.memClockMhz
                << L" MHz, fan " << v.fanRpm << L" RPM / " << v.fanPct << L"%, VRAM " << FormatNumber(v.vramUsedMb, 0) << L" / " << FormatNumber(v.vramTotalMb, 0) << L" MB\n";
            out << L"GPU power " << (v.powerW >= 0 ? FormatNumber(v.powerW, 1) + L" W" : L"not read") << L", voltage "
                << (v.voltageMv >= 0 ? FormatNumber(v.voltageMv, 0) + L" mV" : L"not read") << L"\n";
            out << L"CPU " << v.cpuUsagePct << L"% (busiest core " << v.cpuBusiestCorePct << L"%), " << v.cpuClockMhz << L" MHz, RAM "
                << FormatNumber(v.ramUsedGb, 1) << L" / " << FormatNumber(v.ramTotalGb, 1) << L" GB\n";
        }
    }
    out << L"\n== Flatline CPU use ==\n" << CpuUseReport();
    out << L"Start with Windows: " << (g_startWithWindows ? L"on" : L"off") << L"\n";
    out << L"GPU power colors: yellow " << (g_settings.powerYellowW ? std::to_wstring(g_settings.powerYellowW) + L" W" : std::wstring(L"off"))
        << L" · red " << (g_settings.powerRedW ? std::to_wstring(g_settings.powerRedW) + L" W" : std::wstring(L"off")) << L"\n";
    out << L"GPU power alert: " << (g_settings.powerAlertW ? std::to_wstring(g_settings.powerAlertW) + L" W" : std::wstring(L"off"))
        << L" · sound " << (g_settings.powerSound ? L"on" : L"off")
        << L" · lower cap " << (g_settings.powerCapGuard ? std::to_wstring(g_settings.powerCapFps) + L" FPS" : std::wstring(L"off"))
        << L" · overlay " << (g_settings.powerOverlayAlert ? L"on" : L"off") << L" after " << g_settings.powerAlertDelay << L" s"
        << L" · cap after " << g_settings.powerCapDelay << L" s"
        << L" · close game " << (g_settings.powerCloseGuard ? L"on" : L"off") << L" after " << g_settings.powerCloseDelay << L" s, countdown " << g_settings.powerCountdown << L" s"
        << L" · last " << g_power.watts << L" W" << (g_power.capPid ? L" · cap lowered" : L"") << L"\n";
    out << L"\n== Limiter ==\n" << LimiterReport();
    out << L"\n== Other overlays and frame tools ==\n"
        << (g_overlays.pid ? core::OverlayReportText(g_overlays.findings, g_overlays.modulesReadable) : std::wstring(L"Not checked: no game measured.\n"));
    if (g_overlays.pid)
        out << L"RTSS limit read: " << (g_overlays.rtssLimit < 0 ? std::wstring(L"unknown") : std::to_wstring(g_overlays.rtssLimit)) << L" · DLL load events: "
            << g_overlays.imageEvents << L" · module reads: " << g_modules.reads << L"\n";

    out << L"\n== Last verification against PresentMon ==\n";
    if (!g_verifyReport.empty()) out << g_verifyReport << L"\n";
    else {
        const auto report = NewestFile(DataFolder() / L"Verify", L".txt");
        out << (report.empty() ? L"None yet." : ReadTextFile(report) + L"(from " + report.filename().wstring() + L")") << L"\n";
    }

    out << L"\n== Settings (" << SettingsPath().wstring() << L") ==\n" << ReadTextFile(SettingsPath());
    return out.str();
}

void CopyTextToClipboard(const std::wstring& text) {
    if (!OpenClipboard(g_settingsWindow)) return;
    EmptyClipboard();
    const size_t bytes = (text.size() + 1) * sizeof(wchar_t);
    if (HGLOBAL memory = GlobalAlloc(GMEM_MOVEABLE, bytes)) {
        if (void* target = GlobalLock(memory)) {
            memcpy(target, text.c_str(), bytes);
            GlobalUnlock(memory);
            if (!SetClipboardData(CF_UNICODETEXT, memory)) GlobalFree(memory);
        } else {
            GlobalFree(memory);
        }
    }
    CloseClipboard();
}

enum ReportAction { kReportCopy = 0, kReportSave = 1, kReportBoth = 2 };

std::filesystem::path ReportFolder() {
    if (!g_settings.reportFolder.empty()) return g_settings.reportFolder;
    if (IsPortable()) return ExeFolder() / L"Reports";
    PWSTR documents = nullptr;
    std::filesystem::path folder = DataFolder();
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_Documents, 0, nullptr, &documents)) && documents) folder = std::filesystem::path(documents) / L"Flatline";
    if (documents) CoTaskMemFree(documents);
    return folder;
}

// Report files Flatline created: TXT reports in the reports folder, plus the
// ZIP exports of earlier test builds (reports folder and the old app-data folder).
std::vector<std::filesystem::path> ReportFiles() {
    std::vector<std::filesystem::path> files;
    std::error_code ec;
    for (const auto& entry : std::filesystem::directory_iterator(ReportFolder(), ec)) {
        const auto name = Lower(entry.path().filename().wstring());
        const bool report = name.rfind(L"flatline-report-", 0) == 0 || name.rfind(L"spikebuster-report-", 0) == 0;   // Before and after the rename.
        if (entry.is_regular_file(ec) && report && entry.path().extension() == L".txt") files.push_back(entry.path());
    }
    // Earlier test builds saved ZIP exports (and their working folders) here.
    for (const auto& entry : std::filesystem::directory_iterator(DataFolder() / L"Diagnostics", ec)) {
        if (Lower(entry.path().filename().wstring()).rfind(L"spikebuster-diagnostics-", 0) == 0) files.push_back(entry.path());
    }
    return files;
}

void UpdateReportControls() {
    if (g_controls.reportFolder) SetWindowTextW(g_controls.reportFolder, ReportFolder().c_str());
    if (g_controls.reportDelete) EnableWindow(g_controls.reportDelete, !ReportFiles().empty());
}

void SetReportMessage(const std::wstring& message) {
    g_reportMessage = message;
    g_reportMessageUntil = GetTickCount64() + 8000;
    SetTimer(g_settingsWindow, kReportMessageTimer, 8000, nullptr);
    UpdateLimiterUi();
}

bool WriteReportFile(const std::filesystem::path& path, const std::wstring& report) {
    std::error_code ec;
    std::filesystem::create_directories(path.parent_path(), ec);
    std::ofstream file(path, std::ios::binary | std::ios::trunc);
    if (!file) return false;
    file << "\xEF\xBB\xBF" << Utf8(report);
    return static_cast<bool>(file);
}

std::wstring ReportFileName() { return L"Flatline-report-" + FileTimeStamp() + L".txt"; }

// Asks where to save; returns an empty path when canceled.
std::filesystem::path AskReportPath() {
    const auto folder = ReportFolder();
    std::error_code ec;
    std::filesystem::create_directories(folder, ec);
    std::array<wchar_t, 32768> file{};
    const auto name = ReportFileName();
    wcsncpy_s(file.data(), file.size(), name.c_str(), _TRUNCATE);
    const std::wstring initial = folder.wstring();
    OPENFILENAMEW dialog{sizeof(dialog)};
    dialog.hwndOwner = g_settingsWindow;
    dialog.lpstrFilter = L"Text (*.txt)\0*.txt\0";
    dialog.lpstrFile = file.data();
    dialog.nMaxFile = static_cast<DWORD>(file.size());
    dialog.lpstrInitialDir = initial.c_str();
    dialog.lpstrDefExt = L"txt";
    dialog.Flags = OFN_OVERWRITEPROMPT | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
    if (!GetSaveFileNameW(&dialog)) return {};
    return file.data();
}

// interactive: the Save dialog is shown for TXT; otherwise it saves straight to the folder.
void ExportReport(int action, bool interactive) {
    const auto report = DiagnosticsReport();
    const bool copy = action == kReportCopy || action == kReportBoth;
    const bool save = action == kReportSave || action == kReportBoth;
    if (copy) CopyTextToClipboard(report);
    bool saved = false, saveFailed = false;
    if (save) {
        const auto path = interactive ? AskReportPath() : ReportFolder() / ReportFileName();
        if (!path.empty()) { saved = WriteReportFile(path, report); saveFailed = !saved; }
    }
    std::wstring message = saveFailed ? L"Couldn't save report" : saved && copy ? L"Report copied and saved" : saved ? L"Report saved" :
        copy ? L"Report copied" : L"";
    if (message.empty()) return;   // Save canceled, nothing copied.
    SetReportMessage(message);
    UpdateReportControls();
    if (!interactive) {
        MessageBeep(saveFailed ? MB_ICONWARNING : MB_OK);
        if (g_gameForeground) {
            g_overlayNotice = std::wstring(L"REPORT   ") + (saveFailed ? L"Not saved" : saved && copy ? L"Copied and saved" : saved ? L"Saved" : L"Copied");
            g_overlayNoticeUntil = GetTickCount64() + 3000;
            PositionOverlay();
        }
    }
}

// The app's button and tray item: Copy / Save… / Both, last choice as the default.
// A menu under the Export button (it follows the app's theme, unlike a task dialog).
void PromptExportReport() {
    HMENU menu = CreatePopupMenu();
    AppendMenuW(menu, MF_STRING | MF_GRAYED, 0, L"Export report");
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING, 200 + kReportCopy, L"Copy");
    AppendMenuW(menu, MF_STRING, 200 + kReportSave, L"Save");
    AppendMenuW(menu, MF_STRING, 200 + kReportBoth, L"Copy and save");
    SetMenuDefaultItem(menu, 200 + std::clamp(g_settings.reportLastChoice, 0, 2), FALSE);
    POINT point{};
    RECT button{};
    UINT flags = TPM_RETURNCMD | TPM_NONOTIFY | TPM_RIGHTBUTTON;
    if (g_controls.exportReport && IsWindowVisible(g_controls.exportReport) && GetWindowRect(g_controls.exportReport, &button)) {
        point = {button.right, button.bottom};
        flags |= TPM_RIGHTALIGN | TPM_TOPALIGN;
    } else {
        GetCursorPos(&point);
    }
    SetForegroundWindow(g_settingsWindow);
    const int pressed = static_cast<int>(TrackPopupMenu(menu, flags, point.x, point.y, 0, g_settingsWindow, nullptr));
    DestroyMenu(menu);
    PostMessageW(g_settingsWindow, WM_NULL, 0, 0);
    if (pressed < 200 || pressed > 202) return;
    g_settings.reportLastChoice = pressed - 200;
    SaveSettings();
    ExportReport(pressed - 200, true);
}

void BrowseReportFolder() {
    const HRESULT init = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
    IFileOpenDialog* dialog = nullptr;
    if (SUCCEEDED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dialog)))) {
        DWORD options = 0;
        dialog->GetOptions(&options);
        dialog->SetOptions(options | FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM);
        dialog->SetTitle(L"Reports folder");
        IShellItem* current = nullptr;
        std::error_code ec;
        std::filesystem::create_directories(ReportFolder(), ec);
        if (SUCCEEDED(SHCreateItemFromParsingName(ReportFolder().c_str(), nullptr, IID_PPV_ARGS(&current)))) { dialog->SetFolder(current); current->Release(); }
        IShellItem* item = nullptr;
        if (SUCCEEDED(dialog->Show(g_settingsWindow)) && SUCCEEDED(dialog->GetResult(&item))) {
            PWSTR path = nullptr;
            if (SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &path)) && path) {
                g_settings.reportFolder = path;
                CoTaskMemFree(path);
                SaveSettings();
                UpdateReportControls();
            }
            item->Release();
        }
        dialog->Release();
    }
    if (SUCCEEDED(init)) CoUninitialize();
}

void OpenReportFolder() {
    const auto folder = ReportFolder();
    std::error_code ec;
    std::filesystem::create_directories(folder, ec);
    ShellExecuteW(g_settingsWindow, L"open", folder.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
}

std::wstring SizeText(uintmax_t bytes) {
    if (bytes < 1024 * 1024) return std::to_wstring((bytes + 1023) / 1024) + L" KB";
    wchar_t buffer[32]{};
    swprintf_s(buffer, L"%.1f MB", static_cast<double>(bytes) / (1024.0 * 1024.0));
    return buffer;
}

void DeleteAllReports() {
    const auto files = ReportFiles();
    if (files.empty()) { UpdateReportControls(); return; }
    std::error_code ec;
    uintmax_t bytes = 0;
    for (const auto& file : files) {
        if (std::filesystem::is_directory(file, ec)) {
            for (const auto& entry : std::filesystem::recursive_directory_iterator(file, ec)) if (entry.is_regular_file(ec)) bytes += entry.file_size(ec);
        } else {
            bytes += std::filesystem::file_size(file, ec);
        }
    }
    const std::wstring question = L"Delete " + std::to_wstring(files.size()) + (files.size() == 1 ? L" report (" : L" reports (") + SizeText(bytes) + L")?";
    TASKDIALOG_BUTTON buttons[] = {{300, L"Delete"}};
    TASKDIALOGCONFIG config{sizeof(config)};
    config.hwndParent = g_settingsWindow;
    config.dwFlags = TDF_ALLOW_DIALOG_CANCELLATION | TDF_POSITION_RELATIVE_TO_WINDOW;
    config.dwCommonButtons = TDCBF_CANCEL_BUTTON;
    config.pszWindowTitle = L"Flatline";
    config.pszMainIcon = TD_WARNING_ICON;
    config.pszMainInstruction = question.c_str();
    config.pszContent = L"This can't be undone.";
    config.pButtons = buttons;
    config.cButtons = 1;
    config.nDefaultButton = IDCANCEL;
    int pressed = 0;
    if (FAILED(spikebuster::dialogs::ThemedTaskDialog(&config, &pressed, nullptr, nullptr)) || pressed != 300) return;
    for (const auto& file : files) std::filesystem::remove_all(file, ec);
    UpdateReportControls();
    SetReportMessage(L"Reports deleted");
}

// The report shortcut works anywhere; blank turns it off.
bool RegisterReportHotkey(bool showError) {
    UnregisterHotKey(g_settingsWindow, kDiagnosticsHotkeyId);
    if (Trim(g_settings.reportHotkey).empty()) return true;
    if (Lower(Trim(g_settings.reportHotkey)) == Lower(Trim(g_settings.hotkey))) {
        if (showError) spikebuster::dialogs::ThemedMessageBox(g_settingsWindow, L"That's the overlay shortcut. Pick another.", L"Flatline — Shortcut unavailable", MB_OK | MB_ICONWARNING);
        return false;
    }
    UINT modifiers = 0, virtualKey = 0;
    if (!ParseHotkey(g_settings.reportHotkey, modifiers, virtualKey) ||
        !RegisterHotKey(g_settingsWindow, kDiagnosticsHotkeyId, modifiers | MOD_NOREPEAT, virtualKey)) {
        if (showError) spikebuster::dialogs::ThemedMessageBox(g_settingsWindow,
            L"The report shortcut is invalid or already used by another application.\n\nExamples: Ctrl+Alt+D, Ctrl+Shift+F9, F11",
            L"Flatline — Shortcut unavailable", MB_OK | MB_ICONWARNING);
        return false;
    }
    return true;
}

// "Not a game" (1.21) works anywhere; blank turns it off.
bool RegisterNotGameHotkey(bool showError) {
    UnregisterHotKey(g_settingsWindow, kNotGameHotkeyId);
    if (Trim(g_settings.notGameHotkey).empty()) return true;
    const auto key = Lower(Trim(g_settings.notGameHotkey));
    if (key == Lower(Trim(g_settings.hotkey)) || key == Lower(Trim(g_settings.reportHotkey)) ||
        (kExperimentalBuild && key == Lower(Trim(g_settings.motionHotkey)))) {   // Stable has no motion clarity (2.06).
        if (showError) spikebuster::dialogs::ThemedMessageBox(g_settingsWindow, L"Another Flatline shortcut uses these keys. Pick another.", L"Flatline — Shortcut unavailable", MB_OK | MB_ICONWARNING);
        return false;
    }
    UINT modifiers = 0, virtualKey = 0;
    if (!ParseHotkey(g_settings.notGameHotkey, modifiers, virtualKey) ||
        !RegisterHotKey(g_settingsWindow, kNotGameHotkeyId, modifiers | MOD_NOREPEAT, virtualKey)) {
        if (showError) spikebuster::dialogs::ThemedMessageBox(g_settingsWindow,
            L"The Not a game shortcut is invalid or already used by another application.\n\nExamples: Ctrl+Alt+N, Ctrl+Shift+F10",
            L"Flatline — Shortcut unavailable", MB_OK | MB_ICONWARNING);
        return false;
    }
    return true;
}

// Motion clarity on and off (1.24); blank turns it off. 1.63: held only while a
// game is in front and motion clarity's setting is on (SyncGameHotkeys), so the
// keys stay free everywhere else and in the Stable build.
bool RegisterMotionHotkey(bool showError) {
    UnregisterHotKey(g_settingsWindow, kMotionHotkeyId);
    g_motionHotkeyRegistered = false;
    if (Trim(g_settings.motionHotkey).empty()) return true;
    const auto key = Lower(Trim(g_settings.motionHotkey));
    if (key == Lower(Trim(g_settings.hotkey)) || key == Lower(Trim(g_settings.reportHotkey)) || key == Lower(Trim(g_settings.notGameHotkey))) {
        if (showError) spikebuster::dialogs::ThemedMessageBox(g_settingsWindow, L"Another Flatline shortcut uses these keys. Pick another.", L"Flatline — Shortcut unavailable", MB_OK | MB_ICONWARNING);
        return false;
    }
    UINT modifiers = 0, virtualKey = 0;
    if (!ParseHotkey(g_settings.motionHotkey, modifiers, virtualKey) ||
        !RegisterHotKey(g_settingsWindow, kMotionHotkeyId, modifiers | MOD_NOREPEAT, virtualKey)) {
        if (showError) spikebuster::dialogs::ThemedMessageBox(g_settingsWindow,
            L"The motion clarity shortcut is invalid or already used by another application.\n\nExamples: Alt+M, Ctrl+Shift+F11",
            L"Flatline — Shortcut unavailable", MB_OK | MB_ICONWARNING);
        return false;
    }
    if (g_gameHotkeysHeld && MotionClarityAvailable()) g_motionHotkeyRegistered = true;
    else UnregisterHotKey(g_settingsWindow, kMotionHotkeyId);
    return true;
}

void RememberWindowPlacement(HWND window) {
    WINDOWPLACEMENT placement{sizeof(placement)};
    if (!GetWindowPlacement(window, &placement)) return;
    const RECT r = placement.rcNormalPosition;
    if (r.right <= r.left || r.bottom <= r.top) return;
    const int dpi = static_cast<int>(GetDpiForWindow(window) ? GetDpiForWindow(window) : 96);
    g_settings.windowSaved = true;
    g_settings.windowX = r.left; g_settings.windowY = r.top;
    g_settings.windowW = MulDiv(r.right - r.left, 96, dpi);
    g_settings.windowH = MulDiv(r.bottom - r.top, 96, dpi);
}

// First run: the compact default at the bottom right of the primary work area.
// Later: the saved position if it is still on a monitor. Sizes are in DIPs.
// ---------------------------------------------------------------------------
// ---------------------------------------------------------------------------
// Portable storage choice, moving the profiles, and uninstall.
//
// Everything Flatline writes outside its own folder (docs/FILES.md):
//   installed: %APPDATA%\Flatline\Profiles, %LOCALAPPDATA%\Flatline, Documents\Flatline
//   both: the "Flatline" Task Scheduler task (Start with Windows, opt-in) and the
//   Max Frame Rate it sets in NVIDIA driver profiles (recorded in driver-backup.ini).
// Uninstall removes all of it, asking about the profiles, the reports and the caps.

bool HasProfiles(const std::filesystem::path& folder) { return !core::SettingsFiles(folder).empty(); }

// Removes Flatline's files in %APPDATA%\Flatline\Profiles and, when nothing else is left, %APPDATA%\Flatline.
// --- One Flatline for each settings file (2.06) ---------------------------------------------------------------
// Two of them would write over each other's settings. A copy in another folder has its own and still runs beside this one.
const std::wstring& SettingsClaimName() {
    static const std::wstring name = [] {
        std::error_code ec;
        const auto place = IsPortable() ? ExeFolder() : UserProfilesFolder();
        const auto real = std::filesystem::weakly_canonical(place, ec);   // The same folder through a link or a short name.
        auto text = Lower((ec ? place : real).wstring());
        std::replace(text.begin(), text.end(), L'\\', L'/');   // Windows takes no backslash in these names.
        // Window property names have a length limit, so the path goes in as a number (FNV-1a).
        uint64_t hash = 14695981039346656037ull;
        for (const wchar_t c : text) hash = (hash ^ c) * 1099511628211ull;
        return L"Flatline.Settings." + std::to_wstring(hash);
    }();
    return name;
}

BOOL CALLBACK FindClaimedWindow(HWND window, LPARAM found) {
    if (!GetPropW(window, SettingsClaimName().c_str())) return TRUE;
    *reinterpret_cast<HWND*>(found) = window;
    return FALSE;
}

// False when a Flatline with these settings is already open: it comes to the front, and this one ends.
bool ClaimSettings(bool startup) {
    for (int i = 0; i < 100; ++i) {
        HANDLE claim = CreateMutexW(nullptr, FALSE, SettingsClaimName().c_str());   // Held until this Flatline ends.
        if (GetLastError() != ERROR_ALREADY_EXISTS) return true;
        if (claim) CloseHandle(claim);
        HWND open = nullptr;
        EnumWindows(FindClaimedWindow, reinterpret_cast<LPARAM>(&open));
        if (open) {
            if (startup) return false;   // Start with Windows opens no window.
            DWORD process = 0;
            GetWindowThreadProcessId(open, &process);
            AllowSetForegroundWindow(process);
            if (PostMessageW(open, kTrayMessage, 0, NIN_SELECT)) return false;
        }
        Sleep(100);   // It is closing, or still starting.
    }
    if (!startup)
        spikebuster::dialogs::ThemedMessageBox(nullptr, L"Flatline is already starting or closing. If nothing happens, end it in Task Manager and start it again.", kAppName, MB_OK | MB_ICONINFORMATION);
    return false;
}

// `keepNotes` (2.06): Flatline.ini stays, because it notes something Uninstall couldn't put back.
void RemoveSettings(const std::filesystem::path& folder, bool keepNotes) {
    auto files = core::SettingsFiles(folder);
    if (keepNotes) std::erase(files, std::filesystem::path(L"Flatline.ini"));
    core::RemoveFiles(folder, files);
}

void RemoveUserProfiles(bool keepNotes = false) {
    std::error_code ec;
    RemoveSettings(UserProfilesFolder(), keepNotes);
    std::filesystem::remove(UserProfilesFolder().parent_path(), ec);   // Only when empty.
}

// --- Portable copy: Flatline-portable.ini next to the exe ---------------------
// profiles=folder (1.16 also had profiles=user, moved into the folder by 1.18) and
// copy=none | roaming | <folder>: the optional settings copy outside the folder.
std::map<std::wstring, std::wstring> ReadPortableConfig() {
    std::map<std::wstring, std::wstring> values;
    std::wistringstream file(core::SettingsText(ReadBytes(PortableConfigPath())));
    std::wstring line;
    while (std::getline(file, line)) {
        const auto equals = line.find(L'=');
        if (line.empty() || line[0] == L';' || equals == std::wstring::npos) continue;
        values[Lower(Trim(line.substr(0, equals)))] = Trim(line.substr(equals + 1));
    }
    return values;
}

bool WritePortableConfig(const std::map<std::wstring, std::wstring>& values) {
    std::wostringstream file;
    file << L"; Flatline portable copy: everything is kept in this folder.\n"
         << L"; copy=none, roaming (AppData\\Roaming\\Flatline Settings) or a folder: where a copy of the settings is kept.\n";
    for (const auto& [key, value] : values) file << key << L"=" << value << L"\n";
    return core::WriteWholeFile(PortableConfigPath(), core::SettingsBytes(file.str()));
}

std::filesystem::path DefaultCopyFolder() { return RoamingAppData() / core::kSettingsCopyName; }

std::filesystem::path g_settingsCopy;
bool g_settingsLost = false;   // Flatline.ini was empty or missing at the start and didn't come back from the copy.
bool g_settingsCopyRead = false;

// Up to 2.03 the copy sat loose in the folder the user picked: it moves into a folder of its own there. Where that
// can't be done now (a drive that isn't connected), the next start tries again.
std::filesystem::path MovedSettingsCopy(const std::filesystem::path& saved) {
    const auto copy = core::SettingsCopyIn(saved);
    if (copy == saved) return saved;
    std::error_code ec;
    if (!std::filesystem::is_directory(saved, ec)) return copy;
    // An earlier try may have left part of the copy there, or another PC its own: only what's missing is added.
    if (!core::AddMissingSettings(saved, copy)) return copy;
    auto config = ReadPortableConfig();
    config[L"copy"] = copy.wstring();
    if (WritePortableConfig(config)) core::RemoveFiles(saved, core::SettingsFiles(saved));
    return copy;
}

// The settings copy outside the folder (portable only); empty when there is none.
std::filesystem::path SettingsCopyFolder() {
    if (!IsPortable()) return {};
    if (!g_settingsCopyRead) {
        g_settingsCopyRead = true;
        const auto config = ReadPortableConfig();
        const auto it = config.find(L"copy");
        if (it != config.end() && Lower(it->second) == L"roaming") g_settingsCopy = DefaultCopyFolder();
        else if (it != config.end() && !it->second.empty() && Lower(it->second) != L"none") g_settingsCopy = MovedSettingsCopy(it->second);
    }
    return g_settingsCopy;
}

// Mirrors Flatline.ini and the per-game profiles (nothing else in the folder) to the copy.
void MirrorSettings() {
    const auto copy = SettingsCopyFolder();
    if (copy.empty() || copy == ProfilesFolder()) return;
    if (g_settingsLost) {
        // Flatline started without its settings and couldn't read the copy then: what is in it now isn't replaced.
        std::error_code ec;
        if (!std::filesystem::is_directory(copy.parent_path(), ec) || (HasProfiles(copy) && !core::SetAsideSettings(copy))) return;
        g_settingsLost = false;
    }
    core::CopySettings(ProfilesFolder(), copy);
}

bool SetSettingsCopy(const std::filesystem::path& folder) {
    auto config = ReadPortableConfig();
    config[L"profiles"] = L"folder";
    config[L"copy"] = folder.empty() ? L"none" : folder == DefaultCopyFolder() ? L"roaming" : folder.wstring();
    if (!WritePortableConfig(config)) return false;
    g_settingsCopy = folder;
    g_settingsCopyRead = true;
    MirrorSettings();
    return true;
}

// The setup program's entry in the Apps list (another, installed Flatline shares %APPDATA%\Flatline).
bool InstalledFlatlineExists() {
    const wchar_t* key = L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\{7C3F6A52-2F4E-4C7B-9B1F-5E0A6F1D9A11}_is1";
    for (HKEY root : {HKEY_LOCAL_MACHINE, HKEY_CURRENT_USER})
        for (REGSAM view : {KEY_WOW64_64KEY, KEY_WOW64_32KEY}) {
            HKEY opened{};
            if (RegOpenKeyExW(root, key, 0, KEY_READ | view, &opened) == ERROR_SUCCESS) { RegCloseKey(opened); return true; }
        }
    return false;
}

std::wstring StorageText() {
    if (!IsPortable())
        return L"Installed copy: settings are in your Windows user folder. Uninstall asks whether to keep them.";
    std::wstring text = L"Portable copy: everything is kept in this folder.";
    const auto copy = SettingsCopyFolder();
    if (!copy.empty()) text += L"\nA copy of your settings is kept in " + copy.wstring() + L".";
    text += L"\n\nTo remove Flatline, use Uninstall instead of deleting the folder.";
    return text;
}

int SettingsCopyChoice() {
    const auto copy = SettingsCopyFolder();
    return copy.empty() ? 0 : copy == DefaultCopyFolder() ? 1 : 2;
}

bool CleanRestoredSettings(bool& leftOut);
void TellLeftOut(HWND parent) {
    spikebuster::dialogs::ThemedMessageBox(parent, L"A folder on another computer was left out of these settings, so they can't make Flatline connect there.\n\nIf it is yours, pick it again in Settings > Reports.", kAppName, MB_OK | MB_ICONINFORMATION);
}

// Asks whether to restore settings found in `from`; copies them into this copy's profiles.
bool OfferRestore(const std::filesystem::path& from, HWND parent) {
    TASKDIALOG_BUTTON buttons[] = {{IDYES, L"Restore my settings"}, {IDNO, L"Start fresh"}};
    const std::wstring content = L"An earlier Flatline left settings and per-game caps in:\n\n" + from.wstring() +
        L"\n\nStart fresh leaves them there. You can restore them later in Settings > General.";
    TASKDIALOGCONFIG config{sizeof(config)};
    config.hwndParent = parent;
    config.dwFlags = TDF_SIZE_TO_CONTENT;
    config.pszWindowTitle = L"Flatline";
    config.pszMainIcon = TD_INFORMATION_ICON;
    config.pszMainInstruction = L"Restore your earlier settings?";
    config.pszContent = content.c_str();
    config.pButtons = buttons; config.cButtons = 2; config.nDefaultButton = IDYES;
    int pressed = IDNO;
    if (FAILED(spikebuster::dialogs::ThemedTaskDialog(&config, &pressed, nullptr, nullptr)) || pressed != IDYES) return false;
    if (core::CopySettings(from, ProfilesFolder())) {
        bool leftOut = false;
        CleanRestoredSettings(leftOut);
        if (leftOut) TellLeftOut(parent);
        return true;
    }
    spikebuster::dialogs::ThemedMessageBox(parent, (L"The settings couldn't be copied. They are still in:\n\n" + from.wstring()).c_str(), kAppName, MB_OK | MB_ICONWARNING);
    return false;
}

// Start of a portable copy: move 1.16's AppData profiles into the folder, and on the
// very first start offer to restore a kept copy and ask about a settings copy.
void ChoosePortableStorage() {
    if (!IsPortable()) return;
    auto config = ReadPortableConfig();
    // find(), not config[...]: operator[] would add an empty "profiles" entry, and the
    // 1.16 check below would then take every fresh folder for one that was asked before.
    const auto profiles = config.find(L"profiles");
    if (profiles != config.end() && Lower(profiles->second) == L"user") {
        // 1.16 kept them in %APPDATA%\Flatline\Profiles: they move here, with a copy in AppData so nothing is lost.
        if (HasProfiles(FolderProfilesFolder()) || core::CopySettings(UserProfilesFolder(), FolderProfilesFolder())) {
            config[L"profiles"] = L"folder";
            config[L"copy"] = L"roaming";
            if (WritePortableConfig(config)) {
                g_profilesFolder.clear();
                g_settingsCopyRead = false;
                core::CopySettings(FolderProfilesFolder(), DefaultCopyFolder());
                if (!InstalledFlatlineExists()) RemoveUserProfiles();
            }
        }
        return;
    }
    if (config.count(L"copy")) return;   // Asked before.
    if (config.count(L"profiles") || HasProfiles(FolderProfilesFolder())) {
        // 1.16 with the settings in the folder (that start asked already): no copy until chosen in Settings.
        config[L"profiles"] = L"folder";
        config[L"copy"] = L"none";
        WritePortableConfig(config);
        return;
    }
    // Very first start.
    std::filesystem::path restored;
    for (const auto& kept : {DefaultCopyFolder(), UserProfilesFolder()})
        if (HasProfiles(kept)) { if (OfferRestore(kept, nullptr)) restored = kept; break; }
    constexpr int kNone = 100, kRoaming = 101, kFolder = 102;
    TASKDIALOG_BUTTON radios[] = {
        {kNone, L"No copy: everything stays in this folder"},
        {kRoaming, L"Keep a copy in AppData\\Roaming\\Flatline Settings (recommended)"},
        {kFolder, L"Keep a copy in a folder I choose"},
    };
    TASKDIALOG_BUTTON buttons[] = {{IDOK, L"Continue"}};
    TASKDIALOGCONFIG dialog{sizeof(dialog)};
    dialog.dwFlags = TDF_ALLOW_DIALOG_CANCELLATION | TDF_SIZE_TO_CONTENT;
    dialog.pszWindowTitle = L"Flatline";
    dialog.pszMainIcon = TD_INFORMATION_ICON;
    dialog.pszMainInstruction = L"Keep a copy of your settings outside this folder?";
    dialog.pszContent = L"A copy of your settings outside Flatline's folder survives deleting it, and the next Flatline offers to restore it.\n\nYou can change this later in Settings > General.";
    dialog.pButtons = buttons; dialog.cButtons = 1; dialog.nDefaultButton = IDOK;
    dialog.pRadioButtons = radios; dialog.cRadioButtons = 3; dialog.nDefaultRadioButton = kNone;
    int pressed = IDCANCEL, radio = kNone;
    if (FAILED(spikebuster::dialogs::ThemedTaskDialog(&dialog, &pressed, &radio, nullptr)) || pressed != IDOK) radio = kNone;
    std::filesystem::path copy;
    if (radio == kRoaming) copy = DefaultCopyFolder();
    else if (radio == kFolder) {
        copy = core::SettingsCopyIn(PickFolder(L"Where should Flatline keep a copy of your settings?"));
        if (!copy.empty() && HasProfiles(copy) && !HasProfiles(ProfilesFolder()) && OfferRestore(copy, nullptr)) restored = copy;
    }
    // Settings there that aren't the ones in use from here on (Start fresh) are kept, not written over.
    if (!copy.empty() && copy != restored && HasProfiles(copy) && !core::SetAsideSettings(copy)) {
        spikebuster::dialogs::ThemedMessageBox(nullptr, (L"Flatline couldn't move the earlier settings, so it keeps no copy for now. They are still in:\n\n" +
            copy.wstring() + L"\n\nYou can turn the copy on later in Settings > General.").c_str(), kAppName, MB_OK | MB_ICONWARNING);
        copy.clear();
    }
    SetSettingsCopy(copy);
}

// Settings > General: the settings copy list changed.
void ChangeSettingsCopy(int choice) {
    std::filesystem::path copy;
    const auto keepChoice = [] { SendMessageW(g_controls.settingsCopy, CB_SETCURSEL, static_cast<WPARAM>(SettingsCopyChoice()), 0); };
    if (choice == 1) copy = DefaultCopyFolder();
    else if (choice == 2) {
        copy = PickFolder(L"Where should Flatline keep a copy of your settings?");
        if (copy.empty()) { keepChoice(); return; }
        copy = core::SettingsCopyIn(copy);
    }
    if (!copy.empty() && copy != SettingsCopyFolder() && HasProfiles(copy) &&
        spikebuster::dialogs::ThemedMessageBox(g_settingsWindow, (L"There is already a copy of Flatline settings in:\n\n" + copy.wstring() + L"\n\nReplace it with the settings you use now?\n\n"
            L"To use the older ones instead, choose Cancel, then Restore from a folder.").c_str(), kAppName, MB_OKCANCEL | MB_ICONQUESTION) != IDOK) { keepChoice(); return; }
    SaveSettings();
    SaveGameRules();
    if (!SetSettingsCopy(copy)) spikebuster::dialogs::ThemedMessageBox(g_settingsWindow, L"Flatline couldn't save this choice in its folder.", kAppName, MB_OK | MB_ICONWARNING);
    SendMessageW(g_controls.settingsCopy, CB_SETCURSEL, static_cast<WPARAM>(SettingsCopyChoice()), 0);
    SetWindowTextW(g_controls.storageInfo, StorageText().c_str());
    LayoutSettingsControls(g_settingsWindow);
}

// 1.94: restored settings can come from someone else, so folders on another computer are left out of them
// (core/safe_paths.h), except the reports folder in use now. False when the file couldn't be written.
bool CleanRestoredSettings(bool& leftOut) {
    const auto path = SettingsPath();
    const std::string text = ReadBytes(path);
    const std::string after = core::RestoredSettings(text, g_settings.reportFolder);
    leftOut = after != text;
    SetFileAttributesW(path.c_str(), FILE_ATTRIBUTE_NORMAL);   // A read-only copy could never be saved again.
    if (text.empty()) return false;
    return !leftOut || core::WriteWholeFile(path, after);
}

// Before the settings are read. True when Flatline.ini came back from the settings copy; a second open Flatline leaves that
// to the first.
bool RecoverFromCopy(bool& leftOut) {
    const auto copy = SettingsCopyFolder();
    if (copy.empty() || copy == ProfilesFolder()) return false;
    std::error_code ec;   // A backup or antivirus program can hold the file for a moment.
    for (int i = 0; i < 20 && std::filesystem::exists(SettingsPath(), ec) && !std::ifstream(SettingsPath()).is_open(); ++i) Sleep(100);
    const bool back = g_firstCopy && core::RecoverSettings(ProfilesFolder(), copy);
    if (back) CleanRestoredSettings(leftOut);
    g_settingsLost = ReadBytes(SettingsPath()).empty() || !core::HasContent(SettingsPath());
    return back;
}

// Settings > General > Restore from a folder: copies Flatline.ini and the per-game
// profiles from a kept copy, then starts Flatline again so everything is read fresh.
void RestoreSettingsFromFolder() {
    auto folder = PickFolder(L"Pick the folder with your Flatline settings (Flatline.ini)");
    if (folder.empty()) return;
    if (HasProfiles(core::SettingsCopyIn(folder))) folder = core::SettingsCopyIn(folder);   // The folder picked for the settings copy.
    if (!HasProfiles(folder)) {
        spikebuster::dialogs::ThemedMessageBox(g_settingsWindow, L"There are no Flatline settings in that folder. Pick the folder that holds Flatline.ini.", kAppName, MB_OK | MB_ICONINFORMATION);
        return;
    }
    if (spikebuster::dialogs::ThemedMessageBox(g_settingsWindow, L"Replace your current settings and per-game caps with the ones in this folder? Flatline restarts to load them.",
                    kAppName, MB_OKCANCEL | MB_ICONQUESTION) != IDOK) return;
    g_settingsFrozen = true;   // Nothing here may write over the restored files.
    bool leftOut = false;
    if (!core::CopySettings(folder, ProfilesFolder()) || !CleanRestoredSettings(leftOut)) {
        g_settingsFrozen = false;
        SaveSettings();   // The settings in use go back over what was restored already.
        g_writtenProfiles.clear();
        SaveGameRules();
        spikebuster::dialogs::ThemedMessageBox(g_settingsWindow, L"The settings couldn't be copied.", kAppName, MB_OK | MB_ICONWARNING);
        return;
    }
    if (leftOut) TellLeftOut(g_settingsWindow);
    MirrorSettings();
    ShellExecuteW(nullptr, L"open", (ExeFolder() / L"Flatline.exe").c_str(), L"--restart", ExeFolder().c_str(), SW_SHOWNORMAL);
    DestroyWindow(g_settingsWindow);
}

// A driver backup kept with the profiles at uninstall comes back on the next start,
// so caps that were kept can still be undone later.
void AdoptKeptDriverBackup() {
    std::error_code ec;
    const auto kept = ProfilesFolder() / L"driver-backup.ini";
    if (!std::filesystem::exists(kept, ec) || std::filesystem::exists(DriverBackupPath(), ec)) return;
    std::filesystem::create_directories(DriverBackupPath().parent_path(), ec);
    std::filesystem::rename(kept, DriverBackupPath(), ec);
    if (ec) { ec.clear(); std::filesystem::copy_file(kept, DriverBackupPath(), ec); if (!ec) std::filesystem::remove(kept, ec); }
}

std::filesystem::path PickFolder(const wchar_t* title) {
    std::filesystem::path result;
    IFileOpenDialog* dialog = nullptr;
    if (FAILED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dialog))) || !dialog) return result;
    DWORD options = 0;
    dialog->GetOptions(&options);
    dialog->SetOptions(options | FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM);
    dialog->SetTitle(title);
    if (SUCCEEDED(dialog->Show(nullptr))) {
        IShellItem* item = nullptr;
        if (SUCCEEDED(dialog->GetResult(&item)) && item) {
            PWSTR path = nullptr;
            if (SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &path)) && path) { result = path; CoTaskMemFree(path); }
            item->Release();
        }
    }
    dialog->Release();
    return result;
}

std::wstring Quoted(const std::filesystem::path& path) { return L"\"" + path.wstring() + L"\""; }

// Portable: Flatline's own files can't be deleted while Flatline.exe runs, so a hidden
// cmd removes the program files and Data's a few seconds after exit. Only files Flatline ships or creates are
// named (core/own_files.h): each folder goes only when nothing else is left in it.
void ScheduleFolderRemoval(int waitSeconds = 3, const std::vector<std::wstring>& keep = {}) {
    std::array<wchar_t, MAX_PATH> system{};
    GetSystemDirectoryW(system.data(), static_cast<UINT>(system.size()));
    // Full paths, and System32 as the current folder: cmd looks there first for a program without one.
    std::wstring line = Quoted(std::filesystem::path(system.data()) / L"cmd.exe") + L" /d /c " + std::wstring(system.data()) + L"\\ping.exe -n " +
        std::to_wstring(waitSeconds + 1) + L" 127.0.0.1 >nul & " + core::RemovalCommands(ExeFolder(), system.data(), keep);
    // CREATE_NO_WINDOW only: DETACHED_PROCESS cancels it, and ping then opens a visible console.
    STARTUPINFOW startup{sizeof(startup)};
    startup.dwFlags = STARTF_USESHOWWINDOW;
    startup.wShowWindow = SW_HIDE;
    PROCESS_INFORMATION process{};
    if (CreateProcessW(nullptr, line.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, system.data(), &startup, &process)) {
        CloseHandle(process.hThread);
        CloseHandle(process.hProcess);
    }
}

// --- Start with Windows from a protected folder (1.94) --------------------------------------------------------
// The task starts Flatline.exe as administrator without asking. In a folder any program can write to, another program
// could swap the exe and get those rights, so Flatline offers to move to Program Files.

bool StartupFolderOpenToAll() { return IsPortable() && !InProgramFiles(ExeFolder()); }

// Not "Flatline": the setup program installs there, and its copy keeps settings elsewhere.
std::filesystem::path ProgramFilesFlatline() {
    const auto folder = KnownFolder(FOLDERID_ProgramFiles);
    return folder.empty() ? folder : folder / L"Flatline Portable";
}

// Copies this portable folder to Program Files, starts that copy with Start with Windows on, then removes
// Flatline's files here and closes. On any problem the new folder goes and this copy stays as it is.
bool MoveToProgramFiles(std::wstring& problem) {
    namespace fs = std::filesystem;
    const auto folder = ExeFolder(), target = ProgramFilesFlatline();
    std::error_code ec;
    if (target.empty()) { problem = L"Windows didn't say where Program Files is."; return false; }
    if (LimiterGameRunning()) { problem = L"Close your game first, then try again."; return false; }
    if (UpdateBusy()) { problem = L"Flatline is checking for or installing an update. Try again when it's done."; return false; }
    if (fs::exists(target, ec) && !(fs::is_directory(target, ec) && fs::is_empty(target, ec))) {
        problem = L"There is already a Flatline folder there:\n" + target.wstring() + L"\n\nIf you don't need it, uninstall that copy or delete the folder, then try again.";
        return false;
    }
    std::vector<fs::path> files;   // Relative to the folder: only Flatline's own go along.
    for (const wchar_t* file : core::kProgramFiles) if (fs::exists(folder / file, ec)) files.emplace_back(file);
    const size_t programFiles = files.size();
    // A reports folder picked inside this one's folders moves along; anywhere else it stays where it is.
    for (const auto& report : ReportFiles())
        if (core::PathInside(folder.wstring(), report.wstring()) && report.parent_path() != DataFolder() / L"Diagnostics") files.push_back(report.lexically_relative(folder));
    const std::wstring reportsBefore = g_settings.reportFolder;
    for (const wchar_t* sub : {L"Profiles", L"Data", L"Reports"}) {
        const std::wstring from = (folder / sub).wstring();
        if (Lower(reportsBefore) == Lower(from) || core::PathInside(from, reportsBefore))
            g_settings.reportFolder = (target / sub).wstring() + reportsBefore.substr(from.size());
    }
    SaveSettings();
    SaveGameRules();
    g_settingsFrozen = true;   // The new copy has them from here on.
    bool ok = (fs::create_directories(target, ec), !ec) && fs::exists(folder / L"Flatline.exe", ec) && fs::exists(folder / L"FlatlinePacer.dll", ec);
    core::ClearUpdateFolder(DataFolder());   // Leftovers of an earlier update.
    // Links are refused: one could lead back to a folder any program can write to. Copies (not moves), so the new files
    // get the permissions of the new folder.
    for (const wchar_t* sub : {L"Profiles", L"Data"}) {
        const auto type = fs::symlink_status(folder / sub, ec).type();
        if (type != fs::file_type::directory && type != fs::file_type::not_found) ok = false;
        for (const auto& file : sub[0] == L'P' ? core::SettingsFiles(folder / sub) : core::DataFiles(folder / sub)) files.push_back(fs::path(sub) / file);
    }
    ok = ok && core::CopyFiles(folder, target, files, true);
    if (ok) {
        // It waits for this copy to close (--restart). Still running after a moment: Windows accepted it. CreateProcess,
        // so a mark left by the download doesn't make Windows ask about the same exe again.
        std::wstring line = Quoted(target / L"Flatline.exe") + L" --restart --start-with-windows";
        STARTUPINFOW startup{sizeof(startup)};
        PROCESS_INFORMATION process{};
        ok = CreateProcessW(nullptr, line.data(), nullptr, nullptr, FALSE, 0, nullptr, target.c_str(), &startup, &process) &&
             WaitForSingleObject(process.hProcess, 1500) == WAIT_TIMEOUT;
        if (process.hThread) CloseHandle(process.hThread);
        if (process.hProcess) CloseHandle(process.hProcess);
    }
    if (!ok) {
        fs::remove_all(target, ec);
        g_settingsFrozen = false;
        g_settings.reportFolder = reportsBefore;
        SaveSettings();
        problem = L"Flatline couldn't copy itself to Program Files. Nothing was changed.";
        return false;
    }
    // Settings and reports go now; the program files and Data once this copy has closed.
    files.erase(files.begin(), files.begin() + static_cast<std::ptrdiff_t>(programFiles));
    std::erase_if(files, [](const fs::path& file) { return *file.begin() == L"Data"; });
    core::RemoveFiles(folder, files);
    ScheduleFolderRemoval(10);
    DestroyWindow(g_settingsWindow);
    return true;
}

// Asks where Start with Windows should run from. alreadyOn: it is on since before 1.94. True when Flatline is moving.
bool AskStartupPlace(bool alreadyOn) {
    constexpr int kMove = 100, kStay = 101;
    const std::wstring target = ProgramFilesFlatline().wstring();
    const std::wstring content = L"Flatline starts as administrator without asking, so any program here could replace Flatline.exe and get those rights. Program Files is protected from that.\n\nFlatline would move to " + target + L" and restart. Old shortcuts stop working.";
    TASKDIALOG_BUTTON buttons[] = {{kMove, alreadyOn ? L"Move Flatline (recommended)" : L"Move Flatline and turn it on (recommended)"},
                                   {kStay, alreadyOn ? L"Leave it here" : L"Turn it on without moving"}};
    TASKDIALOGCONFIG config{sizeof(config)};
    config.hwndParent = g_settingsWindow;
    config.dwFlags = TDF_SIZE_TO_CONTENT | TDF_USE_COMMAND_LINKS | TDF_ALLOW_DIALOG_CANCELLATION | TDF_POSITION_RELATIVE_TO_WINDOW;
    if (!alreadyOn) config.dwCommonButtons = TDCBF_CANCEL_BUTTON;
    config.pszWindowTitle = L"Start with Windows";
    config.pszMainIcon = TD_INFORMATION_ICON;
    config.pszMainInstruction = L"Move Flatline to Program Files?";
    config.pszContent = content.c_str();
    config.pButtons = buttons; config.cButtons = 2; config.nDefaultButton = kMove;
    int pressed = IDCANCEL;
    if (FAILED(spikebuster::dialogs::ThemedTaskDialog(&config, &pressed, nullptr, nullptr))) return false;
    if (pressed == kMove) {
        std::wstring problem;
        if (MoveToProgramFiles(problem)) return true;
        spikebuster::dialogs::ThemedMessageBox(g_settingsWindow, problem.c_str(), L"Start with Windows", MB_OK | MB_ICONWARNING);
    } else if (pressed == kStay && !alreadyOn) {
        g_settings.startupMoveAsked = true;
        SaveSettings();
        if (!SetStartWithWindows(true)) StartupTaskRefused();
    }
    return false;
}

// Start with Windows turned on before 1.94 from an open folder: asked once, when the window opens.
void OfferStartupMove() {
    if (g_settings.startupMoveAsked || !g_startWithWindows || !StartupFolderOpenToAll() || LimiterGameRunning()) return;
    g_settings.startupMoveAsked = true;
    SaveSettings();
    AskStartupPlace(true);
}

// Flatline.exe --uninstall [--from-setup] [--silent]
// From setup: the setup's uninstaller runs it before it removes the program files.
// Portable: Settings > General > Uninstall runs it after closing Flatline.
// Choices: Uninstall and keep my settings, Uninstall and delete everything, Cancel.
int RunUninstall(bool fromSetup, bool silent) {
    flatline::gamestart::StopLeftover();   // Windows' game start watch (1.25), if a crash left it on.
    // Wait for the Flatline that started this to close (its settings are saved on exit).
    for (int i = 0; i < 100; ++i) {
        HANDLE running = OpenMutexW(SYNCHRONIZE, FALSE, L"FlatlineAppMutex");
        if (!running) break;
        CloseHandle(running);
        Sleep(100);
    }
    const HRESULT com = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
    const bool portable = IsPortable() && !fromSetup;
    LoadSettings();
    const auto profiles = ProfilesFolder();
    const bool haveProfiles = HasProfiles(profiles);
    const auto settingsCopy = SettingsCopyFolder();
    nv::SetBackupFile(DriverBackupPath());
    const auto capped = nv::BackedUpGames();
    vrr::SetBackupFile(GsyncBackupPath());
    const bool gsyncChanged = vrr::HasBackup();
    flatline::othergpu::SetBackupFile(AmdBackupPath());
    std::vector<std::filesystem::path> reports;
    for (const auto& file : ReportFiles()) if (file.parent_path() != DataFolder() / L"Diagnostics") reports.push_back(file);

    enum { kKeep = 200, kDelete = 201, kRemoveCaps = 500, kKeepCaps = 501 };
    int choice = kKeep;          // Silent (setup /SILENT): keep the settings and the caps.
    BOOL pickFolder = FALSE;
    bool removeCaps = false;
    // Where kept settings go: the settings copy if there is one, else AppData\Roaming\Flatline Settings.
    // The installed copy's settings already live outside its folder and simply stay.
    std::filesystem::path keepAt = portable ? (settingsCopy.empty() ? DefaultCopyFolder() : settingsCopy) : profiles;
    const bool startupTask = StartupTaskIsOurs();
    if (!silent) {
        std::wstring removed = L"This removes:\n- Flatline, its logs and its Verify captures";
        if (startupTask) removed += L"\n- The Start with Windows task";
        if (gsyncChanged) removed += L"\n- Flatline's G-SYNC driver changes (put back as before)";
        if (HasExperimentalChanges()) removed += L"\n- Experimental changes: blocked overlays, stopped background apps and AMD driver settings (put back as before)";
        if (nv::PresentMethodChanged()) removed += L"\n- Flatline's change to the Vulkan/OpenGL present method (put back as before)";
        const std::wstring keepText = L"Uninstall and keep my settings\nSettings and per-game caps stay in " + keepAt.wstring()
            + (reports.empty() ? L"." : L". Saved reports are kept.");
        std::wstring deleteText = L"Uninstall and delete everything\nAlso deletes your settings and per-game caps";
        if (portable && !settingsCopy.empty()) deleteText += L", the settings copy";
        if (!reports.empty()) deleteText += L" and " + std::to_wstring(reports.size()) + (reports.size() == 1 ? L" saved report" : L" saved reports");
        deleteText += L".";
        TASKDIALOG_BUTTON buttons[] = {{kKeep, keepText.c_str()}, {kDelete, deleteText.c_str()}};
        TASKDIALOGCONFIG config{sizeof(config)};
        config.dwFlags = TDF_SIZE_TO_CONTENT | TDF_USE_COMMAND_LINKS | TDF_ALLOW_DIALOG_CANCELLATION;
        config.dwCommonButtons = TDCBF_CANCEL_BUTTON;
        config.pszWindowTitle = L"Uninstall Flatline";
        config.pszMainIcon = TD_WARNING_ICON;
        config.pszMainInstruction = L"Uninstall Flatline?";
        config.pszContent = removed.c_str();
        config.pButtons = buttons; config.cButtons = 2; config.nDefaultButton = IDCANCEL;
        if (portable && haveProfiles) config.pszVerificationText = L"Keep my settings in another folder";
        int pressed = IDCANCEL;
        if (FAILED(spikebuster::dialogs::ThemedTaskDialog(&config, &pressed, nullptr, &pickFolder)) || (pressed != kKeep && pressed != kDelete)) {
            if (fromSetup) { if (SUCCEEDED(com)) CoUninitialize(); return 1; }
            if (wcsstr(GetCommandLineW(), L"--relaunch")) ShellExecuteW(nullptr, L"open", (ExeFolder() / L"Flatline.exe").c_str(), nullptr, nullptr, SW_SHOWNORMAL);
            if (SUCCEEDED(com)) CoUninitialize();
            return 1;
        }
        choice = pressed;
        if (choice == kKeep && pickFolder) {
            const auto picked = PickFolder(L"Where should Flatline keep your settings?");
            if (!picked.empty()) keepAt = core::SettingsCopyIn(picked);
        }
        // Per-game caps are visible in the NVIDIA app: ask before removing them.
        if (!capped.empty()) {
            std::wstring names;
            for (size_t i = 0; i < capped.size() && i < 8; ++i) names += (i ? L", " : L"") + capped[i];
            if (capped.size() > 8) names += L" and " + std::to_wstring(capped.size() - 8) + L" more";
            const std::wstring capsText = L"Flatline set a driver frame-rate cap for " + std::to_wstring(capped.size())
                + (capped.size() == 1 ? L" game: " : L" games: ") + names + L".\n\n"
                + L"- Remove puts each game back exactly as it was before Flatline.\n"
                + L"- Keep leaves the caps working; change them later in the NVIDIA app"
                + (choice == kDelete ? L"." : L" or with the next Flatline.");
            TASKDIALOG_BUTTON capButtons[] = {{kRemoveCaps, L"Remove the caps"}, {kKeepCaps, L"Keep the caps"}};
            TASKDIALOGCONFIG caps{sizeof(caps)};
            caps.dwFlags = TDF_SIZE_TO_CONTENT;
            caps.pszWindowTitle = L"Uninstall Flatline";
            caps.pszMainIcon = TD_INFORMATION_ICON;
            caps.pszMainInstruction = L"Remove the frame-rate caps Flatline set?";
            caps.pszContent = capsText.c_str();
            caps.pButtons = capButtons; caps.cButtons = 2; caps.nDefaultButton = kRemoveCaps;
            int capPressed = kKeepCaps;
            if (SUCCEEDED(spikebuster::dialogs::ThemedTaskDialog(&caps, &capPressed, nullptr, nullptr))) removeCaps = capPressed == kRemoveCaps;
        }
    }

    std::wstring problems;
    std::error_code ec;
    // 2.06: the old values of what couldn't be put back. These files stay, or nobody could put it back later.
    std::vector<std::wstring> needed;
    // Start with Windows.
    if (startupTask && !SetStartWithWindows(false)) problems += L"The Start with Windows task could not be removed (Task Scheduler, task \"Flatline\").\n";
    // Driver caps.
    if (removeCaps) {
        std::wstring error;
        nv::RestoreAllNow(error);
        if (!error.empty()) problems += error + L"\n";
        if (!nv::BackedUpGames().empty()) needed.push_back(DriverBackupPath().filename().wstring());
    }
    const bool capsLeft = !nv::BackedUpGames().empty();
    // G-SYNC driver values: always put back as they were (a system change Flatline made).
    bool gsyncRestored = false;
    if (gsyncChanged) {
        std::wstring error;
        gsyncRestored = vrr::RestoreBackup(error);
        if (!gsyncRestored) { problems += error + L"\n"; needed.push_back(GsyncBackupPath().filename().wstring()); }
    }
    // Fixed refresh for apps (1.38): also a system change, always undone.
    int fixedApps = 0;
    {
        std::wstring error;
        fixedApps = nv::RestoreFixedRefreshNow(error);
        if (!error.empty()) { problems += error + L"\n"; needed.push_back(L"fixed-refresh-backup.ini"); }
    }
    // Experimental features (1.48): blocked overlays and stopped apps, always put back.
    std::wstring experimentalUndone;
    if (HasExperimentalChanges()) {
        std::wstring error;
        if (!RevertExperimentalFeatures(experimentalUndone, error)) problems += error + L"\n";
        if (flatline::othergpu::HasBackup()) needed.push_back(AmdBackupPath().filename().wstring());
    }
    // Vulkan/OpenGL present method (1.53): a system change, always put back.
    bool presentRestored = false;
    if (nv::PresentMethodChanged()) {
        std::wstring error;
        presentRestored = nv::RestorePresentMethodNow(error);
        if (!presentRestored) { problems += error + L"\n"; needed.push_back(L"present-method-backup.ini"); }
    }
    // Blocked overlays and stopped apps are noted in Flatline.ini itself.
    const bool keepNotes = choice == kDelete && (!ExpValue(kExpOverlayFiles).empty() || !ExpValue(kExpBgAppsNote).empty());
    if (!needed.empty() || keepNotes) {
        problems += L"To try again, put Flatline back where it was and uninstall it once more. It needs what is left in ";
        if (!needed.empty()) problems += DataFolder().wstring() + (keepNotes ? L" and " : L"");
        problems += (keepNotes ? profiles.wstring() : std::wstring()) + L", so don't delete that.\n";
    }
    // Settings.
    std::filesystem::path keptAt;
    bool folderProfilesSafe = true;   // False when keeping failed: the portable Profiles folder then stays.
    if (choice == kKeep && haveProfiles) {
        if (keepAt == profiles || core::CopySettings(profiles, keepAt)) {
            keptAt = keepAt;
            if (capsLeft) std::filesystem::copy_file(DriverBackupPath(), keptAt / L"driver-backup.ini", std::filesystem::copy_options::overwrite_existing, ec);
        } else {
            problems += L"The settings could not be copied to " + keepAt.wstring() + L", so they stay in " + profiles.wstring() + L".\n";
            keptAt = profiles;
            folderProfilesSafe = false;
        }
    }
    if (choice == kDelete) {
        if (!portable) RemoveUserProfiles(keepNotes);
        // The settings copy: only Flatline's own files, then the folder if it is empty.
        for (const auto& copy : {settingsCopy, DefaultCopyFolder()}) {
            if (!copy.empty()) core::RemoveSettingsCopy(copy);
        }
        // Reports: only Flatline's own files; the folder goes when it is empty.
        for (const auto& file : reports) std::filesystem::remove(file, ec);
        if (g_settings.reportFolder.empty() && std::filesystem::is_empty(ReportFolder(), ec)) std::filesystem::remove(ReportFolder(), ec);
    }
    // Logs, backups, Verify captures (portable: after the last dialog).
    if (!portable) {
        core::RemoveData(LocalAppData() / L"Flatline", needed);
        std::filesystem::remove_all(LocalAppData() / L"SpikeBuster", ec);   // Before the rename.
    }

    if (!silent && (portable || !problems.empty())) {
        std::wstring summary;
        auto line = [&](const std::wstring& text) { summary += (summary.empty() ? L"- " : L"\n- ") + text; };
        if (portable) line(L"Flatline is removed from this folder.");
        if (!keptAt.empty()) line(L"Your settings are in " + keptAt.wstring() + L".");
        else if (choice == kDelete) line(L"Your settings and saved reports were deleted.");
        if (capsLeft) line(L"The NVIDIA driver caps were kept.");
        if (gsyncRestored) line(L"G-SYNC driver settings are back as they were. Restart Windows to apply them.");
        if (!experimentalUndone.empty()) line(L"What the experimental features changed is back as it was.");
        if (presentRestored) line(L"The Vulkan/OpenGL present method is back as it was.");
        if (fixedApps > 0) line(fixedApps == 1 ? std::wstring(L"G-SYNC is back on for the app you fixed for flicker.")
                                               : L"G-SYNC is back on for the " + std::to_wstring(fixedApps) + L" apps you fixed for flicker.");
        if (portable && choice == kKeep && !reports.empty() && ReportFolder() == ExeFolder() / L"Reports")
            line(L"Your reports stay in " + ReportFolder().wstring() + L".");
        if (portable) line(L"If a game that used Flatline's limiter is still open, close it, then delete " +
            std::wstring(needed.empty() && !keepNotes ? L"anything left in the folder." : L"the program files left in the folder."));
        if (!problems.empty()) {
            std::wstring list;
            size_t start = 0;
            while (start < problems.size()) {
                const size_t end = problems.find(L'\n', start);
                const std::wstring item = problems.substr(start, end == std::wstring::npos ? std::wstring::npos : end - start);
                if (!item.empty()) list += L"\n- " + item;
                start = end == std::wstring::npos ? problems.size() : end + 1;
            }
            summary += L"\n\nNot finished:" + list;
        }
        TASKDIALOGCONFIG done{sizeof(done)};
        done.dwFlags = TDF_ALLOW_DIALOG_CANCELLATION | TDF_SIZE_TO_CONTENT;
        done.dwCommonButtons = TDCBF_OK_BUTTON;
        done.pszWindowTitle = L"Uninstall Flatline";
        done.pszMainIcon = problems.empty() ? TD_INFORMATION_ICON : TD_WARNING_ICON;
        done.pszMainInstruction = problems.empty() ? L"Flatline is uninstalled" : L"Flatline is uninstalled, with problems";
        done.pszContent = summary.c_str();
        spikebuster::dialogs::ThemedTaskDialog(&done, nullptr, nullptr, nullptr);
    }
    if (portable) {
        if (folderProfilesSafe) RemoveSettings(FolderProfilesFolder(), keepNotes);
        ScheduleFolderRemoval(3, needed);
    }
    if (SUCCEEDED(com)) CoUninitialize();
    return 0;
}

// Settings > General > Uninstall.
void StartUninstall() {
    if (IsPortable()) {
        ShellExecuteW(nullptr, L"open", (ExeFolder() / L"Flatline.exe").c_str(), L"--uninstall --relaunch", ExeFolder().c_str(), SW_SHOWNORMAL);
    } else {
        ShellExecuteW(nullptr, L"open", (ExeFolder() / L"unins000.exe").c_str(), nullptr, ExeFolder().c_str(), SW_SHOWNORMAL);
    }
    DestroyWindow(g_settingsWindow);   // Saves the settings and exits, so the uninstaller finds Flatline closed.
}

// Flatline.exe --osd-preview <folder>: draws the overlay with sample readings in
// each style at 100% and 300% and saves the pictures as BMP over a game-like
// backdrop, plus the Overlay tab. CI runs it so every build has pictures to review.
// ---------------------------------------------------------------------------
bool SaveBmp(const std::filesystem::path& path, int w, int h, const std::vector<uint32_t>& rgb) {
    const int stride = (w * 3 + 3) & ~3;
    BITMAPFILEHEADER file{};
    BITMAPINFOHEADER info{};
    info.biSize = sizeof(info); info.biWidth = w; info.biHeight = h; info.biPlanes = 1; info.biBitCount = 24; info.biCompression = BI_RGB;
    info.biSizeImage = static_cast<DWORD>(stride * h);
    file.bfType = 0x4D42;
    file.bfOffBits = sizeof(file) + sizeof(info);
    file.bfSize = file.bfOffBits + info.biSizeImage;
    std::ofstream out(path, std::ios::binary);
    if (!out) return false;
    out.write(reinterpret_cast<const char*>(&file), sizeof(file));
    out.write(reinterpret_cast<const char*>(&info), sizeof(info));
    std::vector<char> line(static_cast<size_t>(stride), 0);
    for (int y = h - 1; y >= 0; --y) {
        for (int x = 0; x < w; ++x) {
            const uint32_t p = rgb[static_cast<size_t>(y) * w + x];
            line[static_cast<size_t>(x) * 3] = static_cast<char>(p & 0xFF);
            line[static_cast<size_t>(x) * 3 + 1] = static_cast<char>((p >> 8) & 0xFF);
            line[static_cast<size_t>(x) * 3 + 2] = static_cast<char>((p >> 16) & 0xFF);
        }
        out.write(line.data(), stride);
    }
    return static_cast<bool>(out);
}

// The overlay as drawn, over a teal-to-amber backdrop with a bright band (text over
// bright scenes must still read).
void SaveOverlayPreview(const std::filesystem::path& path) {
    const auto& c = g_osdCanvas;
    if (!c.pixel || c.w <= 0 || c.h <= 0) return;
    const int margin = std::max(8, c.w / 12);
    const int w = c.w + margin * 2, h = c.h + margin * 2;
    std::vector<uint32_t> out(static_cast<size_t>(w) * h);
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x) {
            const double t = static_cast<double>(x) / w;
            int r = static_cast<int>(20 + 120 * t), g = static_cast<int>(70 + 40 * t), b = static_cast<int>(72 - 40 * t);
            if (y > h * 2 / 5 && y < h * 3 / 5) { r = 205; g = 210; b = 200; }   // Bright band.
            out[static_cast<size_t>(y) * w + x] = (static_cast<uint32_t>(r) << 16) | (static_cast<uint32_t>(g) << 8) | static_cast<uint32_t>(b);
        }
    for (int y = 0; y < c.h; ++y)
        for (int x = 0; x < c.w; ++x) {
            const uint32_t p = c.pixel[static_cast<size_t>(y) * c.w + x];
            const unsigned a = p >> 24;
            uint32_t& d = out[static_cast<size_t>(y + margin) * w + x + margin];
            auto ch = [&](int shift) { return std::min(255u, ((p >> shift) & 0xFFu) + ((d >> shift) & 0xFFu) * (255u - a) / 255u); };
            d = (ch(16) << 16) | (ch(8) << 8) | ch(0);
        }
    SaveBmp(path, w, h, out);
}

// --osd-preview (1.35): resize the window in big steps on every tab, then compare
// what is on screen with a full repaint. Any difference is a stale picture left
// behind by the move (the "Not a ga◖●" header EeK saw). Results in resize-check.txt.
// --osd-preview (1.78): a message alone on the overlay shows whole (nothing cut
// to "…"), in both designs, at 100% and 300%, also as narrow as over a small
// overlay. Results in notice-check.txt.
void NoticeAloneCheck(const std::wstring& folder) {
    std::wofstream log(std::filesystem::path(folder) / L"notice-check.txt");
    const std::wstring text = MotionStrobeNotice(core::MotionMode::CrtBeam) + core::kMotionRestartNotice + L" Ctrl+Shift+F10 turns it off.";
    HDC screen = GetDC(nullptr);
    HDC dc = CreateCompatibleDC(screen);
    int misses = 0;
    for (const UINT dpi : {96u, 288u})
        for (const int layout : {0, 1, 2, 3}) {
            const bool tiles = (layout & 1) != 0, narrow = (layout & 2) != 0;
            EnsureOverlayFonts(dpi);
            OsdMetrics m;
            FillOsdMetrics(m, dc, dpi, 110, 50);   // 11 pt at 50%: a small overlay.
            std::vector<OsdDraw> draws;
            const auto blocks = OsdNoticeOnly(text);
            const int minW = narrow ? 16 * m.em : OsdNoticeMinWidth(m, text);
            if (tiles) LayoutOsdTiles(m, draws, blocks, minW);
            else LayoutOsd(m, draws, blocks, false, minW);
            std::wstring shown;
            for (const auto& d : draws) if (d.kind == OsdDraw::Text) shown += d.text + L" ";
            const size_t dots = shown.find(L'…');
            if (dots != std::wstring::npos) shown.replace(dots, 1, L"[cut]");   // The log takes plain letters only: it stopped at "…".
            const bool whole = dots == std::wstring::npos && shown.find(L"turns it off.") != std::wstring::npos;
            if (!whole) ++misses;
            log << (tiles ? L"tiles" : L"classic") << (narrow ? L", narrow" : L"") << L" at " << dpi * 100 / 96 << L"%: " << (whole ? L"whole" : L"cut") << L": " << shown << L"\n";
        }
    DeleteDC(dc);
    ReleaseDC(nullptr, screen);
    log << (misses ? L"FAILED\n" : L"PASSED\n");
}

void HandleWaitingMessages(int most = 50) {
    MSG message{};
    for (int i = 0; i < most && PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE); ++i) { TranslateMessage(&message); DispatchMessageW(&message); }
}

// The w x h pixels draw(dc, screen) puts in dc; empty when there is no bitmap.
template <typename F> std::vector<uint32_t> DrawnPixels(int w, int h, F draw) {
    std::vector<uint32_t> rgb;
    HDC screen = GetDC(nullptr);
    HDC dc = CreateCompatibleDC(screen);
    BITMAPINFO info{};
    info.bmiHeader.biSize = sizeof(info.bmiHeader); info.bmiHeader.biWidth = w; info.bmiHeader.biHeight = -h;
    info.bmiHeader.biPlanes = 1; info.bmiHeader.biBitCount = 32; info.bmiHeader.biCompression = BI_RGB;
    void* bits = nullptr;
    HBITMAP bitmap = CreateDIBSection(screen, &info, DIB_RGB_COLORS, &bits, nullptr, 0);
    if (bitmap && bits) {
        HGDIOBJ old = SelectObject(dc, bitmap);
        draw(dc, screen);
        SelectObject(dc, old);
        rgb.assign(static_cast<const uint32_t*>(bits), static_cast<const uint32_t*>(bits) + static_cast<size_t>(w) * h);
    }
    if (bitmap) DeleteObject(bitmap);
    DeleteDC(dc);
    ReleaseDC(nullptr, screen);
    return rgb;
}

void SaveWindowPicture(HWND window, const std::filesystem::path& file) {
    RedrawWindow(window, nullptr, nullptr, RDW_INVALIDATE | RDW_ALLCHILDREN | RDW_UPDATENOW | RDW_ERASE);
    HandleWaitingMessages();
    RECT r{}; GetWindowRect(window, &r);
    const int w = r.right - r.left, h = r.bottom - r.top;
    const auto rgb = DrawnPixels(w, h, [&](HDC dc, HDC) { PrintWindow(window, dc, PW_RENDERFULLCONTENT); });
    if (!rgb.empty()) SaveBmp(file, w, h, rgb);
}

void ResizeRepaintCheck(const std::wstring& folder, DWORD style) {
    std::wofstream log(std::filesystem::path(folder) / L"resize-check.txt");
    auto pump = [] {
        HandleWaitingMessages(200);
        DwmFlush();
        Sleep(60);
        HandleWaitingMessages(200);
        DwmFlush();
    };
    // What the screen shows of the window's client area.
    auto grab = [](HWND window, int& w, int& h) {
        RECT client{}; GetClientRect(window, &client);
        POINT origin{0, 0}; ClientToScreen(window, &origin);
        w = client.right; h = client.bottom;
        if (w <= 0 || h <= 0) return std::vector<uint32_t>{};
        return DrawnPixels(w, h, [&](HDC dc, HDC screen) { BitBlt(dc, 0, 0, w, h, screen, origin.x, origin.y, SRCCOPY); });
    };
    const int dpi = static_cast<int>(MonitorDpi(MonitorFromPoint({0, 0}, MONITOR_DEFAULTTOPRIMARY)));
    RECT box{0, 0, MulDiv(640, dpi, 96), MulDiv(560, dpi, 96)};
    AdjustWindowRectExForDpi(&box, style, FALSE, WS_EX_APPWINDOW, static_cast<UINT>(dpi));
    const int wide = box.right - box.left, tall = box.bottom - box.top;
    int failures = 0;
    struct Case { const wchar_t* name; int tab; bool shrink; };
    for (const Case& test : {Case{L"overview-shrink", kOverviewTab, true}, Case{L"overview-grow", kOverviewTab, false},
                             Case{L"overlay-shrink", kOverlayTab, true}, Case{L"settings-shrink", kSettingsTab, true},
                             Case{L"analyzer-shrink", kAnalyzerTab, true}, Case{L"gsync-shrink", kGsyncTab, true}}) {
        g_activeTab = test.tab;
        g_settings.windowSaved = false;
        if (test.tab == kSettingsTab) { g_sectionOpen = {}; g_sectionOpen[0] = true; }
        HWND window = CreateWindowExW(WS_EX_APPWINDOW, L"Flatline.Settings", FLATLINE_TITLE_W, style, 0, 0,
            test.shrink ? wide : 10, tall, nullptr, nullptr, g_instance, nullptr);
        if (!window) { log << test.name << L": no window\n"; ++failures; continue; }
        SetWindowPos(window, HWND_TOPMOST, 0, 0, test.shrink ? wide : 10, tall, SWP_SHOWWINDOW);
        ApplyDarkMode();
        ShowActiveTab();
        RedrawWindow(window, nullptr, nullptr, RDW_INVALIDATE | RDW_ALLCHILDREN | RDW_UPDATENOW | RDW_ERASE);
        pump();
        // Window width in steps of 48 DIP (a quick drag), each step painted before the next.
        RECT now{}; GetWindowRect(window, &now);
        const int step = MulDiv(48, dpi, 96);
        int width = now.right - now.left;
        for (int i = 0; i < 12; ++i) {
            width = test.shrink ? width - step : width + step;
            SetWindowPos(window, nullptr, 0, 0, width, tall, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
            pump();
            GetWindowRect(window, &now);
            width = now.right - now.left;   // Held at the minimum or maximum width.
        }
        int w = 0, h = 0, w2 = 0, h2 = 0;
        const auto seen = grab(window, w, h);
        RedrawWindow(window, nullptr, nullptr, RDW_INVALIDATE | RDW_ALLCHILDREN | RDW_UPDATENOW | RDW_ERASE);
        pump();
        const auto fresh = grab(window, w2, h2);
        size_t stale = 0;
        std::vector<uint32_t> marked = fresh;
        if (seen.size() == fresh.size())
            for (size_t i = 0; i < seen.size(); ++i)
                if ((seen[i] & 0xFFFFFF) != (fresh[i] & 0xFFFFFF)) { ++stale; marked[i] = 0xFF00FF; }
        const bool ok = seen.size() == fresh.size() && stale == 0;
        if (!ok) ++failures;
        log << test.name << L": " << (ok ? L"clean" : L"STALE") << L", " << stale << L" stale pixels, client " << w << L"x" << h << L"\n";
        if (!seen.empty()) SaveBmp(std::filesystem::path(folder) / (std::wstring(L"resize-") + test.name + L"-seen.bmp"), w, h, seen);
        if (!ok && !marked.empty()) SaveBmp(std::filesystem::path(folder) / (std::wstring(L"resize-") + test.name + L"-diff.bmp"), w2, h2, marked);
        DestroyWindow(window);
        pump();
    }
    log << (failures ? L"FAILED: " : L"PASSED: ") << failures << L" case(s) with stale pictures\n";
    g_activeTab = kOverviewTab;
    g_sectionOpen = {};
}

void FillPreviewData() {
    g_osdPreviewMode = true;
    g_monitoring = true;
    g_gameForeground = true;
    g_settings.overlayShown = true;
    g_settings.oledShift = false;
    g_snapshot = {};
    g_snapshot.valid = true;
    g_snapshot.processId = 4242;
    g_snapshot.processName = L"Cyberpunk2077.exe";
    g_snapshot.mode = WindowMode::Borderless;
    g_snapshot.displayWidth = 3840; g_snapshot.displayHeight = 2160;
    g_snapshot.clientWidth = 3840; g_snapshot.clientHeight = 2160;
    g_snapshot.refreshNumerator = 144; g_snapshot.refreshDenominator = 1;
    g_snapshot.presentationModel = L"Hardware Composed: Independent Flip";
    // The longest Upscaler line (1.23): DLSS the driver supplies, with RR and frame generation.
    g_snapshot.upscaler = L"DLSS 310.4.0 (driver)"; g_snapshot.upscalerMode = L"RR + FG";
    g_snapshot.upscalerQuality = L"Quality"; g_snapshot.upscalerPreset = L"SR\u00A0K \u00B7 RR\u00A0E \u00B7 FG\u00A0B";
    g_snapshot.monitor = MonitorFromPoint({0, 0}, MONITOR_DEFAULTTOPRIMARY);
    g_sessionPid = 4242;
    g_liveStats = {};
    g_liveStats.frames = 1380; g_liveStats.presentIntervals = 1379; g_liveStats.low1Fps = 131; g_liveStats.p50FrameTimeMs = 7.25;
    g_liveStats.rated = 1379; g_liveStats.flatnessPct = 97; g_liveStats.displayIntervals = 1379; g_liveStats.flickerRisk = core::FlickerRisk::Low;
    g_fastStats = g_liveStats;
    g_fastStats.presentIntervals = 69; g_fastStats.avgFps = 138; g_fastStats.avgFrameTimeMs = 7.2;
    g_frameGen.known = true; g_frameGen.realFps = 46; g_frameGen.shownFps = 138;   // 3x.
    g_frameGenHistory.Reset();
    for (uint64_t second = 1; second <= 10; ++second) g_frameGenHistory.Add(second * 10'000'000, g_frameGen, core::kFrameGenDlss);
    g_analyzer.SetQpcFrequency(10'000'000);
    uint64_t qpc = 1'000'000'000;
    for (int i = 0; i < 1500; ++i) {
        core::FrameRecord f;
        float ms = 7.25f + static_cast<float>(((i * 37) % 11) - 5) * 0.06f;
        if (i == 600) ms = 13.5f;    // One spike over the stutter line.
        if (i == 1100) ms = 9.8f;
        qpc += static_cast<uint64_t>(ms * 10'000.0f);
        f.presentQpc = qpc; f.swapChain = 1; f.msBetweenPresents = ms; f.msBetweenDisplayChange = ms; f.msUntilDisplayed = 1.0f;
        g_analyzer.Add(f);
    }
    auto& v = g_previewSensors;
    v.gpuAvailable = true; v.gpuName = L"NVIDIA GeForce RTX 4090"; v.gpuUsagePct = 87; v.gpuTempC = 61; v.gpuClockMhz = 2715; v.memClockMhz = 10501;
    v.fanPct = 42; v.vramUsedMb = 11.9 * 1024; v.vramTotalMb = 24 * 1024; v.powerW = 318; v.voltageMv = 1000;
    v.cpuUsagePct = 23; v.cpuBusiestCorePct = 71; v.cpuClockMhz = 5250; v.cpuTempC = 48; v.ramUsedGb = 15.7; v.ramTotalGb = 32; v.tick = 1;
    g_previewCpuName = L"AMD Ryzen 7 9800X3D 8-Core Processor";
    // Latency: a Phosphor comparison with input tracking on (sample values).
    g_settings.latencyInput = true;
    g_latencyPreviewAuto = true;
    g_latency.phosphorStatus.valid = true; g_latency.phosphorStatus.drawing = true; g_latency.phosphorStatus.gpuMs = 0.42f;
    g_latency.phosphorStatus.version = L"0.8.1";
    auto sample = [](float pc, float input, float click, float render, float present) {
        core::LatencySample l;
        l.frameMs = 7.25f;
        l.Set(core::LatencyMetric::Pc, pc); l.Set(core::LatencyMetric::Input, input); l.Set(core::LatencyMetric::Click, click);
        l.Set(core::LatencyMetric::Render, render); l.Set(core::LatencyMetric::Present, present);
        return l;
    };
    for (int i = 0; i < 400; ++i) {
        const float jitter = static_cast<float>((i * 13) % 7) * 0.1f;
        g_latency.sides[0].Add(sample(0, 18.6f + jitter, i % 40 == 0 ? 21.2f : 0, 13.9f + jitter, 2.1f));
        g_latency.sides[1].Add(sample(0, 19.4f + jitter, i % 40 == 0 ? 22.0f : 0, 14.4f + jitter, 2.2f));
        if (i % 10 == 0) g_latency.sides[1].AddFilterGpu(0.42);
        auto now = sample(0, 19.5f + jitter, i % 40 == 0 ? 22.3f : 0, 14.5f + jitter, 2.2f);
        now.qpc = 1'000'000'000ull + static_cast<uint64_t>(i) * 72'500ull;
        g_latency.live.Add(now);
    }
    g_latency.liveSummary = g_latency.live.Summary();
    g_overlayNotice.clear();
}

// Sample states for the pictures (--osd-preview and the screenshot build): a game in front, made-up values.
void SampleOverviewGame(core::LimiterEngine engine) {
    FillPreviewData();
    g_activeTab = kOverviewTab;
    g_snapshot.processName = L"Game.exe";
    g_snapshot.title.clear();
    g_limiterExe = L"Game.exe";
    g_limiterPid = 4242;
    g_limiterMaxHz = 144;
    core::GameRule rule;
    rule.mode = core::LimiterMode::Recommended;
    rule.engine = engine;
    g_gameRules.Set(g_limiterExe, rule);
    g_limiterRecentFps = 138;
    g_targetWatch.Reset();
    g_targetWatch.Update(138, 138, 0);
    g_targetWatch.Update(138, 138, 5000);
}

void SampleGsync() {
    g_activeTab = kGsyncTab;
    g_scroll[kGsyncTab] = 0;
    g_gsync = {};
    g_gsync.read = true; g_gsync.nvidia = true; g_gsync.adapter = L"NVIDIA GeForce RTX 4090";
    g_settings.gsyncKnown = true; g_settings.gsyncChoice = {}; g_settings.gsyncPending = false;
    SyncGsyncControls();
}

// 1.41: the HDR tab, with a RenoDX game and RTX HDR; `found`: no calibration and a mod found instead of the fixes on.
void SampleHdr(bool found) {
    FillPreviewData();
    g_activeTab = kHdrTab;
    g_scroll[kHdrTab] = 0;
    g_limiterExe = L"Game.exe";
    g_limiterPid = 4242;
    g_hdrDisplay = {};
    g_hdrDisplay.known = true; g_hdrDisplay.hdrOn = true;
    g_hdrDisplay.peakNits = 1000; g_hdrDisplay.fullFrameNits = 250; g_hdrDisplay.sdrWhiteNits = 240; g_hdrDisplay.calibrated = found ? 1 : 0;
    g_hdrDisplayStale = false;
    g_overlays.pid = g_limiterPid;
    g_overlays.hdrTools = {core::HdrTool::RenoDx};
    g_overlays.modules = {core::OverlayId::Reshade};
    g_rtxHdr = found ? 0 : 1;
    g_hdrGamePid = g_limiterPid;   // No registry read for the sample.
    g_hdrAutoGlobal = g_hdrAutoForced = false;
    g_hdrFound.clear(); g_hdrFoundFor.clear(); g_hdrModsMessage.clear();
    core::GameRule rule;
    rule.hdrFix = !found;   // 1.42: the fixes on in the first sample.
    rule.sdrHdr = found;    // 1.43: SDR to HDR on in the second.
    g_gameRules.Set(g_limiterExe, rule);
    if (found) {
        core::HdrMod mod;
        mod.name = L"Game";
        mod.link = kRenoDxListPage;
        g_hdrModList = {mod};
        g_hdrModsLoaded = true;
        ShowHdrResults();
    }
    SyncHdrControls();
}

#if FLATLINE_SCREENSHOTS
// Screenshot build only (CMake FLATLINE_SCREENSHOTS; CI fails if a release Flatline.exe holds "--screenshot-demo"):
// `Flatline.exe --screenshot-demo <tab>` opens the normal window on that tab, filled with the sample data above,
// for the README pictures. As with --osd-preview: no driver, tray, sensors or monitoring, and no first-start question.
int ScreenshotDemoTab() {
    static const int tab = [] {
        static constexpr std::array<const wchar_t*, kTabCount> kNames{L"overview", L"overlay", L"analyzer", L"gsync", L"motion", L"hdr", L"settings"};
        int argc = 0, found = -1;
        LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
        for (int i = 1; argv && i + 1 < argc; ++i)
            if (std::wstring(argv[i]) == L"--screenshot-demo")
                for (int t = 0; t < kTabCount; ++t)
                    if (std::wstring(argv[i + 1]) == kNames[static_cast<size_t>(t)]) found = t;
        if (argv) LocalFree(argv);
        return found;
    }();
    return tab;
}

// After the window exists (g_osdPreviewMode was set before it, so WM_CREATE started nothing).
void ShowScreenshotDemo(int tab) {
    g_sampleNvidiaPacing = true;
    if (tab == kHdrTab) SampleHdr(true);   // Calibrated display, no warnings, a mod found.
    else SampleOverviewGame(core::LimiterEngine::Live);
    pc::HostStatus live;   // Flatline's limiter running in the sample game.
    live.state = pc::HostState::Running; live.processId = g_limiterPid; live.pacerState = core::PacerState::Ready;
    live.lastHook = L"DXGI"; live.presents = live.pacedFrames = 1380;
    pc::SetSampleStatus(live);
    g_sessionProcess = g_limiterExe;   // Named on the Analyzer.
    g_fastStats = g_analyzer.RecentStats(kFastWindowSeconds);   // As AnalyzerTick does with live frames.
    g_liveStats = g_analyzer.RecentStats(kLiveWindowSeconds);
    if (tab == kGsyncTab) SampleGsync();
    if (tab == kSettingsTab) { g_sectionOpen = {}; g_sectionOpen[2] = true; }   // Display: theme and text size.
    g_activeTab = tab;
    g_scroll = {};
    ShowActiveTab();
    UpdateLimiterUi();
    UpdateHeader();
    UpdatePresentationPage();
    UpdateAnalyzerPage(true);
    RedrawWindow(g_settingsWindow, nullptr, nullptr, RDW_INVALIDATE | RDW_ALLCHILDREN | RDW_UPDATENOW | RDW_ERASE);
}
#else
int ScreenshotDemoTab() { return -1; }
#endif

int RunOsdPreview(const std::wstring& folder) {
    g_zoomFollowsWidth = false;   // Pictures at fixed sizes: the text size does not follow the window's width.
    std::error_code ec;
    std::filesystem::create_directories(folder, ec);
    FillPreviewData();
    // 1.22 extras: Classic colors, cards only, vendor colors, the FRAMES group's size.
    // 2.07: `outsideGame` has Lossless Scaling add the frames, for the TOTAL FPS row.
    // 1.63: `motion` draws the MOTION row: 1 showing, 2 picked but not showing, 3 can't run.
    struct Shot { const wchar_t* name; int design, theme, layout, opacity; core::OsdMask items; int classicTheme = 0; bool cardsOnly = false; bool brand = false; int framesScale = 100; int hwTitle = 0; int motion = 0; bool outsideGame = false; };
    const core::OsdMask everything = core::kOsdAllItems & ~(core::OsdBit(OsdItem::GpuPower) | core::OsdBit(OsdItem::GpuVoltage));
    const Shot shots[] = {
        {L"classic-standard", 0, 0, 0, 0, core::kOsdPresetStandard},
        {L"classic-detailed", 0, 0, 0, 70, core::kOsdPresetDetailed},
        {L"classic-detailed-two-columns", 0, 0, 1, 70, core::kOsdPresetDetailed},
        {L"classic-detailed-oled-cards-only", 0, 0, 0, 100, core::kOsdPresetDetailed, 1 + static_cast<int>(core::OsdTheme::OledBlack), true},
        {L"classic-detailed-green-brand-titles", 0, 0, 0, 70, core::kOsdPresetDetailed, 1 + static_cast<int>(core::OsdTheme::GeForce), false, true, 100, 2},
        {L"classic-detailed-mono", 0, 0, 0, 70, core::kOsdPresetDetailed, 1 + static_cast<int>(core::OsdTheme::Mono)},
        {L"classic-detailed-frames-150", 0, 0, 0, 70, core::kOsdPresetDetailed, 0, false, false, 150},
        {L"classic-everything", 0, 0, 0, 70, everything},
        {L"tiles-detailed-oled", 1, static_cast<int>(core::OsdTheme::OledBlack), 0, 100, core::kOsdPresetDetailed, 0, false, true},
        {L"tiles-detailed-frames-70", 1, 0, 0, 70, core::kOsdPresetDetailed, 0, false, false, 70},
        {L"tiles-fps-only", 1, 0, 0, 70, core::kOsdPresetFpsOnly},
        {L"tiles-standard", 1, 0, 0, 70, core::kOsdPresetStandard},
        {L"tiles-detailed-flatline", 1, 0, 0, 70, core::kOsdPresetDetailed},
        {L"tiles-detailed-green", 1, 1, 0, 70, core::kOsdPresetDetailed},
        {L"tiles-detailed-red", 1, 2, 0, 70, core::kOsdPresetDetailed},
        {L"tiles-detailed-ice", 1, 3, 0, 70, core::kOsdPresetDetailed},
        {L"tiles-detailed-mono-no-background", 1, 4, 0, 0, core::kOsdPresetDetailed},
        {L"tiles-everything", 1, 0, 0, 70, core::kOsdAllItems},
        {L"classic-standard-real-fps", 0, 0, 0, 70, core::kOsdPresetStandard | core::OsdBit(OsdItem::RealFps)},
        {L"classic-detailed-two-columns-real-fps", 0, 0, 1, 70, core::kOsdPresetDetailed | core::OsdBit(OsdItem::RealFps)},
        {L"tiles-standard-real-fps", 1, 0, 0, 70, core::kOsdPresetStandard | core::OsdBit(OsdItem::RealFps)},
        {L"classic-standard-total-fps", 0, 0, 0, 70, core::kOsdPresetStandard | core::OsdBit(OsdItem::RealFps), 0, false, false, 100, 0, 0, true},
        {L"classic-detailed-two-columns-total-fps", 0, 0, 1, 70, core::kOsdPresetDetailed | core::OsdBit(OsdItem::RealFps), 0, false, false, 100, 0, 0, true},
        {L"tiles-standard-total-fps", 1, 0, 0, 70, core::kOsdPresetStandard | core::OsdBit(OsdItem::RealFps), 0, false, false, 100, 0, 0, true},
        {L"classic-standard-motion-showing", 0, 0, 0, 70, core::kOsdPresetStandard, 0, false, false, 100, 0, 1},
        {L"classic-detailed-motion-not-showing", 0, 0, 0, 70, core::kOsdPresetDetailed, 0, false, false, 100, 0, 2},
        {L"tiles-standard-motion-cant-run", 1, 0, 0, 70, core::kOsdPresetStandard, 0, false, false, 100, 0, 3},
    };
    for (UINT dpi : {96u, 288u}) {
        g_previewDpi = dpi;
        for (const auto& shot : shots) {
            g_settings.overlayDesign = shot.design; g_settings.overlayTheme = shot.theme; g_settings.overlayLayout = shot.layout;
            g_settings.overlayOpacityPct = shot.opacity; g_settings.overlayItems = shot.items; g_settings.overlayPt = kDefaultOverlayPt;
            g_settings.classicTheme = shot.classicTheme; g_settings.cardsOnly = shot.cardsOnly; g_settings.brandColors = shot.brand; g_settings.hwTitle = shot.hwTitle;
            g_settings.groupScale = {100, 100, 100, 100, 100};
            g_settings.groupScale[static_cast<size_t>(core::OsdGroup::Frames)] = shot.framesScale;
            const auto gameFrameGen = g_frameGen;
            const auto gameStats = g_fastStats;
            if (shot.outsideGame) {
                g_frameGen.addedOutside = true;
                g_fastStats.avgFps = g_frameGen.realFps; g_fastStats.avgFrameTimeMs = 1000 / g_frameGen.realFps;
            }
            const auto running = static_cast<int32_t>(core::MotionState::Running);
            g_previewMotionRow = shot.motion == 1 ? core::MotionOsdRowFor(core::MotionMode::CrtBeam, 60000, true, running)
                               : shot.motion == 2 ? core::MotionOsdRowFor(core::MotionMode::BlackFrames, 60000, true, static_cast<int32_t>(core::MotionState::Paused))
                               : shot.motion == 3 ? core::MotionOsdRowFor(core::MotionMode::CrtBeam, 60000, true, static_cast<int32_t>(core::MotionState::Unsupported))
                               : core::MotionOsdRow{};
            g_settings.corner = Corner::TopLeft;
            ReleaseOsdCanvas();
            RenderOverlayNow();
            SaveOverlayPreview(std::filesystem::path(folder) / (std::wstring(shot.name) + L"-" + std::to_wstring(dpi * 100 / 96) + L"pct.bmp"));
            g_frameGen = gameFrameGen; g_fastStats = gameStats;
        }
    }
    g_previewDpi = 0;
    g_previewMotionRow = {};
    g_settings.classicTheme = 0; g_settings.cardsOnly = false; g_settings.brandColors = false; g_settings.hwTitle = 0; g_settings.groupScale = {100, 100, 100, 100, 100};
    // The Overlay tab at the default width, tall enough for the appearance controls,
    // with Tiles and with Classic selected.
    g_settings.overlayItems = core::kOsdPresetDetailed;
    g_settings.windowSaved = false;
    const DWORD style = WS_OVERLAPPEDWINDOW & ~WS_MAXIMIZEBOX;
    HMONITOR monitor = MonitorFromPoint({0, 0}, MONITOR_DEFAULTTOPRIMARY);
    const int dpi = static_cast<int>(MonitorDpi(monitor));
    RECT frame{0, 0, MulDiv(kBaseClientW, dpi, 96), MulDiv(720, dpi, 96)};
    AdjustWindowRectExForDpi(&frame, style, FALSE, WS_EX_APPWINDOW, static_cast<UINT>(dpi));
    HWND window = CreateWindowExW(WS_EX_APPWINDOW, L"Flatline.Settings", FLATLINE_TITLE_W, style, 0, 0,
        frame.right - frame.left, frame.bottom - frame.top, nullptr, nullptr, g_instance, nullptr);
    if (!window) return 0;
    ShowWindow(window, SW_SHOWNORMAL);
    auto scrollTo = [](int tab, HWND control) {
        g_scroll[static_cast<size_t>(tab)] = 0;
        LayoutSettingsControls(g_settingsWindow);
        RECT r{}; GetWindowRect(control, &r);
        MapWindowPoints(nullptr, GetParent(control), reinterpret_cast<POINT*>(&r), 2);
        ScrollPage(tab, std::max(0, static_cast<int>(r.top) - Ui(8)));
    };
    for (int shot : {1, 0, 2, 3, 4, 5, 6, 7}) {   // Overlay tab in Tiles and Classic, then Settings: General, G-SYNC, About, General in Light; Analyzer: Latency dark and light.
        const int design = shot >= 2 ? 1 : shot;
        g_settings.overlayDesign = design;
        g_activeTab = shot >= 2 ? kSettingsTab : kOverlayTab;
        if (shot == 2) g_sectionOpen[0] = true;   // General: storage and uninstall.
        if (shot == 3) {
            // G-SYNC with sample driver values (the build machine has no NVIDIA card).
            g_activeTab = kGsyncTab;
            g_scroll[kGsyncTab] = 0;
            g_gsync = {};
            g_gsync.read = true; g_gsync.nvidia = true; g_gsync.adapter = L"NVIDIA GeForce RTX 4090";
            g_gsync.registry[static_cast<size_t>(core::GsyncTweakId::FrameDoubling)] = core::kFrameSplitLowest;
            g_settings.gsyncKnown = true; g_settings.gsyncChoice = {}; g_settings.gsyncChoice[0] = 1; g_settings.gsyncPending = true;
            SyncGsyncControls();
        }
        if (shot == 4) { g_sectionOpen = {}; g_sectionOpen[kAboutSection] = true; g_scroll[kSettingsTab] = 0; }
        if (shot == 5) {
            g_sectionOpen = {}; g_sectionOpen[0] = true; g_scroll[kSettingsTab] = 0;
            g_settings.themeMode = 1; g_settings.darkMode = false; ApplyDarkMode();
        }
        if (shot >= 6) {
            g_activeTab = kAnalyzerTab;
            g_latencyOpen = true;
            const bool dark = shot == 6;
            g_settings.themeMode = dark ? 0 : 1; g_settings.darkMode = dark; ApplyDarkMode();
            UpdateLatencyPage();
        }
        SyncOverlayStyleControls();
        ShowActiveTab();
        if (shot >= 6) scrollTo(kAnalyzerTab, g_controls.latencyHeader);
        const std::array<const wchar_t*, 8> names{L"app-overlay-tab-classic-100pct.bmp", L"app-overlay-tab-tiles-100pct.bmp", L"app-settings-tab-100pct.bmp", L"app-settings-gsync-100pct.bmp",
            L"app-settings-about-100pct.bmp", L"app-settings-general-light-100pct.bmp", L"app-analyzer-latency-100pct.bmp", L"app-analyzer-latency-light-100pct.bmp"};
        SaveWindowPicture(window, std::filesystem::path(folder) / names[static_cast<size_t>(shot)]);
    }
    DestroyWindow(window);

    // Pictures at 300% (a 4K TV): windows drawn at 288 DPI on this 100% runner, sized to fit its screen.
    {
        g_forcedUiDpi = 288;
        FillPreviewData();   // Closing the first window ended its sample session.
        auto captureSized = [&](const wchar_t* name, int clientW, int clientH, auto&& prepare) {   // In DIP.
            RECT box{0, 0, MulDiv(clientW, 288, 96), MulDiv(clientH, 288, 96)};
            AdjustWindowRectExForDpi(&box, style, FALSE, WS_EX_APPWINDOW, 96);
            HWND shot = CreateWindowExW(WS_EX_APPWINDOW, L"Flatline.Settings", FLATLINE_TITLE_W, style, 0, 0,
                box.right - box.left, box.bottom - box.top, nullptr, nullptr, g_instance, nullptr);
            if (!shot) return;
            ShowWindow(shot, SW_SHOWNORMAL);
            SetWindowPos(shot, nullptr, 0, 0, box.right - box.left, box.bottom - box.top, SWP_NOZORDER | SWP_NOACTIVATE | SWP_NOMOVE);
            ApplyDarkMode();
            prepare();
            ShowActiveTab();
            UpdateLimiterUi();
            UpdateHeader();
            SaveWindowPicture(shot, std::filesystem::path(folder) / name);
            DestroyWindow(shot);
        };
        auto capture300 = [&](const wchar_t* name, auto&& prepare, int clientH = 470) { captureSized(name, kBaseClientW, clientH, prepare); };
        g_settings.themeMode = 0; g_settings.darkMode = true;
        capture300(L"app-analyzer-latency-300pct.bmp", [&] {
            g_activeTab = kAnalyzerTab;
            UpdateLatencyPage();
            scrollTo(kAnalyzerTab, g_controls.latencyHeader);
        });
        // Settings > Detection (1.20), dark and light, with a sample list of your own.
        g_settings.exclusions = L"MyLauncher.exe, Tool.exe";
        g_settings.alwaysGames = L"retroarch.exe";
        for (const bool dark : {true, false}) {
            g_settings.themeMode = dark ? 0 : 1; g_settings.darkMode = dark;
            capture300(dark ? L"app-settings-detection-300pct.bmp" : L"app-settings-detection-light-300pct.bmp", [&] {
                g_activeTab = kSettingsTab;
                g_sectionOpen = {}; g_sectionOpen[3] = true;
                scrollTo(kSettingsTab, g_controls.sections[3]);
            });
        }
        // 1.21: the Overview with Method "Game" (the game's own limiter), dark and light, and Settings > Shortcuts + Limiter.
        auto gameMethod = [] { SampleOverviewGame(core::LimiterEngine::Game); };
        for (const bool dark : {true, false}) {
            g_settings.themeMode = dark ? 0 : 1; g_settings.darkMode = dark;
            capture300(dark ? L"app-overview-game-limiter-300pct.bmp" : L"app-overview-game-limiter-light-300pct.bmp", gameMethod);
        }
        g_settings.themeMode = 0; g_settings.darkMode = true;
        capture300(L"app-settings-shortcuts-limiter-300pct.bmp", [] {
            g_activeTab = kSettingsTab;
            g_sectionOpen = {}; g_sectionOpen[1] = true; g_sectionOpen[5] = true;
            g_scroll[kSettingsTab] = 0;
        });
        // 1.22 at 300%: the G-SYNC tab, the Overlay tab's colors and group sizes, and
        // an open list (drawn from the screen: a list is a window of its own).
        auto gsyncSample = [] { SampleGsync(); };
        for (const bool dark : {true, false}) {
            g_settings.themeMode = dark ? 0 : 1; g_settings.darkMode = dark;
            capture300(dark ? L"app-gsync-tab-300pct.bmp" : L"app-gsync-tab-light-300pct.bmp", gsyncSample);
        }
        // 1.38 at 300%: Apps that flicker (two fixed, one added, a result line), the
        // Overview with the limiter Off (the slider still works), and the Overlay
        // tab's latency choices in a game without Reflex.
        for (const bool dark : {true, false}) {
            g_settings.themeMode = dark ? 0 : 1; g_settings.darkMode = dark;
            capture300(dark ? L"app-gsync-flicker-300pct.bmp" : L"app-gsync-flicker-light-300pct.bmp", [&] {
                gsyncSample();
                g_settings.flickerApps = L"spotify.exe";
                g_flickerFixed = {L"xboxpcapp.exe", L"msedge.exe"};
                g_flickerMessage = L"Done. Restart Microsoft Edge to apply it.";
                RebuildFlickerChecks();
                ShowActiveTab();
                scrollTo(kGsyncTab, g_controls.flickerHeader);
            });
        }
        g_settings.themeMode = 0; g_settings.darkMode = true;
        // 1.90, Experimental: the load-based cap on for the game.
        if (kExperimentalBuild)
            for (const bool dark : {true, false}) {
                g_settings.themeMode = dark ? 0 : 1; g_settings.darkMode = dark;
                capture300(dark ? L"app-overview-load-cap-300pct.bmp" : L"app-overview-load-cap-light-300pct.bmp", [] {
                    SampleOverviewGame(core::LimiterEngine::Live);
                    auto rule = RuleFor(g_limiterExe);
                    rule.loadCap = true;
                    g_gameRules.Set(g_limiterExe, rule);
                });
            }
        g_settings.themeMode = 0; g_settings.darkMode = true;
        // 2.11: NVIDIA in the Pacing row.
        g_sampleNvidiaPacing = true;
        const int defaultH = MulDiv(FullClientHeight(), 96, static_cast<int>(g_windowDpi));
        auto pacingSample = [](int pacing) {
            return [pacing] {
                SampleOverviewGame(core::LimiterEngine::Live);
                auto rule = RuleFor(g_limiterExe);
                rule.pacing = pacing;
                g_gameRules.Set(g_limiterExe, rule);
            };
        };
        capture300(L"app-overview-driver-pacing-300pct.bmp", pacingSample(core::kPacingNvidia), defaultH);
        g_settings.themeMode = 1; g_settings.darkMode = false;
        capture300(L"app-overview-driver-pacing-light-300pct.bmp", pacingSample(core::kPacingNvidia), defaultH);
        g_settings.themeMode = 0; g_settings.darkMode = true;
        g_sampleNvidiaPacing = false;
        capture300(L"app-overview-limiter-off-300pct.bmp", [] {
            FillPreviewData();
            g_activeTab = kOverviewTab;
            g_scroll[kOverviewTab] = 0;
            g_limiterExe = L"Game.exe";
            g_limiterPid = 4242;
            g_limiterMaxHz = 144;
            core::GameRule rule;
            rule.mode = core::LimiterMode::Off;
            rule.manualFps = 120;
            g_gameRules.Set(g_limiterExe, rule);
        });
        for (const bool dark : {true, false}) {
            g_settings.themeMode = dark ? 0 : 1; g_settings.darkMode = dark;
            g_settings.latencyShow = 0b01001;   // PC latency (not in this game) and render lag.
            capture300(dark ? L"app-overlay-latency-noreflex-300pct.bmp" : L"app-overlay-latency-noreflex-light-300pct.bmp", [&] {
                g_reflex = {};
                g_reflex.pid = 4242;
                g_reflex.state.filesRead = true;
                ReflexChanged();
                g_activeTab = kOverlayTab; ShowActiveTab(); scrollTo(kOverlayTab, g_controls.latencySourceLabel);
            });
        }
        g_reflex = {};
        g_settings.latencyShow = 0;
        g_settings.flickerApps.clear();
        g_flickerFixed.clear();
        g_flickerMessage.clear();
        g_settings.themeMode = 0; g_settings.darkMode = true;
        // 1.24: the Motion tab, off and with black frames on, and its tips.
        auto motionSample = [](int mode, int motionHz = 0) {
            return [mode, motionHz] {
                FillPreviewData();
                g_activeTab = kMotionTab;
                g_scroll[kMotionTab] = 0;
                g_limiterExe = L"Game.exe";
                g_limiterPid = 4242;
                g_limiterMaxHz = 144;
                g_motionHz = 144;
                core::GameRule rule;
                rule.mode = core::LimiterMode::Recommended;
                rule.motionMode = mode;
                rule.motionHz = motionHz;
                g_gameRules.Set(g_limiterExe, rule);
                g_has120Preview = true;
                SyncMotionControls();
            };
        };
        for (const bool dark : {true, false}) {
            g_settings.themeMode = dark ? 0 : 1; g_settings.darkMode = dark;
            capture300(dark ? L"app-motion-tab-300pct.bmp" : L"app-motion-tab-light-300pct.bmp", motionSample(1));
        }
        g_settings.themeMode = 0; g_settings.darkMode = true;
        capture300(L"app-motion-steady-300pct.bmp", motionSample(4));
        capture300(L"app-motion-steady-tips-300pct.bmp", [&] { motionSample(4)(); ShowActiveTab(); scrollTo(kMotionTab, g_controls.motionModeInfo); });
        // 1.99: the display's own strobing, a fixed rate and Pulsar.
        for (const int kind : {1, 2}) {
            const auto sample = [&, kind] {
                g_settings.displayStrobes = core::WithDisplayStrobe({}, StrobeModel(), {static_cast<core::DisplayStrobeKind>(kind), kind == 1 ? 144 : 360});
                motionSample(5)();
            };
            capture300(kind == 1 ? L"app-motion-strobe-300pct.bmp" : L"app-motion-pulsar-300pct.bmp", sample);
            capture300(kind == 1 ? L"app-motion-strobe-setup-300pct.bmp" : L"app-motion-pulsar-setup-300pct.bmp",
                       [&] { sample(); ShowActiveTab(); scrollTo(kMotionTab, g_controls.motionModeInfo); });
        }
        g_settings.displayStrobes.clear();
        capture300(L"app-motion-off-300pct.bmp", motionSample(0));
        capture300(L"app-motion-crt-300pct.bmp", motionSample(2));
        capture300(L"app-motion-120hz-300pct.bmp", [&] { motionSample(3, 120)(); ShowActiveTab(); scrollTo(kMotionTab, g_controls.motionRate); });
        capture300(L"app-motion-brightness-300pct.bmp", [&] { motionSample(1)(); ShowActiveTab(); scrollTo(kMotionTab, g_controls.motionRate); });
        capture300(L"app-motion-brightness-crt-300pct.bmp", [&] { motionSample(2)(); ShowActiveTab(); scrollTo(kMotionTab, g_controls.motionRate); });
        capture300(L"app-motion-tips-300pct.bmp", [&] { motionSample(3)(); ShowActiveTab(); scrollTo(kMotionTab, g_controls.motionTest); });
        // 1.41: the HDR tab, with a RenoDX game, RTX HDR on and no calibration, then a mod found.
        auto hdrSample = [](bool found) { return [found] { SampleHdr(found); }; };
        for (const bool dark : {true, false}) {
            g_settings.themeMode = dark ? 0 : 1; g_settings.darkMode = dark;
            capture300(dark ? L"app-hdr-tab-300pct.bmp" : L"app-hdr-tab-light-300pct.bmp", hdrSample(false));
        }
        g_settings.themeMode = 0; g_settings.darkMode = true;
        capture300(L"app-hdr-mods-300pct.bmp", [&] { hdrSample(true)(); ShowActiveTab(); scrollTo(kHdrTab, g_controls.hdrModsHeader); });
        capture300(L"app-hdr-fixes-300pct.bmp", [&] { hdrSample(false)(); ShowActiveTab(); scrollTo(kHdrTab, g_controls.hdrFixHeader); });
        capture300(L"app-sdr-hdr-300pct.bmp", [&] { hdrSample(true)(); ShowActiveTab(); scrollTo(kHdrTab, g_controls.sdrHdrHeader); });
        capture300(L"app-hdr-preset-300pct.bmp", [&] {
            hdrSample(true)();
            g_presetFor = g_limiterExe;
            g_presetMessage = L"Imported AdvancedAutoHDR from ReShadePreset.ini for " + g_limiterExe +
                              L":\n• Make this game HDR: on\n• Brightest highlights: 650 nits\n• Lighter shadows (sRGB curve): on"
                              L"\nNot imported (Flatline has no match): Output paper white, Highlight saturation.";
            SyncHdrControls(); ShowActiveTab(); scrollTo(kHdrTab, g_controls.presetHeader);
        });
        g_presetMessage.clear(); g_presetFor.clear();
        g_overlays.hdrTools.clear(); g_overlays.modules.clear(); g_rtxHdr = -1; g_hdrFound.clear(); g_hdrModsLoaded = false; g_hdrModList.clear();
        g_settings.themeMode = 0; g_settings.darkMode = true;
        g_settings.overlayItems = core::kOsdPresetDetailed;
        for (const bool dark : {true, false}) {
            g_settings.themeMode = dark ? 0 : 1; g_settings.darkMode = dark;
            capture300(dark ? L"app-overlay-colors-300pct.bmp" : L"app-overlay-colors-light-300pct.bmp", [&] {
                g_activeTab = kOverlayTab; ShowActiveTab(); scrollTo(kOverlayTab, g_controls.tileTheme);
            });
        }
        g_settings.themeMode = 0; g_settings.darkMode = true;
        capture300(L"app-overlay-frames-size-300pct.bmp", [&] {
            g_activeTab = kOverlayTab; ShowActiveTab(); scrollTo(kOverlayTab, g_controls.groupScaleLabels[0]);
        });
        // 1.30 at 300%: the latency rows to show, and Settings > Reports and About.
        for (const bool dark : {true, false}) {
            g_settings.themeMode = dark ? 0 : 1; g_settings.darkMode = dark;
            g_settings.latencyShow = 0b01010;   // Input lag and render lag.
            capture300(dark ? L"app-overlay-latency-300pct.bmp" : L"app-overlay-latency-light-300pct.bmp", [&] {
                g_activeTab = kOverlayTab; ShowActiveTab(); scrollTo(kOverlayTab, g_controls.latencySourceLabel);
            });
            g_settings.latencyShow = 0;
            capture300(dark ? L"app-settings-reports-about-300pct.bmp" : L"app-settings-reports-about-light-300pct.bmp", [&] {
                g_activeTab = kSettingsTab;
                g_sectionOpen = {}; g_sectionOpen[4] = true; g_sectionOpen[kAboutSection] = true;
                ShowActiveTab(); scrollTo(kSettingsTab, g_controls.sections[4]);
            });
        }
        g_settings.themeMode = 0; g_settings.darkMode = true;
        // Open lists, with what is around them.
        auto captureList = [&](const wchar_t* name, int tab, HWND combo, bool dark) {
            g_settings.themeMode = dark ? 0 : 1; g_settings.darkMode = dark;
            RECT box{0, 0, MulDiv(kBaseClientW, 288, 96), MulDiv(470, 288, 96)};
            AdjustWindowRectExForDpi(&box, style, FALSE, WS_EX_APPWINDOW, 96);
            HWND shot = CreateWindowExW(WS_EX_APPWINDOW, L"Flatline.Settings", FLATLINE_TITLE_W, style, 0, 0,
                box.right - box.left, box.bottom - box.top, nullptr, nullptr, g_instance, nullptr);
            if (!shot) return;
            ShowWindow(shot, SW_SHOWNORMAL);
            SetForegroundWindow(shot);
            ApplyDarkMode();
            g_activeTab = tab; ShowActiveTab();
            if (tab == kGsyncTab) { g_gsync = {}; g_gsync.read = true; g_gsync.nvidia = true; g_settings.gsyncKnown = true; SyncGsyncControls(); }
            HWND list = combo == nullptr ? nullptr : (tab == kGsyncTab ? g_controls.gsyncCombos[0] : g_controls.tileTheme);
            if (!list) { DestroyWindow(shot); return; }
            scrollTo(tab, list);
            RedrawWindow(shot, nullptr, nullptr, RDW_INVALIDATE | RDW_ALLCHILDREN | RDW_UPDATENOW | RDW_ERASE);
            SendMessageW(list, CB_SHOWDROPDOWN, TRUE, 0);
            HandleWaitingMessages();
            Sleep(300);
            HandleWaitingMessages();
            RECT r{}; GetWindowRect(shot, &r);
            COMBOBOXINFO info{sizeof(info)};
            if (GetComboBoxInfo(list, &info) && info.hwndList) { RECT l{}; GetWindowRect(info.hwndList, &l); UnionRect(&r, &r, &l); }
            const int w = r.right - r.left, h = r.bottom - r.top;
            const auto rgb = DrawnPixels(w, h, [&](HDC dc, HDC screen) { BitBlt(dc, 0, 0, w, h, screen, r.left, r.top, SRCCOPY); });
            if (!rgb.empty()) SaveBmp(std::filesystem::path(folder) / name, w, h, rgb);
            SendMessageW(list, CB_SHOWDROPDOWN, FALSE, 0);
            DestroyWindow(shot);
        };
        captureList(L"app-list-colors-open-300pct.bmp", kOverlayTab, g_controls.tileTheme, true);
        captureList(L"app-list-gsync-open-300pct.bmp", kGsyncTab, g_controls.tileTheme, true);
        captureList(L"app-list-colors-open-light-300pct.bmp", kOverlayTab, g_controls.tileTheme, false);
        g_settings.themeMode = 0; g_settings.darkMode = true;
        // The "Not a game" message on the overlay, alone (the app was just marked).
        {
            g_previewDpi = 288;
            g_osdPreviewMode = false;   // As in use: no game in front, the message alone.
            g_gameForeground = false;
            g_toast = L"Surreal.exe: not a game · Ctrl+Alt+N undoes";
            g_toastUntil = GetTickCount64() + 60000;
            g_toastMonitor = nullptr;
            ReleaseOsdCanvas();
            RenderOverlayNow();
            SaveOverlayPreview(std::filesystem::path(folder) / L"toast-not-a-game-300pct.bmp");
            g_toast.clear();
            g_toastUntil = 0;
            g_previewDpi = 0;
        }
        // 1.36 text size at 300% on a 4K screen (1280 x 640 DIP for the window): the default window for
        // 150% and 175%, Overview (it scrolls at 175%) and Settings > General with the Text size row.
        for (const int size : {150, 175}) {
            g_uiZoom = size;
            const int clientW = MulDiv(kBaseClientW, size, 100), clientH = std::min(640, MulDiv(kBaseClientH, size, 100));
            const std::wstring tag = L"-text" + std::to_wstring(size) + L"-300pct.bmp";
            captureSized((L"app-overview" + tag).c_str(), clientW, clientH, [] { FillPreviewData(); g_activeTab = kOverviewTab; g_scroll[kOverviewTab] = 0; });
            g_settings.textSize = size;
            captureSized((L"app-settings-general" + tag).c_str(), clientW, clientH, [] { g_activeTab = kSettingsTab; g_sectionOpen = {}; g_sectionOpen[0] = true; g_scroll[kSettingsTab] = 0; });
            g_settings.textSize = 100;
        }
        g_uiZoom = 100;
        g_settings.themeMode = 0; g_settings.darkMode = true;
        g_forcedUiDpi = 0;
        // 1.36: the zoom follows the window's width, and the default size follows the text size.
        {
            std::wofstream log(std::filesystem::path(folder) / L"textsize-check.txt");
            g_zoomFollowsWidth = true;
            g_settings.textSize = 100;
            g_activeTab = kOverviewTab;
            HWND sized = CreateWindowExW(WS_EX_APPWINDOW, L"Flatline.Settings", FLATLINE_TITLE_W, style, 0, 0,
                400, 500, nullptr, nullptr, g_instance, nullptr);
            if (sized) {
                ShowWindow(sized, SW_SHOWNORMAL);
                ApplyDarkMode();
                ShowActiveTab();
                auto report = [&](const wchar_t* step, int expected) {
                    RECT c{}; GetClientRect(sized, &c);
                    const bool ok = std::abs(g_uiZoom - expected) <= 1;
                    log << (ok ? L"PASS " : L"FAIL ") << step << L": zoom " << g_uiZoom << L"% (expected " << expected << L"%), client "
                        << c.right << L"x" << c.bottom << L" px, max zoom here " << MaxUiZoom(sized) << L"%\n";
                };
                ApplyDefaultWindowSize(sized, false); HandleWaitingMessages(200);
                report(L"opens at 100%", std::min(100, MaxUiZoom(sized)));
                RECT c{}; GetClientRect(sized, &c);
                RECT wr{}; GetWindowRect(sized, &wr);
                const int extraW = (wr.right - wr.left) - c.right;
                const int target = std::min(MaxUiZoom(sized), 130);
                SetWindowPos(sized, nullptr, 0, 0, MulDiv(c.right, target, 100) + extraW, wr.bottom - wr.top, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
                HandleWaitingMessages(200);
                report(L"wider window: everything larger", target);
                RECT dragged{}; GetClientRect(sized, &dragged);
                SendMessageW(sized, WM_COMMAND, MAKEWPARAM(kIdResetWindowSize, BN_CLICKED), 0); HandleWaitingMessages(200);
                RECT reset{}; GetClientRect(sized, &reset);
                report(L"Reset window size: back to the text size", std::min(100, MaxUiZoom(sized)));
                log << (reset.right < dragged.right && reset.right == c.right ? L"PASS" : L"FAIL") << L" Reset window size: width "
                    << dragged.right << L" -> " << reset.right << L" px (default " << c.right << L" px)\n";
                g_settings.textSize = 125;
                ApplyDefaultWindowSize(sized, false); HandleWaitingMessages(200);
                report(L"text size 125%", std::min(125, MaxUiZoom(sized)));
                DestroyWindow(sized);
            } else log << L"FAIL no window\n";
            g_settings.textSize = 100;
            g_zoomFollowsWidth = false;
            g_uiZoom = 100;
        }
        ResizeRepaintCheck(folder, style);
        NoticeAloneCheck(folder);
        // Pop-up dialogs: the update offer (paragraphs and bullets) and uninstall
        // (command links, check box), dark and light, at 100% and 300%.
        {
            namespace dlg = spikebuster::dialogs;
            enum { kInstall = 100, kNotNow = 101, kKeep = 200, kDelete = 201 };
            TASKDIALOG_BUTTON updateButtons[] = {{kInstall, L"Install update"}, {kNotNow, L"Not now"}};
            TASKDIALOGCONFIG update{sizeof(update)};
            update.pszWindowTitle = L"Flatline updates";
            update.pszMainIcon = TD_INFORMATION_ICON;
            update.pszMainInstruction = L"Flatline 1.20.0 is available";
            update.pszContent = L"You have " SPIKEBUSTER_VERSION_W L".\n\nWhat's new:\n- Latency readings for every game\n- Phosphor filter off/on comparison\n- Dialogs follow the app's theme\n\n"
                                L"Installing restarts Flatline in this folder. Your settings are backed up first.";
            update.pButtons = updateButtons; update.cButtons = 2; update.nDefaultButton = kInstall;
            TASKDIALOG_BUTTON uninstallButtons[] = {
                {kKeep, L"Uninstall and keep my settings\nSettings and per-game caps stay in AppData\\Roaming\\Flatline Settings."},
                {kDelete, L"Uninstall and delete everything\nAlso deletes your settings and per-game caps."}};
            TASKDIALOGCONFIG uninstall{sizeof(uninstall)};
            uninstall.dwFlags = TDF_USE_COMMAND_LINKS;
            uninstall.dwCommonButtons = TDCBF_CANCEL_BUTTON;
            uninstall.pszWindowTitle = L"Uninstall Flatline";
            uninstall.pszMainIcon = TD_WARNING_ICON;
            uninstall.pszMainInstruction = L"Uninstall Flatline?";
            uninstall.pszContent = L"This removes:\n- Flatline, its logs and its Verify captures\n- Flatline's G-SYNC driver changes (put back as before)";
            uninstall.pButtons = uninstallButtons; uninstall.cButtons = 2; uninstall.nDefaultButton = IDCANCEL;
            uninstall.pszVerificationText = L"Keep my settings in another folder";
            std::wstring builtInText;
            const auto builtIn = BuiltInListDialog(builtInText);
            TASKDIALOG_BUTTON acButtons[]{{300, L"Driver cap"}, {301, L"Game's limiter"}, {302, L"Flatline anyway"}};
            TASKDIALOGCONFIG antiCheat{sizeof(antiCheat)};
            antiCheat.pszWindowTitle = L"Flatline";
            antiCheat.pszMainIcon = TD_WARNING_ICON;
            antiCheat.pszMainInstruction = L"Easy Anti-Cheat found in Game.exe";
            antiCheat.pszContent = L"- Driver cap: the NVIDIA driver holds the cap. Safe with anti-cheat.\n"
                                   L"- Game's limiter: Flatline sets no cap. You set it in the game's settings, and Flatline checks it holds.\n"
                                   L"- Flatline's limiter: loads into the game. Online, that can get you kicked or banned. Motion clarity and the HDR tab's features stay off until you turn them on yourself.";
            antiCheat.pButtons = acButtons; antiCheat.cButtons = 3; antiCheat.nDefaultButton = 300;
            // Details behind a link (1.56: the link lost its last letter, "mysel"), as Check other apps and
            // Before and after show them.
            TASKDIALOG_BUTTON checkButtons[]{{300, L"Quit RivaTuner Statistics Server for me"}, {301, L"Done"}};
            TASKDIALOGCONFIG check{sizeof(check)};
            check.pszWindowTitle = L"Flatline";
            check.pszMainIcon = TD_WARNING_ICON;
            check.pszMainInstruction = L"RivaTuner Statistics Server is also limiting this game's frame rate";
            check.pszContent = L"Needs fixing:\n\u2022 RivaTuner Statistics Server caps this game at 60 FPS while Flatline caps it too. Two limiters "
                               L"fight over each frame and add stutter.\n\nFine to keep:\n\u2022 Steam's overlay is drawn over the game. It doesn't limit frames.";
            check.pszExpandedInformation = L"RivaTuner Statistics Server: open it, pick this game, and set Framerate limit to 0.";
            check.pszCollapsedControlText = L"Show me how to fix it myself";
            check.pszExpandedControlText = L"Hide steps";
            check.pButtons = checkButtons; check.cButtons = 2; check.nDefaultButton = 301;
            TASKDIALOGCONFIG compare{sizeof(compare)};
            compare.dwCommonButtons = TDCBF_OK_BUTTON;
            compare.pszWindowTitle = L"Before and after (experimental)";
            compare.pszMainIcon = TD_INFORMATION_ICON;
            compare.pszMainInstruction = L"Nothing to compare yet";
            compare.pszContent = L"Turn on one of the features above, then play as usual. Flatline compares each game's sessions before and after.";
            compare.pszExpandedInformation = L"The newest 3 to 10 sessions of a minute or longer on each side.";
            compare.pszCollapsedControlText = L"How this is measured";
            compare.pszExpandedControlText = L"Hide";
            // 2.01: before a feature that loads into the game is turned on. Asked with the longest names.
            std::array<TASKDIALOGCONFIG, 3> load{};
            std::array<std::wstring, 3> loadHeadings, loadTexts;
            const TASKDIALOG_BUTTON loadButtons[]{{IDOK, L"Turn it on"}, {IDCANCEL, L"Leave it off"}};
            constexpr core::LoadAsk loadAsks[]{core::LoadAsk::FirstTime, core::LoadAsk::Risk, core::LoadAsk::Refuse};
            for (size_t i = 0; i < load.size(); ++i) {
                LoadAskTexts(loadAsks[i], L"Motion clarity", L"Game.exe", i ? L"Anti-Cheat Expert" : L"", true, loadHeadings[i], loadTexts[i]);
                load[i].cbSize = sizeof(TASKDIALOGCONFIG);
                load[i].pszWindowTitle = L"Flatline";
                load[i].pszMainIcon = TD_WARNING_ICON;
                load[i].pszMainInstruction = loadHeadings[i].c_str();
                load[i].pszContent = loadTexts[i].c_str();
                if (loadAsks[i] == core::LoadAsk::Refuse) load[i].dwCommonButtons = TDCBF_OK_BUTTON;
                else { load[i].pButtons = loadButtons; load[i].cButtons = 2; load[i].nDefaultButton = IDCANCEL; }
            }
            const struct { const TASKDIALOGCONFIG* config; const wchar_t* name; } dialogs[] = {{&update, L"dialog-update"}, {&uninstall, L"dialog-uninstall"}, {&builtIn, L"dialog-built-in-list"}, {&antiCheat, L"dialog-anti-cheat"},
                                                                                              {&check, L"dialog-check-other-apps"}, {&compare, L"dialog-before-after"},
                {&load[0], L"dialog-load-first"}, {&load[1], L"dialog-load-risk"}, {&load[2], L"dialog-load-refused"}};
            // Every text a dialog draws on one line must fit its place, at every text size the app has and with
            // the details open and closed (1.56). Results in dialog-check.txt; the CI step fails on a miss.
            std::wofstream checkLog(std::filesystem::path(folder) / L"dialog-check.txt");
            int misses = 0;
            for (const auto& d : dialogs)
                for (const bool dark : {true, false})
                    for (const UINT dpi : {96u, 120u, 144u, 168u, 288u, 504u})
                        for (const bool expanded : {false, true}) {
                            dlg::SetDark(dark);
                            int w = 0, h = 0, clipped = 0;
                            std::vector<uint32_t> rgb;
                            if (!dlg::RenderPreview(d.config, dpi, w, h, rgb, expanded, &clipped)) continue;
                            if (clipped) { ++misses; checkLog << d.name << L" at " << dpi * 100 / 96 << L"%" << (expanded ? L", details open" : L"") << L": " << clipped << L" text(s) cut off\n"; }
                            if ((dpi == 96 || dpi == 288) && (!expanded || d.config->pszExpandedInformation))
                                SaveBmp(std::filesystem::path(folder) / (std::wstring(d.name) + (dark ? L"" : L"-light") + (expanded ? L"-open" : L"") + L"-" + std::to_wstring(dpi * 100 / 96) + L"pct.bmp"), w, h, rgb);
                        }
            checkLog << (misses ? L"FAILED\n" : L"PASSED\n");
            dlg::SetDark(true);
        }
    }
    return 0;
}

RECT InitialWindowRect(DWORD style, DWORD exStyle) {
    POINT anchor{0, 0};
    bool useSaved = false;
    if (g_settings.windowSaved && g_settings.windowW > 0 && g_settings.windowH > 0) {
        anchor = {g_settings.windowX + 40, g_settings.windowY + 20};
        useSaved = MonitorFromPoint(anchor, MONITOR_DEFAULTTONULL) != nullptr;
    }
    HMONITOR monitor = useSaved ? MonitorFromPoint(anchor, MONITOR_DEFAULTTOPRIMARY) : MonitorFromPoint({0, 0}, MONITOR_DEFAULTTOPRIMARY);
    MONITORINFO info{sizeof(info)}; GetMonitorInfoW(monitor, &info);
    const int dpi = static_cast<int>(MonitorDpi(monitor));
    const RECT work = info.rcWork;
    const int workW = work.right - work.left, workH = work.bottom - work.top;
    // 1.36: always the default size for the text size (a dragged size is not kept). This is a first
    // guess; ApplyDefaultWindowSize sets the exact size once the controls exist.
    RECT frame{0, 0, MulDiv(kBaseClientW, dpi * g_settings.textSize / 100, 96), MulDiv(kBaseClientH, dpi * g_settings.textSize / 100, 96)};
    AdjustWindowRectExForDpi(&frame, style, FALSE, exStyle, static_cast<UINT>(dpi));
    int width = frame.right - frame.left;
    int height = frame.bottom - frame.top;
    width = std::min(width, workW * 9 / 10);
    height = std::min(height, workH * 9 / 10);
    const int inset = MulDiv(16, dpi, 96);
    int x = useSaved ? g_settings.windowX : work.right - width - inset;
    int y = useSaved ? g_settings.windowY : work.bottom - height - inset;
    x = std::clamp(x, static_cast<int>(work.left), static_cast<int>(work.right) - width);
    y = std::clamp(y, static_cast<int>(work.top), static_cast<int>(work.bottom) - height);
    return {x, y, x + width, y + height};
}

void ToggleOverlayShown() {
    g_settings.overlayShown = !g_settings.overlayShown;
    ScheduleSave();
    InvalidateRect(g_controls.showOverlay, nullptr, FALSE);
    RenderOverlay();
}


bool HandleCommand(HWND window, int id, int code, HWND control) {
    const bool click = code == BN_CLICKED || code == BN_DOUBLECLICKED;
    if (id >= kIdHdrModLinkFirst && id < kIdHdrModLinkFirst + kHdrModLinks) {
        const size_t index = static_cast<size_t>(id - kIdHdrModLinkFirst);
        // 1.50: only pages on the hosts the lists use (GitHub, Nexus Mods), never a file.
        if (click && index < g_hdrFound.size() && core::IsAllowedModLink(g_hdrFound[index].link) && !core::IsDownloadLink(g_hdrFound[index].link))
            OpenLink(g_hdrFound[index].link);
        return true;
    }
    if (TabIndexForId(id) >= 0 && click) {
        g_activeTab = TabIndexForId(id);
        // Each page's texts first, so it is laid out once. Another tool may have changed the G-SYNC settings.
        if (g_activeTab == kGsyncTab) { ReadGsync(); nv::RequestPresentMethodRead(); SyncGsyncControls(); }
        if (g_activeTab == kMotionTab) SyncMotionControls();
        if (g_activeTab == kHdrTab) OnHdrTabShown();
        ShowActiveTab();
        if (g_activeTab == kAnalyzerTab) { UpdateAnalyzerPage(true); ShowPendingVerificationReport(); }
        if (g_activeTab == kOverviewTab) UpdateLimiterUi();
        if (g_activeTab == kMotionTab) {
            // 1.98: a game that had one of these modes while they only measured: the warning, once a run. Declined, it stays check only.
            static bool asked = false;
            if (const auto mode = CurrentMotionMode(); core::MotionStrobes(mode) && !g_settings.motionStrobeWarned && !asked) {
                asked = true;
                if (ConfirmMotionFlicker(mode)) { ApplyMotion(); SyncMotionControls(); LayoutSettingsControls(window); }
            }
        }
        RenderOverlay();   // Preview while the Overlay tab is open.
        return true;
    }
    if (IsEngineId(id) && click) {
        SetLimiterEngine(id == kIdEngineFirst ? core::LimiterEngine::Live : id == kIdEngineFirst + 1 ? core::LimiterEngine::Driver : core::LimiterEngine::Game);
        return true;
    }
    if (IsPacingId(id) && click) {
        SetPacingPoint(id - kIdPacingFirst);
        return true;
    }
    if (IsModeId(id) && click) {
        const std::array<core::LimiterMode, 3> modes{core::LimiterMode::Off, core::LimiterMode::Recommended, core::LimiterMode::Manual};
        SetLimiterMode(modes[static_cast<size_t>(id - kIdModeFirst)]);
        return true;
    }
    if (IsCornerId(id) && click) {
        g_settings.corner = static_cast<Corner>(id - kIdCornerFirst);
        InvalidateAll(g_controls.corners);
        ScheduleSave(); RenderOverlay();
        return true;
    }
    if (IsDesignId(id) && click) {
        g_settings.overlayDesign = id - kIdDesignFirst;
        InvalidateAll(g_controls.designs);
        SyncOverlayStyleControls();
        ScheduleSave(); RenderOverlay();
        return true;
    }
    if (IsRateId(id) && click) {
        g_settings.overlayRate = id - kIdRateFirst;
        InvalidateAll(g_controls.rates);
        ScheduleSave();
        return true;
    }
    if (IsLayoutId(id) && click) {
        g_settings.overlayLayout = id - kIdLayoutFirst;
        SyncOverlayStyleControls();
        ScheduleSave(); RenderOverlay();
        return true;
    }
    if (IsSpanId(id) && click) {
        g_settings.graphSpan = std::array<int, 3>{5, 10, 20}[static_cast<size_t>(id - kIdSpanFirst)];
        InvalidateAll(g_controls.spans);
        ScheduleSave(); RenderOverlay();
        return true;
    }
    if (IsFpsSizeId(id) && click) {
        FpsLargeSetting() = id - kIdFpsSizeFirst == 1;
        InvalidateAll(g_controls.fpsSizes);
        ScheduleSave(); RenderOverlay();
        return true;
    }
    if (IsFlickerAppId(id) && click) { ToggleFlickerApp(id - kIdFlickerAppFirst); return true; }
    if ((id == kIdFlickerAdd || id == kIdFlickerRemove) && click && FlickerMenuClickSwallowed()) return true;
    if (id == kIdFlickerAdd && click) { AddFlickerApp(); return true; }
    if (id == kIdFlickerRemove && click) { PickFlickerAppToRemove(); return true; }
    if (IsLatencyShowId(id) && click) {
        if (IsSoftDisabled(id)) return true;   // No Reflex in this game: the tooltip says so.
        // Automatic, or any number of readings; clearing the last one goes back to Automatic.
        const int i = id - kIdLatencyShowFirst;
        g_settings.latencyShow = i == 0 ? 0 : g_settings.latencyShow ^ (1 << (i - 1));
        if (i > 0 && (g_settings.latencyShow & (1 << (i - 1))) && !g_settings.latencyInput &&
            core::LatencyNeedsInputTracking(static_cast<core::LatencyMetric>(i - 1))) {
            // PC latency, input lag and click lag need input measuring: picking one turns it on.
            SetLatencyInputTracking(true);
            InvalidateAll({g_controls.latencyInput, g_controls.overlayLatencyInput});
            UpdateLatencyPage();
        }
        if (!core::OsdShows(g_settings.overlayItems, OsdItem::Latency)) {   // Picking a reading shows the Latency item too.
            const core::OsdMask oldItems = g_settings.overlayItems;
            g_settings.overlayItems |= core::OsdBit(OsdItem::Latency);
            SwitchOverlayStyle(oldItems);
            InvalidateAll(g_controls.items); InvalidateAll(g_controls.groupAll); InvalidateAll(g_controls.presets);
        }
        InvalidateAll(g_controls.latencyShow);
        ScheduleSave(); RenderOverlay();
        return true;
    }
    if ((IsItemId(id) || IsGroupAllId(id) || IsPresetId(id)) && click) {
        if (IsSoftDisabled(id)) return true;   // Nothing generates frames in this game: the tooltip says so.
        const core::OsdMask oldItems = g_settings.overlayItems;
        if (IsItemId(id)) {
            g_settings.overlayItems ^= core::OsdBit(static_cast<OsdItem>(id - kIdItemFirst));
        } else if (IsGroupAllId(id)) {
            const int group = id - kIdGroupAllFirst;
            const core::OsdMask all = core::OsdGroupAllMask(static_cast<core::OsdGroup>(group), kOsdMotionOffered);
            // All on -> all off; some or none -> all on (power and voltage stay as they are).
            if (GroupAllState(group) == 1) g_settings.overlayItems &= ~all;
            else g_settings.overlayItems |= all;
        } else {
            g_settings.overlayItems = core::OsdPresetMask(static_cast<core::OsdPreset>(id - kIdPresetFirst));
        }
        if (!kOsdMotionOffered) g_settings.overlayItems = core::OsdTieMotion(g_settings.overlayItems);
        SwitchOverlayStyle(oldItems);
        InvalidateAll(g_controls.items); InvalidateAll(g_controls.groupAll); InvalidateAll(g_controls.presets);
        ScheduleSave(); RenderOverlay();
        return true;
    }
    if (IsSectionId(id) && click) {
        auto& open = g_sectionOpen[static_cast<size_t>(id - kIdSectionFirst)];
        open = !open;
        InvalidateRect(control, nullptr, FALSE);
        LayoutSettingsControls(window);
        if (open) {
            // Bring the opened section into view.
            RECT r{}, page{};
            GetWindowRect(control, &r);
            MapWindowPoints(nullptr, g_controls.pages[kSettingsTab], reinterpret_cast<POINT*>(&r), 2);
            GetClientRect(g_controls.pages[kSettingsTab], &page);
            const int sectionBottom = r.top + RowH() * 5;
            if (sectionBottom > page.bottom) ScrollPage(kSettingsTab, g_scroll[kSettingsTab] + std::min(sectionBottom - static_cast<int>(page.bottom), static_cast<int>(r.top)));
        }
        return true;
    }
    if (IsThemeId(id) && click) {
        g_settings.themeMode = id - kIdThemeFirst;
        g_settings.darkMode = ThemeIsDark();
        ApplyDarkMode();
        InvalidateAll({g_controls.themes[0], g_controls.themes[1], g_controls.themes[2]});
        SaveSettings();
        return true;
    }
    switch (id) {
    case kIdCapReadout: if (code == STN_CLICKED) BeginCapEdit(); return true;
    case kIdLimiterStatus:
        if (code == STN_CLICKED) { if (g_conflictCount && CurrentLimiterMode() != core::LimiterMode::Off) ShowOverlayCheck(); else ShowAntiCheatChoice(); }
        return true;
    case kIdGameName: if (code == STN_CLICKED) ShowAppPicker(); return true;
    case kIdNotGame: if (code == STN_CLICKED && ControlEnabled(g_controls.notGame)) NotAGameFromApp(); return true;   // Dimmed, not disabled (1.46).
    case kIdOpenProfiles:
        if (click) {
            std::error_code ec;
            std::filesystem::create_directories(AppProfilesFolder(), ec);
            ShellExecuteW(g_settingsWindow, L"open", ProfilesFolder().c_str(), nullptr, nullptr, SW_SHOWNORMAL);
        }
        return true;
    case kIdRestoreSettings: if (click) RestoreSettingsFromFolder(); return true;
    case kIdSettingsCopy: if (code == CBN_SELCHANGE) ChangeSettingsCopy(static_cast<int>(SendMessageW(control, CB_GETCURSEL, 0, 0))); return true;
    case kIdUninstall: if (click) StartUninstall(); return true;
    case kIdResetWindowSize:
        // The default size for the text size; the bottom-right corner stays, where Flatline opens.
        if (click) { ApplyDefaultWindowSize(window, true); ScrollFocusIntoView(); }
        return true;
    case kIdCapEdit: return true;
    case kIdPause: if (click) { if (g_monitoring) StopMonitoring(); else StartMonitoring(); } return true;
    case kIdExport: if (click) PromptExportReport(); return true;
    case kIdCheckOverlays: if (click) ShowOverlayCheck(); return true;
    case kIdShowOverlay: if (click) ToggleOverlayShown(); return true;
    case kIdOledShift:
        if (click) { g_settings.oledShift = !g_settings.oledShift; InvalidateRect(control, nullptr, FALSE); ScheduleSave(); RenderOverlay(); }
        return true;
    case kIdTileTheme:
        if (code == CBN_SELCHANGE) {
            // The list belongs to the style in use: Tiles' themes, or Classic's (Original first).
            const int index = static_cast<int>(SendMessageW(control, CB_GETCURSEL, 0, 0));
            const bool tiles = g_settings.overlayDesign == static_cast<int>(core::OsdDesign::Tiles);
            if (tiles) g_settings.overlayTheme = std::clamp(index, 0, core::kOsdThemeCount - 1);
            else g_settings.classicTheme = std::clamp(index, 0, core::kOsdThemeCount);
            const int theme = tiles ? g_settings.overlayTheme : g_settings.classicTheme - 1;
            if (theme >= 0 && core::OsdThemeIsBlack(static_cast<core::OsdTheme>(theme)) && g_settings.overlayOpacityPct < 100) {
                // OLED black means pure black: the background at 100% (the slider can still lower it).
                g_settings.overlayOpacityPct = 100;
                SendMessageW(g_controls.bgSlider, TBM_SETPOS, TRUE, 100);
                InvalidateRect(g_controls.bgSlider, nullptr, FALSE);
                SetSliderReadouts();
            }
            ScheduleSave(); RenderOverlay();
        }
        return true;
    case kIdCardsOnly:
        if (click) { g_settings.cardsOnly = !g_settings.cardsOnly; InvalidateRect(control, nullptr, FALSE); ScheduleSave(); RenderOverlay(); }
        return true;
    case kIdBrandColors:
        if (click) { g_settings.brandColors = !g_settings.brandColors; InvalidateRect(control, nullptr, FALSE); ScheduleSave(); RenderOverlay(); }
        return true;
    case kIdHwTitle:
        if (code == CBN_SELCHANGE) {
            g_settings.hwTitle = std::clamp(static_cast<int>(SendMessageW(control, CB_GETCURSEL, 0, 0)), 0, core::kOsdHwTitleCount - 1);
            ScheduleSave(); RenderOverlay();
        }
        return true;
    case kIdCompactRows:
        if (click) {
            bool& compact = g_settings.overlayLayout == 1 ? g_settings.compactTwo : g_settings.compactOne;
            compact = !compact;
            InvalidateRect(control, nullptr, FALSE);
            ScheduleSave(); RenderOverlay();
        }
        return true;
    case kIdResetItems:
        if (click) {
            g_settings.overlayItems = core::kOsdDefaultItems;
            g_settings.overlayMargin = kDefaultOverlayMargin;
            g_settings.graphSpan = kDefaultGraphSpan;
            g_settings.overlayStyles = Settings{}.overlayStyles;
            g_settings.compactOne = false; g_settings.compactTwo = true; g_settings.fpsLarge = true; g_settings.fpsOnlyLarge = false;
            {
                const Settings defaults;
                g_settings.classicTheme = defaults.classicTheme; g_settings.cardsOnly = defaults.cardsOnly; g_settings.hwTitle = defaults.hwTitle;
                g_settings.brandColors = defaults.brandColors; g_settings.groupScale = defaults.groupScale; g_settings.latencyShow = defaults.latencyShow;
                SendMessageW(g_controls.hwTitle, CB_SETCURSEL, static_cast<WPARAM>(g_settings.hwTitle), 0);
                for (size_t g = 0; g < g_controls.groupScales.size(); ++g) {
                    SendMessageW(g_controls.groupScales[g], TBM_SETPOS, TRUE, g_settings.groupScale[g]);
                    InvalidateRect(g_controls.groupScales[g], nullptr, FALSE);
                }
                InvalidateAll({g_controls.cardsOnly, g_controls.brandColors, g_controls.hwTitle});
                InvalidateAll(g_controls.latencyShow);
            }
            {
                const auto& st = g_settings.overlayStyles[static_cast<size_t>(core::OsdStyleSlot(g_settings.overlayItems))];
                g_settings.overlayPt = st.pt; g_settings.overlayOpacityPct = st.opacityPct; g_settings.overlayLayout = st.layout;
            }
            SyncOverlayStyleControls();
            SendMessageW(g_controls.marginSlider, TBM_SETPOS, TRUE, g_settings.overlayMargin);
            SendMessageW(g_controls.textSlider, TBM_SETPOS, TRUE, g_settings.overlayPt);
            SendMessageW(g_controls.bgSlider, TBM_SETPOS, TRUE, g_settings.overlayOpacityPct);
            InvalidateAll({g_controls.marginSlider, g_controls.textSlider, g_controls.bgSlider});
            SetSliderReadouts();
            InvalidateAll(g_controls.items); InvalidateAll(g_controls.spans);
            InvalidateAll(g_controls.groupAll); InvalidateAll(g_controls.presets);
            ScheduleSave(); RenderOverlay();
        }
        return true;
    case kIdVerify: if (click) StartVerification(); return true;
    case kIdExportCsv: if (click) ExportFramesCsv(); return true;
    case kIdSessionLog: if (click) OpenSessionLogFolder(); return true;
    case kIdNewSession:
        if (click) {
            if (g_verifyProcess) AbortVerification(L"Verification stopped: a new session was started.");
            EndSession(); g_analyzerMessage = L"New session started. The previous one was saved to the session log.";
            UpdateAnalyzerPage(true);
        }
        return true;
    case kIdLatencyHeader:
        if (click) { g_latencyOpen = !g_latencyOpen; InvalidateRect(control, nullptr, FALSE); LayoutSettingsControls(window); }
        return true;
    case kIdLatencyInput:
    case kIdOverlayLatencyInput:
        if (click) {
            SetLatencyInputTracking(!g_settings.latencyInput);
            InvalidateAll({g_controls.latencyInput, g_controls.overlayLatencyInput});
            ScheduleSave(); UpdateLatencyPage();
        }
        return true;
    case kIdLatencyBefore: if (click) { StartLatencyRecording(0); UpdateLatencyPage(); } return true;
    case kIdLatencyAfter: if (click) { StartLatencyRecording(1); UpdateLatencyPage(); } return true;
    case kIdLatencyClear: if (click) { ResetLatencyComparison(); UpdateLatencyPage(); } return true;
    case kIdPresentationHeader:
        if (click) { g_presentationOpen = !g_presentationOpen; SetWindowTextW(control, L"Presentation"); InvalidateRect(control, nullptr, FALSE); LayoutSettingsControls(window); }
        return true;
    case kIdStartWithWindows:
        if (click) {
            if (!g_startWithWindows && StartupFolderOpenToAll()) {
                if (AskStartupPlace(false)) return true;   // Moving: this copy closes.
            } else if (!SetStartWithWindows(!g_startWithWindows)) StartupTaskRefused();
            InvalidateRect(control, nullptr, FALSE);
        }
        return true;
    case kIdCloseToTray: if (click) { g_settings.closeToTray = !g_settings.closeToTray; InvalidateRect(control, nullptr, FALSE); SaveSettings(); } return true;
    case kIdMotionMode:
        if (code == CBN_SELCHANGE) {
            const int index = static_cast<int>(SendMessageW(control, CB_GETCURSEL, 0, 0));
            if (index >= 0 && index < static_cast<int>(kMotionModes.size())) SetMotionMode(kMotionModes[static_cast<size_t>(index)]);
        }
        return true;
    case kIdMotionRate:
        if (code == CBN_SELCHANGE) SetMotionRate(static_cast<int>(SendMessageW(control, CB_GETCURSEL, 0, 0)));
        return true;
    case kIdMotionGamma:
        if (code == CBN_SELCHANGE) {
            const int index = static_cast<int>(SendMessageW(control, CB_GETCURSEL, 0, 0));
            if (index >= 0 && index < static_cast<int>(kMotionGammas.size())) { g_settings.motionGamma = kMotionGammas[static_cast<size_t>(index)]; ScheduleSave(); ApplyMotion(); }
        }
        return true;
    case kIdMotionScan:
        if (code == CBN_SELCHANGE) {
            const int index = static_cast<int>(SendMessageW(control, CB_GETCURSEL, 0, 0));
            if (index >= 0 && index < core::kCrtScanCount) { g_settings.motionCrtScan = index; ScheduleSave(); ApplyMotion(); SyncMotionControls(); LayoutSettingsControls(window); }
        }
        return true;
    case kIdMotionPanel:
        if (code == CBN_SELCHANGE) {
            const int index = static_cast<int>(SendMessageW(control, CB_GETCURSEL, 0, 0));
            if (index == 0 || index == 1) { g_settings.motionPanel = index == 0 ? kMotionPanelOled : kMotionPanelLcd; ScheduleSave(); ApplyMotion(); SyncMotionControls(); LayoutSettingsControls(window); }
        }
        return true;
    case kIdMotionCompare: if (click) { g_settings.motionCompare = !g_settings.motionCompare; InvalidateRect(control, nullptr, FALSE); ScheduleSave(); ApplyMotion(); } return true;
    case kIdMotionTest: if (click) OpenMotionTest(); return true;
    case kIdMotionStrobeSetup: if (click) SetUpDisplayStrobe(); return true;
    case kIdMotionGamesOff: if (click) MotionGamesOffMenu(); return true;
    case kIdHdrCalibrate: if (click) OpenLink(L"ms-windows-store://pdp/?ProductId=9N7F2SM5D1LR"); return true;   // Windows HDR Calibration.
    case kIdHdrWindowsSettings: if (click) OpenLink(L"ms-settings:display-hdr"); return true;
    case kIdHdrFind: if (click) FindHdrMods(); return true;
    case kIdPresetImport: if (click) ImportReShadePresetFile(); return true;
    case kIdHdrFixOn: if (click) { ToggleHdrRule(&core::GameRule::hdrFix, L"The HDR fix", SaveHdrFixRule); SyncHdrControls(); LayoutSettingsControls(window); } return true;
    case kIdHdrFixBlack: if (click) { SaveHdrFixRule([](core::GameRule& r) { r.hdrBlackFloor = !r.hdrBlackFloor; }); SyncHdrControls(); } return true;
    case kIdHdrFixTonemap: if (click) { SaveHdrFixRule([](core::GameRule& r) { r.hdrTonemap = !r.hdrTonemap; }); SyncHdrControls(); LayoutSettingsControls(window); } return true;
    case kIdHdrFixCompare: if (click) { g_hdrFixCompare = !g_hdrFixCompare; InvalidateRect(control, nullptr, FALSE); ApplyHdrFix(); } return true;
    case kIdHdrFixGamePeak:
        if (code == CBN_SELCHANGE) {
            const int index = static_cast<int>(SendMessageW(control, CB_GETCURSEL, 0, 0));
            const int nits = index <= 0 ? 0 : index == 1 ? kHdrGamePeakDisplay : kHdrGamePeaks[std::min<size_t>(static_cast<size_t>(index - 2), kHdrGamePeaks.size() - 1)];
            SaveHdrFixRule([nits](core::GameRule& r) { r.hdrGamePeakNits = nits; });
            SyncHdrControls();
            LayoutSettingsControls(window);
        }
        return true;
    case kIdSdrHdrOn: if (click) { ToggleHdrRule(&core::GameRule::sdrHdr, L"SDR to HDR", SaveSdrHdrRule); SyncHdrControls(); LayoutSettingsControls(window); } return true;
    case kIdSdrHdrLimit: if (click) { SaveSdrHdrRule([](core::GameRule& r) { r.sdrHdrLimit = !r.sdrHdrLimit; }); SyncHdrControls(); } return true;
    case kIdSdrHdrSrgb: if (click) { SaveSdrHdrRule([](core::GameRule& r) { r.sdrHdrSrgb = !r.sdrHdrSrgb; }); SyncHdrControls(); } return true;
    case kIdSdrHdrHighlights:
        if (code == CBN_SELCHANGE) {
            const int index = std::clamp(static_cast<int>(SendMessageW(control, CB_GETCURSEL, 0, 0)), 0, 2);
            SaveSdrHdrRule([index](core::GameRule& r) { r.sdrHdrHighlights = index; });
            SyncHdrControls();
            LayoutSettingsControls(window);
        }
        return true;
    case kIdCapNewGames: if (click) { g_settings.capNewGames = !g_settings.capNewGames; InvalidateRect(control, nullptr, FALSE); SaveSettings(); UpdateLimiterUi(); } return true;
    case kIdGpuCut: if (click) { g_settings.gpuCut = !g_settings.gpuCut; InvalidateRect(control, nullptr, FALSE); SaveSettings(); ApplyGpuCut(); UpdateLimiterUi(); } return true;
    case kIdPowerOverlayAlert: if (click) { g_settings.powerOverlayAlert = !g_settings.powerOverlayAlert; InvalidateRect(control, nullptr, FALSE); SaveSettings(); RenderOverlay(); } return true;
    case kIdPowerAlertDelay: case kIdPowerCapDelay: case kIdPowerCloseDelay: case kIdPowerCountdown:
        if (code == CBN_SELCHANGE) {
            const size_t index = static_cast<size_t>(std::max(0, static_cast<int>(SendMessageW(control, CB_GETCURSEL, 0, 0))));
            auto pick = [&](const auto& values, int& target) { if (index < values.size()) target = values[index]; };
            if (id == kIdPowerAlertDelay) pick(kPowerAlertDelays, g_settings.powerAlertDelay);
            else if (id == kIdPowerCapDelay) pick(kPowerCapDelays, g_settings.powerCapDelay);
            else if (id == kIdPowerCloseDelay) pick(kPowerCloseDelays, g_settings.powerCloseDelay);
            else pick(kPowerCountdowns, g_settings.powerCountdown);
            SaveSettings();
        }
        return true;
    case kIdPowerSound: if (click) { g_settings.powerSound = !g_settings.powerSound; InvalidateRect(control, nullptr, FALSE); SaveSettings(); } return true;
    case kIdPowerCapGuard:
        if (click) {
            g_settings.powerCapGuard = !g_settings.powerCapGuard;
            if (!g_settings.powerCapGuard && g_power.capPid) { g_power.capPid = 0; ApplyLiveCap(); }
            InvalidateRect(control, nullptr, FALSE); SaveSettings(); LayoutSettingsControls(window); RenderOverlay();
        }
        return true;
    case kIdPowerClose:
        if (click) {
            g_settings.powerCloseGuard = !g_settings.powerCloseGuard;
            if (!g_settings.powerCloseGuard) { g_power.closeAt = 0; g_power.closePid = 0; }
            InvalidateRect(control, nullptr, FALSE); SaveSettings(); LayoutSettingsControls(window); RenderOverlay();
        }
        return true;
    case kIdPowerYellow: case kIdPowerRed: case kIdPowerAlert:
        if (code == CBN_SELCHANGE) {
            const int index = static_cast<int>(SendMessageW(control, CB_GETCURSEL, 0, 0));
            int& target = id == kIdPowerYellow ? g_settings.powerYellowW : id == kIdPowerRed ? g_settings.powerRedW : g_settings.powerAlertW;
            if (index >= 0 && index < static_cast<int>(kPowerAlertValues.size())) target = kPowerAlertValues[static_cast<size_t>(index)];
            const DWORD capPid = g_power.capPid;   // A lowered cap stays until the game exits or the shortcut undoes it.
            g_power = PowerGuard{};
            g_power.capPid = capPid;
            SaveSettings(); LayoutSettingsControls(window); RenderOverlay();
        }
        return true;
    case kIdPowerCapFps:
        if (code == CBN_SELCHANGE) {
            const int index = static_cast<int>(SendMessageW(control, CB_GETCURSEL, 0, 0));
            if (index >= 0 && index < static_cast<int>(kPowerCapValues.size())) g_settings.powerCapFps = kPowerCapValues[static_cast<size_t>(index)];
            SaveSettings();
            if (g_power.capPid) ApplyLiveCap();
            RenderOverlay();
        }
        return true;
    case kIdGsyncComboFirst: case kIdGsyncComboFirst + 1: case kIdGsyncComboFirst + 2: case kIdGsyncComboFirst + 3: case kIdGsyncComboFirst + 4:
        static_assert(core::kGsyncTweakCount == 5, "one case per G-SYNC list");
        if (code == CBN_SELCHANGE) ApplyGsyncChoice(static_cast<size_t>(id - kIdGsyncComboFirst), static_cast<int>(SendMessageW(control, CB_GETCURSEL, 0, 0)));
        return true;
    case kIdAntiCheatEngine:
        if (code == CBN_SELCHANGE) {
            g_settings.antiCheatEngine = SendMessageW(control, CB_GETCURSEL, 0, 0) == 1 ? static_cast<int>(core::LimiterEngine::Game) : static_cast<int>(core::LimiterEngine::Driver);
            SaveSettings();
            g_targetWatch.Reset();
            g_liveDriverCleared = false;
            g_limiterRequestedFps = 0;
            if (g_monitoring) LimiterTick(); else UpdateLimiterUi();
            RenderOverlay();
        }
        return true;
    case kIdReportAction:
        if (code == CBN_SELCHANGE) { g_settings.reportGameAction = std::clamp(static_cast<int>(SendMessageW(control, CB_GETCURSEL, 0, 0)), 0, 2); SaveSettings(); }
        return true;
    case kIdRenderScale:
        if (code == CBN_SELCHANGE) {
            const int index = static_cast<int>(SendMessageW(control, CB_GETCURSEL, 0, 0));
            if (index >= 0 && index < static_cast<int>(kRenderScaleValues.size())) g_settings.knownRenderScalePercent = kRenderScaleValues[static_cast<size_t>(index)];
            SaveSettings();
            if (g_monitoring) SampleForeground();
        }
        return true;
    case kIdExclusions:
        if (code == EN_KILLFOCUS) { g_settings.exclusions = ControlText(control); SaveSettings(); if (g_monitoring) SampleForeground(); }
        return true;
    case kIdBrowseExe: if (click) BrowseListedProcess(false); return true;
    case kIdAllow:
        if (code == EN_KILLFOCUS) { g_settings.alwaysGames = ControlText(control); SaveSettings(); if (g_monitoring) SampleForeground(); }
        return true;
    case kIdBrowseAllow: if (click) BrowseListedProcess(true); return true;
    case kIdShowBuiltIn: if (click) ShowBuiltInList(); return true;
    case kIdReportBrowse: if (click) BrowseReportFolder(); return true;
    case kIdReportOpen: if (click) OpenReportFolder(); return true;
    case kIdReportDelete: if (click) DeleteAllReports(); return true;
    case kIdRemoveCaps: if (click) RestoreDriverSettings(); return true;
    case kIdGsyncRestart: if (click) RestartGraphicsDriver(); return true;
    case kIdGsyncApplyAgain: if (click) ApplyGsyncAgain(); return true;
    case kIdGsyncDefaults: if (click) RestoreGsyncDefaults(); return true;
    case kIdUpdateLink: if (code == STN_CLICKED && ControlEnabled(g_controls.updateLink)) CheckForUpdates(); return true;
    case kIdAboutAuto: if (click) ToggleAutoUpdateCheck(); return true;
    case kIdAboutAdmin: if (click) ShowAdminReasons(); return true;
    case kIdExpOverlayBlock: if (click) ToggleOverlayBlock(); return true;
    case kIdExpOverlayChoose: if (click) ChooseOverlays(); return true;
    case kIdExpBgApps: if (click) ToggleBackgroundApps(); return true;
    case kIdPresentLayered: if (click) TogglePresentMethod(); return true;
    case kIdAmdCap:
        if (click) {
            SetExpValue(kExpAmdCap, ExpOn(kExpAmdCap) ? L"" : L"1");
            InvalidateRect(control, nullptr, FALSE);
            SaveSettings();
            LimiterTick();
        }
        return true;
    case kIdLoadCap: if (click) SaveLoadCapRule([](core::GameRule& rule) { rule.loadCap = !rule.loadCap; }); return true;
    case kIdLoadCapLow:
        if (code == CBN_SELCHANGE) {
            const auto fps = static_cast<int>(SendMessageW(control, CB_GETITEMDATA, static_cast<WPARAM>(SendMessageW(control, CB_GETCURSEL, 0, 0)), 0));
            SaveLoadCapRule([fps](core::GameRule& rule) { rule.loadCapLow = fps; });
        }
        return true;
    case kIdExpMotion: if (click) ToggleExpMotion(); return true;
    case kIdInGameKeysOn: if (click) ToggleInGameKeys(); return true;
    case kIdHdrSwitch: if (click) ToggleWindowsHdr(); return true;
    case kIdExpBgChoose: if (click) ChooseBackgroundApps(); return true;
    case kIdExpCompare: if (click) ShowBeforeAfter(); return true;
    case kIdAboutChannel: if (code == CBN_SELCHANGE) ChangeUpdateChannel(static_cast<int>(SendMessageW(control, CB_GETCURSEL, 0, 0))); return true;
    case kIdGuideFirst: case kIdGuideFirst + 1: case kIdGuideFirst + 2: case kIdGuideFirst + 3: case kIdGuideFirst + 4:
        if (code == STN_CLICKED) OpenLink(core::GuideUrl(updater::kRepo, static_cast<core::Guide>(id - kIdGuideFirst)));
        return true;
    case kIdAboutSource: if (code == STN_CLICKED) OpenLink(L"https://github.com/" + std::wstring(updater::kRepo)); return true;
    case kIdAboutSupport: if (click) OpenLink(kSupportUrl); return true;
    case kIdAboutCreditsToggle:
        if (code == STN_CLICKED) {
            g_creditsOpen = !g_creditsOpen;
            SetWindowTextW(g_controls.aboutCreditsToggle, g_creditsOpen ? L"Hide credits" : L"Show credits");
            LayoutScrollPage(kSettingsTab);
        }
        return true;
    case kIdAboutFeedback: if (code == STN_CLICKED) OpenLink(FeedbackLink()); return true;
    case kIdAboutLicense:
    case kIdAboutNotices:
        if (code == STN_CLICKED) {
            const auto file = ExeFolder() / (id == kIdAboutLicense ? L"Flatline-LICENSE.txt" : L"THIRD-PARTY-NOTICES.txt");
            if (!spikebuster::hdr::OpenTextFile(file))
                spikebuster::dialogs::ThemedMessageBox(g_settingsWindow, (L"Flatline couldn't open this file. It is here:\n\n" + file.wstring()).c_str(), kAppName, MB_OK | MB_ICONINFORMATION);
        }
        return true;
    case 2006:   // From the tray: the answer shows on the Overview.
        g_activeTab = kOverviewTab;
        ShowActiveTab();
        ShowSettings();
        CheckForUpdates();
        return true;
    case 2007: NotAGameFromApp(); return true;
    case 2001: ShowSettings(); return true;
    case 2002: ToggleOverlayShown(); return true;
    case 2003: DestroyWindow(window); return true;
    case 2004: PromptExportReport(); return true;
    case 2005: if (g_monitoring) StopMonitoring(); else StartMonitoring(); return true;
    default: return false;
    }
}

// Sliders apply while they move; files are written once they settle.
void HandleSlider(HWND slider, int code) {
    auto& c = g_controls;
    int position = static_cast<int>(SendMessageW(slider, TBM_GETPOS, 0, 0));
    auto snap = [&](int step) {
        const int snapped = (position + step / 2) / step * step;
        if (snapped != position) { position = snapped; SendMessageW(slider, TBM_SETPOS, TRUE, position); }
    };
    if (slider == c.textSizeSlider) {
        // 1.73: the readout follows the thumb; the window resizes when it is let go (it would move under the mouse otherwise).
        position = std::clamp(position, 0, static_cast<int>(kTextSizes.size()) - 1);
        SetTextIfChanged(c.textSizeReadout, std::to_wstring(kTextSizes[static_cast<size_t>(position)]) + L"%");
        if ((code == TB_ENDTRACK || code == TB_THUMBPOSITION) && kTextSizes[static_cast<size_t>(position)] != g_settings.textSize) {
            g_settings.textSize = kTextSizes[static_cast<size_t>(position)];
            SaveSettings();
            // The new size at once; the window keeps its bottom-right corner, where Flatline opens.
            ApplyDefaultWindowSize(g_settingsWindow, true);
            ScrollFocusIntoView();
        }
        return;
    }
    if (slider == c.capSlider) {
        SwitchToManualCap(position);   // 1.38: moving the slider means "my own cap".
        g_capPreviewFps = position;
        SetTextIfChanged(c.capReadout, std::to_wstring(position) + L" fps");
        ApplyLiveCap();   // The live limiter follows the slider while it moves.
        if (code == TB_ENDTRACK || code == TB_THUMBPOSITION) CommitManualCap(position);
        else SetTimer(g_settingsWindow, kCapCommitTimer, 400, nullptr);
        return;
    }
    if (slider == c.motionGain) {
        // Saved as the default (0) when it sits on the default, so the default follows the frame rate.
        const auto mode = CurrentMotionMode();
        if (!core::MotionStrobes(mode)) return;
        const auto rate = CurrentMotionRate();
        const double ratio = rate.ratio > 0 ? rate.ratio : 2.0;
        const int standard = static_cast<int>(std::lround(core::MotionDefaultGain(mode, ratio, false) * 100.0));
        MotionGainSetting(mode) = position == standard ? 0 : position;
        SetTextIfChanged(c.motionGainReadout, std::to_wstring(position) + L"%");
        ApplyMotion();
        ScheduleSave();
        return;
    }
    if (slider == c.hdrFixPeak || slider == c.hdrFixGain) {
        // 1.42: saved for the game; the peak at the right end means "the display's own" (0).
        const bool peak = slider == c.hdrFixPeak;
        snap(peak ? 50 : 5);
        const int maxPeak = HdrDisplayPeak();
        if (peak && position > maxPeak - 25) position = maxPeak;
        if (!LimiterHasGame()) return;
        auto rule = RuleFor(g_limiterExe);
        if (peak) rule.hdrPeakNits = position >= maxPeak ? 0 : position;
        else rule.hdrBrightness = std::clamp(position, 50, 200);
        g_gameRules.Set(g_limiterExe, rule);
        ApplyHdrFix();   // The game follows the slider while it moves.
        if (code == TB_ENDTRACK || code == TB_THUMBPOSITION) SaveGameRules();
        else ScheduleSave();
        SyncHdrFixControls();
        return;
    }
    if (slider == c.sdrHdrPeak) {
        // 1.43: saved for the game.
        snap(50);
        if (!LimiterHasGame()) return;
        auto rule = RuleFor(g_limiterExe);
        rule.sdrHdrPeakNits = core::SdrHdrPeakFor(position, HdrDisplayPeak());
        g_gameRules.Set(g_limiterExe, rule);
        ApplySdrHdr();   // The game follows the slider while it moves.
        if (code == TB_ENDTRACK || code == TB_THUMBPOSITION) SaveGameRules();
        else ScheduleSave();
        SyncSdrHdrControls();
        return;
    }
    if (slider == c.marginSlider) { snap(2); g_settings.overlayMargin = position; }
    else if (slider == c.textSlider) g_settings.overlayPt = position;
    else if (slider == c.bgSlider) { snap(5); g_settings.overlayOpacityPct = position; }
    else if (slider == c.vrrSlider) g_settings.vrrMinHz = position;
    else if (auto it = std::find(c.groupScales.begin(), c.groupScales.end(), slider); it != c.groupScales.end()) {
        snap(core::kOsdGroupScaleStep);
        g_settings.groupScale[static_cast<size_t>(it - c.groupScales.begin())] = std::clamp(position, core::kOsdGroupScaleMin, core::kOsdGroupScaleMax);
    }
    else return;
    SetSliderReadouts();
    ScheduleSave();
    if (slider != c.vrrSlider) RenderOverlay();
}

HBRUSH ColorStatic(HDC dc, HWND control) {
    auto& c = g_controls;
    if (std::find(c.groupLines.begin(), c.groupLines.end(), control) != c.groupLines.end()) {
        static HBRUSH lineBrush{};
        static COLORREF lineColor = CLR_INVALID;
        if (lineColor != BorderColor()) { if (lineBrush) DeleteObject(lineBrush); lineColor = BorderColor(); lineBrush = CreateSolidBrush(lineColor); }
        return lineBrush;
    }
    COLORREF color = TextColor();
    if (control == c.limiterStatus) color = LimiterStateColor(true);
    else if (control == c.capReadout && ManualModeActive()) color = AccentColor();
    else if (control == c.presentationGrade || control == c.presentationValues[0]) {
        const auto grade = GradePresentation(g_snapshot);
        color = grade == PresentationGrade::Best ? FlickerRiskColorOnPage(core::FlickerRisk::Low) :
                grade == PresentationGrade::Good ? FlickerRiskColorOnPage(core::FlickerRisk::Moderate) :
                grade == PresentationGrade::Poor ? FlickerRiskColorOnPage(core::FlickerRisk::High) : MutedColor();
    } else if (control == c.gameName && !g_snapshot.valid) color = MutedColor();
    else if (std::find(g_links.begin(), g_links.end(), control) != g_links.end()) color = AccentColor();
    else if (control == c.motionWarning || control == c.hdrWarnings || control == c.hdrModsWarnings) color = FlickerRiskColorOnPage(core::FlickerRisk::Moderate);
    else if (control == c.motionStatus) {
        const auto live = pc::Status();
        const bool wanted = CurrentMotionMode() != core::MotionMode::Off && LimiterGameRunning();
        color = !wanted ? MutedColor()
              : g_osdPreviewMode ? FlickerRiskColorOnPage(core::FlickerRisk::Low)
              : MotionRunning(live) && live.motionState == core::MotionState::Running ? FlickerRiskColorOnPage(core::FlickerRisk::Low)
              : live.motionState == core::MotionState::Paused ? FlickerRiskColorOnPage(core::FlickerRisk::Moderate)
              : live.motionState == core::MotionState::Unsupported || live.motionState == core::MotionState::Failed || live.state == pc::HostState::Blocked || live.state == pc::HostState::Failed
                    ? FlickerRiskColorOnPage(core::FlickerRisk::High) : TextColor();
    }
    else if (control == c.pacingLabel && !IsWindowEnabled(c.pacings[0])) color = DisabledColor();   // Dims with its row.
    else if (std::find(g_mutedText.begin(), g_mutedText.end(), control) != g_mutedText.end()) color = MutedColor();
    if (!ControlEnabled(control)) color = DisabledColor();   // Labels dim this way, never disabled (EnableControl).
    SetTextColor(dc, color);
    SetBkColor(dc, PageBg());
    SetBkMode(dc, TRANSPARENT);
    return g_pageBrush;
}

// What is only in memory until Flatline closes: the window's place, a list still being typed, a change waiting for kSaveTimer.
void SaveOpenEdits(HWND window) {
    RememberWindowPlacement(window);
    if (g_controls.exclusions) g_settings.exclusions = ControlText(g_controls.exclusions);
    if (g_controls.allow) g_settings.alwaysGames = ControlText(g_controls.allow);
    KillTimer(window, kSaveTimer);
    SaveSettings();
}

void EndSessionWithLastFrames() {
    if (g_monitoring) {
        auto batch = spikebuster::TakePresentationFrames();
        if (batch.processId == g_sessionPid) AddMeasuredFrames(batch.processId, batch.frames);
    }
    EndSession();
}

LRESULT CALLBACK SettingsProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam) {
    if (kTaskbarCreated && message == kTaskbarCreated && !g_osdPreviewMode) { PutTrayIconBack(); return 0; }
    switch (message) {
    case WM_CREATE:
        // 1.65: the driver backup files must be known before the pages read them (Apps that flicker showed every
        // saved app unchecked because its list was read before the driver worker set this path).
        spikebuster::nvidia::SetBackupFile(DriverBackupPath());
        CreateSettingsControls(window);
        if (g_osdPreviewMode) return 0;   // Pictures only: no driver, tray, sensors or monitoring.
        spikebuster::nvidia::StartDrsWorker(window, kDrsResultMessage, DriverBackupPath());
        ChangeWindowMessageFilterEx(window, kTaskbarCreated, MSGFLT_ALLOW, nullptr);   // Explorer isn't an administrator.
        AddTrayIcon();
        spikebuster::sensors::Start();
        StartMonitoring();
        return 0;
    case kDrsResultMessage:
        HandleDrsResults();
        return 0;
    case kReflexScanMessage:
        HandleReflexScan(static_cast<DWORD>(wParam));
        return 0;
    case WM_ERASEBKGND: {
        RECT rect{}; GetClientRect(window, &rect);
        FillRect(reinterpret_cast<HDC>(wParam), &rect, g_pageBrush ? g_pageBrush : static_cast<HBRUSH>(GetStockObject(BLACK_BRUSH)));
        return 1;
    }
    case WM_GETMINMAXINFO: {
        auto* info = reinterpret_cast<MINMAXINFO*>(lParam);
        if (g_zoomFollowsWidth && g_controls.tabs[0] && !g_forcedUiDpi) {
            // 1.36: the width sets the zoom (80% to what fits the screen); the height is free down to a few rows.
            const SIZE extra = FrameExtra(window);
            info->ptMinTrackSize.x = MulDiv(BaseClientWidth(), MinUiZoom(), 100) + extra.cx;
            info->ptMinTrackSize.y = MulDiv(SmallestClientHeight(), MinUiZoom(), g_uiZoom) + extra.cy;
            info->ptMaxTrackSize.x = MulDiv(BaseClientWidth(), MaxUiZoom(window), 100) + extra.cx;
            return 0;
        }
        const UINT dpi = g_settingsWindow ? g_windowDpi : GetDpiForWindow(window);
        const SIZE minimum = MinimumClientSize();
        const DWORD style = static_cast<DWORD>(GetWindowLongPtrW(window, GWL_STYLE)), exStyle = static_cast<DWORD>(GetWindowLongPtrW(window, GWL_EXSTYLE));
        RECT frame{0, 0, minimum.cx, minimum.cy};
        AdjustWindowRectExForDpi(&frame, style, FALSE, exStyle, dpi ? dpi : 96);
        info->ptMinTrackSize.x = frame.right - frame.left;
        info->ptMinTrackSize.y = frame.bottom - frame.top;
        RECT widest{0, 0, std::max(static_cast<int>(minimum.cx), MulDiv(640, static_cast<int>(dpi ? dpi : 96), 96)), 0};
        AdjustWindowRectExForDpi(&widest, style, FALSE, exStyle, dpi ? dpi : 96);
        info->ptMaxTrackSize.x = widest.right - widest.left;
        if (g_forcedUiDpi) { info->ptMaxTrackSize.x = 4000; info->ptMaxTrackSize.y = 4000; }   // --osd-preview at 300% on a small screen.
        return 0;
    }
    case WM_ENTERSIZEMOVE: {
        RECT client{}; GetClientRect(window, &client);
        g_sizingStartZoom = g_uiZoom; g_sizingStartH = client.bottom;
        break;
    }
    // Dragging an edge or the grip (1.36): the width sets the size of everything, as in Phosphor.
    // Left or right edge: the window keeps its shape. Top or bottom edge: only the height changes
    // (more or less of the page). A corner: both, the height following the pointer.
    case WM_SIZING: {
        if (!g_zoomFollowsWidth || !g_controls.tabs[0] || g_forcedUiDpi) break;
        auto* r = reinterpret_cast<RECT*>(lParam);
        const int edge = static_cast<int>(wParam);
        const SIZE extra = FrameExtra(window);
        const RECT work = WorkAreaOf(window);
        const bool vertical = edge == WMSZ_TOP || edge == WMSZ_BOTTOM, sides = edge == WMSZ_LEFT || edge == WMSZ_RIGHT;
        const int zoom = vertical ? g_uiZoom : ZoomForClientWidth(window, r->right - r->left - extra.cx);
        const int clientW = MulDiv(BaseClientWidth(), zoom, 100);
        int clientH = sides && g_sizingStartH > 0 ? MulDiv(g_sizingStartH, zoom, std::max(1, g_sizingStartZoom)) : r->bottom - r->top - extra.cy;
        const int minH = MulDiv(SmallestClientHeight(), zoom, g_uiZoom);
        clientH = std::clamp(clientH, minH, std::max(minH, static_cast<int>(work.bottom - work.top - extra.cy)));
        const int w = clientW + extra.cx, h = clientH + extra.cy;
        if (edge == WMSZ_LEFT || edge == WMSZ_TOPLEFT || edge == WMSZ_BOTTOMLEFT) r->left = r->right - w; else r->right = r->left + w;
        if (edge == WMSZ_TOP || edge == WMSZ_TOPLEFT || edge == WMSZ_TOPRIGHT) r->top = r->bottom - h; else r->bottom = r->top + h;
        return TRUE;
    }
    case WM_SIZE:
        if (wParam != SIZE_MINIMIZED) {
            bool zoomed = false;
            if (g_zoomFollowsWidth && g_controls.tabs[0] && !g_forcedUiDpi && LOWORD(lParam) > 0) {
                const int zoom = ZoomForClientWidth(window, LOWORD(lParam));
                if (zoom != g_uiZoom) { ApplyUiZoom(zoom); zoomed = true; }
            }
            LayoutSettingsControls(window);
            if (zoomed) RedrawWindow(window, nullptr, nullptr, RDW_INVALIDATE | RDW_ALLCHILDREN | RDW_ERASE);
            else InvalidateRect(window, nullptr, TRUE);   // The grip moved (children are clipped, so only the gaps repaint).
        }
        return 0;
    case WM_PAINT: {
        PAINTSTRUCT paint{};
        HDC dc = BeginPaint(window, &paint);
        PaintSizeGrip(window, dc);
        EndPaint(window, &paint);
        return 0;
    }
    case WM_NCHITTEST: {
        const LRESULT hit = DefWindowProcW(window, message, wParam, lParam);
        if (hit == HTCLIENT) {
            POINT point{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
            ScreenToClient(window, &point);
            const RECT grip = SizeGripRect(window);
            if (PtInRect(&grip, point)) return HTBOTTOMRIGHT;
        }
        return hit;
    }
    case WM_NCMOUSEMOVE: {
        // The grip lights up under the pointer, and dims again when it leaves.
        TRACKMOUSEEVENT track{sizeof(track), TME_LEAVE | TME_NONCLIENT, window, 0};
        TrackMouseEvent(&track);
        const RECT grip = SizeGripRect(window); InvalidateRect(window, &grip, TRUE);
        break;
    }
    case WM_NCMOUSELEAVE: {
        const RECT grip = SizeGripRect(window); InvalidateRect(window, &grip, TRUE);
        break;
    }
    case WM_MEASUREITEM: {
        auto* measure = reinterpret_cast<MEASUREITEMSTRUCT*>(lParam);
        if (measure->CtlType == ODT_COMBOBOX) {
            measure->itemHeight = measure->itemID == static_cast<UINT>(-1) ? ComboFieldItemHeight() : ComboListItemHeight();
            return TRUE;
        }
        break;
    }
    case WM_DRAWITEM: {
        auto* draw = reinterpret_cast<DRAWITEMSTRUCT*>(lParam);
        const int id = static_cast<int>(draw->CtlID);
        if (draw->CtlType == ODT_COMBOBOX) { PaintCombo(draw); return TRUE; }
        if (TabIndexForId(id) >= 0) PaintTab(draw, TabIndexForId(id));
        else if (IsModeId(id) || IsEngineId(id)) PaintSegment(draw, GetWindowLongPtrW(draw->hwndItem, GWLP_USERDATA) != 0);
        else if (IsPacingId(id)) PaintSegment(draw, id - kIdPacingFirst == EffectivePacing());
        else if (IsPresetId(id)) PaintSegment(draw, g_settings.overlayItems == core::OsdPresetMask(static_cast<core::OsdPreset>(id - kIdPresetFirst)));
        else if (IsLayoutId(id)) PaintSegment(draw, id - kIdLayoutFirst == g_settings.overlayLayout);
        else if (IsDesignId(id)) PaintSegment(draw, id - kIdDesignFirst == g_settings.overlayDesign);
        else if (IsRateId(id)) PaintSegment(draw, id - kIdRateFirst == g_settings.overlayRate);
        else if (IsFpsSizeId(id)) PaintSegment(draw, (id - kIdFpsSizeFirst == 1) == FpsLargeSetting());
        else if (IsSpanId(id)) PaintSegment(draw, std::array<int, 3>{5, 10, 20}[static_cast<size_t>(id - kIdSpanFirst)] == g_settings.graphSpan);
        else if (IsThemeId(id)) PaintSegment(draw, id - kIdThemeFirst == g_settings.themeMode);
        else if (IsCornerId(id)) PaintCorner(draw, id - kIdCornerFirst);
        else if (IsCheckId(id)) PaintCheck(draw);
        else if (IsSectionId(id)) PaintSection(draw, g_sectionOpen[static_cast<size_t>(id - kIdSectionFirst)]);
        else if (id == kIdPresentationHeader) PaintSection(draw, g_presentationOpen);
        else if (id == kIdLatencyHeader) PaintSection(draw, g_latencyOpen);
        else PaintButton(draw);
        return TRUE;
    }
    case WM_COMMAND:
        if (LOWORD(wParam) == IDOK) {
            // Enter: press the focused owner-drawn button.
            HWND focus = GetFocus();
            wchar_t focusClass[16]{};
            if (focus) GetClassNameW(focus, focusClass, 16);
            const LONG_PTR focusStyle = focus ? GetWindowLongPtrW(focus, GWL_STYLE) : 0;
            if (focus && focus == g_controls.capSlider) { BeginCapEdit(); return 0; }
            if (_wcsicmp(focusClass, L"Button") == 0 && (focusStyle & BS_TYPEMASK) == BS_OWNERDRAW && IsWindowEnabled(focus))
                SendMessageW(focus, BM_CLICK, 0, 0);
            return 0;
        }
        if (HandleCommand(window, LOWORD(wParam), HIWORD(wParam), reinterpret_cast<HWND>(lParam))) return 0;
        break;
    case WM_HSCROLL:
        if (lParam) { HandleSlider(reinterpret_cast<HWND>(lParam), LOWORD(wParam)); return 0; }
        break;
    case WM_NOTIFY: {
        auto* header = reinterpret_cast<NMHDR*>(lParam);
        if (header->code == NM_CUSTOMDRAW) {
            wchar_t cls[32]{};
            GetClassNameW(header->hwndFrom, cls, 32);
            if (_wcsicmp(cls, TRACKBAR_CLASSW) == 0) return CustomDrawSlider(reinterpret_cast<NMCUSTOMDRAW*>(lParam));
        }
        break;
    }
    case WM_TIMER:
        if (wParam == kAutoCheckTimer) { RunAutoUpdateCheck(); return 0; }
        if (wParam == kSampleTimer && g_monitoring) { SampleForeground(); return 0; }
        if (wParam == kAnalyzerTimer && g_monitoring) { AnalyzerTick(); return 0; }
        if (wParam == kCapCommitTimer) {
            KillTimer(window, kCapCommitTimer);
            // The value waiting: from the slider, or from the in-game cap keys (1.81).
            if (GetCapture() != g_controls.capSlider) CommitManualCap(g_capPreviewFps > 0 ? g_capPreviewFps : static_cast<int>(SendMessageW(g_controls.capSlider, TBM_GETPOS, 0, 0)));
            return 0;
        }
        if (wParam == kFreeSyncTimer) { SwitchFreeSync(); return 0; }
        if (wParam == kUpdateLineTimer) { ShowUpdateMessage(L""); return 0; }
        if (wParam == kSaveTimer) { KillTimer(window, kSaveTimer); SaveSettings(); return 0; }
        if (wParam == kOverlayBlockTimer) { KillTimer(window, kOverlayBlockTimer); ApplyOverlayBlocks(nullptr, nullptr); return 0; }
        if (wParam == kToastTimer) { KillTimer(window, kToastTimer); g_toast.clear(); RenderOverlay(); return 0; }
        if (wParam == kReportMessageTimer) { KillTimer(window, kReportMessageTimer); g_reportMessage.clear(); UpdateLimiterUi(); return 0; }
        break;
    case kForegroundChangedMessage:
        SyncFreeSync();
        if (g_monitoring) SampleForeground(); else RenderOverlay();
        return 0;
    case WM_HOTKEY:
        if (wParam == kDiagnosticsHotkeyId) { ExportReport(g_settings.reportGameAction, false); return 0; }
        if (wParam == kNotGameHotkeyId) { ToggleNotAGameInFront(); return 0; }
        if (wParam == kMotionHotkeyId) { ToggleMotionInGame(); return 0; }
        if (wParam >= kInGameKeyIdFirst && wParam < kInGameKeyIdFirst + std::size(kInGameKeys)) { InGameKeyPressed(wParam - kInGameKeyIdFirst); return 0; }
        if (wParam == kHotkeyId) { if (!CancelPowerSafeguard()) ToggleOverlayShown(); return 0; }
        break;
    case WM_ENDSESSION:
        if (!wParam) return 0;
        // Windows is closing: WM_DESTROY never comes.
        if (std::wstring error; g_firstCopy) RestoreAmd(error);   // First: a settings copy on a slow drive could use up the time.
        SaveOpenEdits(window);   // 2.06.
        EndSessionWithLastFrames();
        return 0;
    case WM_DISPLAYCHANGE:
        if (g_monitoring) SampleForeground();
        g_hdrSwitchMessage.clear();
        g_hdrDisplayStale = true;   // HDR may have been turned on or off (read when the HDR tab shows).
        return 0;
    case WM_SETTINGCHANGE:
        // Match Windows: follow a change of Windows' app mode while Flatline runs.
        if (lParam && wcscmp(reinterpret_cast<const wchar_t*>(lParam), L"ImmersiveColorSet") == 0 && g_settings.themeMode == 2) {
            const bool dark = ThemeIsDark();
            if (dark != g_settings.darkMode) { g_settings.darkMode = dark; ApplyDarkMode(); }
        }
        break;
    case WM_MOUSEWHEEL:
        // Every page scrolls with the wheel; the Overview only when it is taller than the window (1.36).
        SendMessageW(g_controls.pages[static_cast<size_t>(g_activeTab)], WM_MOUSEWHEEL, wParam, lParam);
        return 0;
    case WM_DPICHANGED: {
        if (g_forcedUiDpi) return 0;
        g_windowDpi = HIWORD(wParam);
        ApplyUiZoom(g_uiZoom);   // Same zoom on the new screen: the suggested size scales with it.
        const RECT* suggested = reinterpret_cast<const RECT*>(lParam);
        SetWindowPos(window, nullptr, suggested->left, suggested->top, suggested->right - suggested->left,
            suggested->bottom - suggested->top, SWP_NOZORDER | SWP_NOACTIVATE);
        LayoutSettingsControls(window);
        RedrawWindow(window, nullptr, nullptr, RDW_INVALIDATE | RDW_ALLCHILDREN | RDW_ERASE);
        return 0;
    }
    case WM_CTLCOLORSTATIC:
    case WM_CTLCOLORBTN:
        return reinterpret_cast<LRESULT>(ColorStatic(reinterpret_cast<HDC>(wParam), reinterpret_cast<HWND>(lParam)));
    case WM_CTLCOLOREDIT:
    case WM_CTLCOLORLISTBOX:
        if (g_settings.darkMode) {
            HDC dc = reinterpret_cast<HDC>(wParam);
            SetTextColor(dc, TextColor());
            SetBkColor(dc, RGB(22, 24, 29));
            return reinterpret_cast<LRESULT>(g_editBrush);
        }
        break;
    case kTrayMessage: {
        const UINT event = LOWORD(lParam);
        if (event == WM_CONTEXTMENU || event == WM_RBUTTONUP) ShowTrayMenu();
        else if (event == NIN_SELECT || event == NIN_KEYSELECT || event == WM_LBUTTONDBLCLK) ShowSettings();
        return 0;
    }
    case WM_CLOSE:
        SaveOpenEdits(window);
        if (g_settings.closeToTray) {
            if (!g_settings.trayReminderShown) {
                spikebuster::dialogs::ThemedMessageBox(window,
                    L"Flatline keeps running next to the clock.\n\nTo quit, right-click its icon and choose Exit Flatline. You can change this in Settings > General.",
                    L"Flatline is still running", MB_OK | MB_ICONINFORMATION);
                g_settings.trayReminderShown = true; SaveSettings();
            }
            ShowWindow(window, SW_HIDE);
            AddTrayIcon();
            RenderOverlay();
        }
        else DestroyWindow(window);
        return 0;
    case WM_ACTIVATE:
        if (LOWORD(wParam) != WA_INACTIVE && g_verifyReportPending) PostMessageW(window, WM_APP + 3, 0, 0);
        PostMessageW(window, WM_APP + 5, 0, 0);   // Overlay preview follows the app's focus.
        break;
    case kStartupPlaceMessage: OfferStartupMove(); return 0;
    case WM_APP + 3:
        ShowPendingVerificationReport();
        return 0;
    case WM_APP + 5:
        RenderOverlay();
        return 0;
    case WM_APP + 6:
        if (GetFocus() != g_controls.capEdit) CommitCapEdit(true);
        return 0;
    case kUpdateCheckedMessage:
        OnUpdateChecked(lParam);
        return 0;
    case kAutoUpdateCheckedMessage:   // 1.79
        OnAutoUpdateChecked(lParam);
        return 0;
    case kOverlayFolderMessage:   // 1.48: an overlay app changed its files; block the new ones once it's done.
        SetTimer(window, kOverlayBlockTimer, 2000, nullptr);
        return 0;
    case kHdrModsMessage:
        OnHdrModsRead(lParam);
        return 0;
    case kGameStartMessage:
        OnGameStart(static_cast<DWORD>(wParam));
        return 0;
    case kUpdateInstalledMessage:
        OnUpdateInstalled(wParam, lParam);
        return 0;
    case WM_EXITSIZEMOVE:
        RememberWindowPlacement(window); SaveSettings();
        return 0;
    case WM_DESTROY:
        RemovePropW(window, SettingsClaimName().c_str());   // Flatline started again now waits for this one to end.
        SaveOpenEdits(window);
        KillTimer(window, kAnalyzerTimer);
        if (g_verifyProcess) AbortVerification(L"");
        EndSessionWithLastFrames();
        spikebuster::overlayblock::StopWatch();   // 1.48: the folder watch ends with Flatline; the blocks stay.
        spikebuster::StopPresentationEtw();
        flatline::gamestart::Stop();
        // Caps stay in the NVIDIA profiles: the driver applies them at the next game start.
        spikebuster::nvidia::StopDrsWorker();
        if (std::wstring error; g_firstCopy) RestoreAmd(error);   // 1.93: these are for the whole card, so they end with Flatline.
        // The live limiter lets frames through once Flatline is gone, also in games in the background.
        pc::ReleaseAll();
        spikebuster::sensors::Stop();
        RemoveTrayIcon();
        KillTimer(window, kSampleTimer);
        if (g_overlayWindow) DestroyWindow(g_overlayWindow);
        if (g_hotkeyRegistered) UnregisterHotKey(window, kHotkeyId);
        UnregisterHotKey(window, kDiagnosticsHotkeyId);
        UnregisterHotKey(window, kNotGameHotkeyId);
        UnregisterHotKey(window, kMotionHotkeyId);
        for (size_t i = 0; i < std::size(kInGameKeys); ++i) UnregisterHotKey(window, kInGameKeyIdFirst + static_cast<int>(i));
        RestoreMotionDisplay();
        if (g_foregroundEventHook) { UnhookWinEvent(g_foregroundEventHook); g_foregroundEventHook = nullptr; }
        PostQuitMessage(0); return 0;
    }
    return DefWindowProcW(window, message, wParam, lParam);
}

} // namespace


// FLATLINE_TEST_OPEN (tests only, core/test_switches.h): opens a tab, and a Settings section, the way clicks do.
void OpenForTest(const core::TestOpenTarget& target) {
    HandleCommand(g_settingsWindow, kIdTabFirst + target.tab, BN_CLICKED, nullptr);
    if (target.section < 0) return;
    g_sectionOpen = {};
    HandleCommand(g_settingsWindow, kIdSectionFirst + target.section, BN_CLICKED, g_controls.sections[static_cast<size_t>(target.section)]);
}

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR, int showCommand) {
    SetDefaultDllDirectories(LOAD_LIBRARY_SEARCH_SYSTEM32);   // First: the DLLs that load on first use follow it (CMakeLists.txt, /DELAYLOAD).
    g_instance = instance;
    g_uiThread = OpenThread(THREAD_QUERY_LIMITED_INFORMATION, FALSE, GetCurrentThreadId());
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    INITCOMMONCONTROLSEX controls{sizeof(controls), ICC_STANDARD_CLASSES | ICC_BAR_CLASSES};
    InitCommonControlsEx(&controls);
    const std::wstring commandLine = GetCommandLineW();
    // --uninstall: before the mutex, so it can wait for the running Flatline to close.
    if (commandLine.find(L"--uninstall") != std::wstring::npos)
        return RunUninstall(commandLine.find(L"--from-setup") != std::wstring::npos, commandLine.find(L"--silent") != std::wstring::npos);
    // The motion clarity test pattern and the build's self-test (1.24): windows of their own, no settings.
    if (commandLine.find(L"--probe-selftest-run") != std::wstring::npos) return flatline::motiontest::RunProbeSelfTestChild(instance, commandLine);
    if (commandLine.find(L"--probe-selftest") != std::wstring::npos) return flatline::motiontest::RunProbeSelfTest(commandLine);
    if (commandLine.find(L"--loadcap-selftest-run") != std::wstring::npos) return flatline::motiontest::RunLoadCapSelfTestChild(instance, commandLine);
    if (commandLine.find(L"--latency-selftest-run") != std::wstring::npos) return flatline::motiontest::RunLatencySelfTestChild(instance, commandLine);
    if (commandLine.find(L"--latency-selftest") != std::wstring::npos) return flatline::motiontest::RunLatencySelfTest(commandLine);
    if (commandLine.find(L"--motion-selftest-run") != std::wstring::npos) return flatline::motiontest::RunSelfTestChild(instance, commandLine);
    if (commandLine.find(L"--motion-selftest") != std::wstring::npos) return flatline::motiontest::RunSelfTest(commandLine);
    if (commandLine.find(L"--strobe-test") != std::wstring::npos) return flatline::motiontest::RunStrobeTest(instance, commandLine);
    if (commandLine.find(L"--motion-test") != std::wstring::npos) return flatline::motiontest::RunTest(instance, commandLine, kExperimentalBuild);
    // After Restart graphics driver: wait for the Flatline that started this one to close.
    if (commandLine.find(L"--after-driver-restart") != std::wstring::npos || commandLine.find(L"--restart") != std::wstring::npos ||
        commandLine.find(L"/updated") != std::wstring::npos) {
        for (int i = 0; i < 100; ++i) {
            HANDLE running = OpenMutexW(SYNCHRONIZE, FALSE, L"FlatlineAppMutex");
            if (!running) break;
            CloseHandle(running);
            Sleep(100);
        }
    }
    InitializeDarkModeSupport();
    const bool showsWindow = commandLine.find(L"--osd-preview") == std::wstring::npos && ScreenshotDemoTab() < 0;
    if (showsWindow && !ClaimSettings(commandLine.find(L"--startup") != std::wstring::npos)) return 0;
    // Lets the setup program see a running Flatline (AppMutex) and close it first.
    if (CreateMutexW(nullptr, FALSE, L"FlatlineAppMutex"); GetLastError() == ERROR_ALREADY_EXISTS) g_firstCopy = false;
    flatline::gamestart::StopLeftover();   // From a Flatline that didn't close properly.

    const int screenshotTab = ScreenshotDemoTab();   // -1 except in the screenshot build.
    if (commandLine.find(L"--osd-preview") == std::wstring::npos && screenshotTab < 0) ChoosePortableStorage();
    MigrateSpikeBusterData();
    bool leftOut = false;
    const bool recovered = commandLine.find(L"--osd-preview") == std::wstring::npos && screenshotTab < 0 && RecoverFromCopy(leftOut);
    LoadSettings();
    g_settings.darkMode = ThemeIsDark();
    spikebuster::dialogs::SetDark(g_settings.darkMode);
    if (recovered)
        spikebuster::dialogs::ThemedMessageBox(nullptr, (L"Flatline's settings file was missing or damaged, so your settings came back from the copy in:\n\n" + SettingsCopyFolder().wstring()).c_str(),
                                               kAppName, MB_OK | MB_ICONINFORMATION);
    if (leftOut) TellLeftOut(nullptr);
    AdoptKeptDriverBackup();
    updater::SetDataFolder(DataFolder());
    updater::ForgetOldToken();
    const bool updated = updater::CleanUpAfterUpdate(ExeFolder()) && commandLine.find(L"/updated") != std::wstring::npos;
    LoadGameRules();
    if (core::MoveDriverPacing(g_settings.experimental, g_gameRules, g_settings.pacingPoint)) { SaveGameRules(); SaveSettings(); }   // 2.11
    if (commandLine.find(L"--osd-preview") == std::wstring::npos && screenshotTab < 0) {
        ReadGsync();   // Once; the G-SYNC tab reads again when opened.
        // 1.93: left over from a Flatline that didn't close properly. The Stable build does this in StartExperimentalFeatures.
        if (std::wstring error; kExperimentalBuild && g_firstCopy && !flatline::othergpu::RestoreAll(error)) g_flickerMessage = error;
        if (g_settings.defaultEngine == static_cast<int>(core::LimiterEngine::Live) && !ConfirmLiveLimiter()) {
            g_settings.defaultEngine = static_cast<int>(core::LimiterEngine::Driver);
            SaveSettings();
        }
    }

    WNDCLASSEXW settingsClass{sizeof(settingsClass)};
    settingsClass.hInstance = instance; settingsClass.lpfnWndProc = SettingsProc; settingsClass.lpszClassName = L"Flatline.Settings";
    settingsClass.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    settingsClass.hIcon = static_cast<HICON>(LoadImageW(instance, MAKEINTRESOURCEW(IDI_SPIKEBUSTER), IMAGE_ICON, GetSystemMetrics(SM_CXICON), GetSystemMetrics(SM_CYICON), LR_DEFAULTCOLOR));
    settingsClass.hIconSm = static_cast<HICON>(LoadImageW(instance, MAKEINTRESOURCEW(IDI_SPIKEBUSTER), IMAGE_ICON, GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON), LR_DEFAULTCOLOR));
    settingsClass.hbrBackground = nullptr;
    RegisterClassExW(&settingsClass);
    WNDCLASSEXW overlayClass{sizeof(overlayClass)};
    overlayClass.hInstance = instance; overlayClass.lpfnWndProc = OverlayProc; overlayClass.lpszClassName = L"Flatline.Overlay";
    overlayClass.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    RegisterClassExW(&overlayClass);
    WNDCLASSEXW pageClass{sizeof(pageClass)};
    pageClass.hInstance = instance; pageClass.lpfnWndProc = DefWindowProcW; pageClass.lpszClassName = L"Flatline.Page";
    pageClass.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    RegisterClassExW(&pageClass);

    const DWORD settingsStyle = WS_OVERLAPPEDWINDOW & ~WS_MAXIMIZEBOX;
    const DWORD settingsExStyle = WS_EX_APPWINDOW;
    const RECT settingsRect = InitialWindowRect(settingsStyle, settingsExStyle);
    // The overlay first: the app starts monitoring as soon as its window exists.
    g_overlayWindow = CreateWindowExW(WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_NOACTIVATE | WS_EX_TOPMOST | WS_EX_TOOLWINDOW,
        overlayClass.lpszClassName, kAppName, WS_POPUP, 0, 0, 1, 1, nullptr, nullptr, instance, nullptr);
    {
        // --osd-preview <folder>: pictures of the overlay for review (CI), then exit.
        int argc = 0;
        LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
        for (int i = 1; argv && i + 1 < argc; ++i)
            if (std::wstring(argv[i]) == L"--osd-preview") {
                const std::wstring folder = argv[i + 1];
                LocalFree(argv);
                return RunOsdPreview(folder);
            }
        if (argv) LocalFree(argv);
    }
#if FLATLINE_SCREENSHOTS
    if (screenshotTab >= 0) g_osdPreviewMode = true;   // Before the window: its WM_CREATE then starts nothing.
#endif
    g_settingsWindow = CreateWindowExW(settingsExStyle, settingsClass.lpszClassName, FLATLINE_TITLE_W,
        settingsStyle, settingsRect.left, settingsRect.top, settingsRect.right - settingsRect.left, settingsRect.bottom - settingsRect.top,
        nullptr, nullptr, instance, nullptr);
    if (!g_settingsWindow || !g_overlayWindow) return 1;
    SetPropW(g_settingsWindow, SettingsClaimName().c_str(), instance);   // ClaimSettings finds the window by it.
    // The default size for the text size: at the saved place (top-left kept) or the bottom right of the screen.
    ApplyDefaultWindowSize(g_settingsWindow, !g_settings.windowSaved);
    RegisterConfiguredHotkey(false);
    RegisterReportHotkey(false);
    RegisterNotGameHotkey(false);
    RegisterMotionHotkey(false);
    RegisterInGameKeys(false);
    UpdateHeader();
    g_foregroundEventHook = SetWinEventHook(EVENT_SYSTEM_FOREGROUND, EVENT_SYSTEM_FOREGROUND, nullptr,
        ForegroundEventProc, 0, 0, WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS);
    const bool startup = wcsstr(GetCommandLineW(), L"--startup") != nullptr;
    if (!startup) { ShowWindow(g_settingsWindow, showCommand); UpdateWindow(g_settingsWindow); }
    // Start with Windows: the task's state is the setting; refresh its path after an update.
    // After the window is on screen (2.10): Windows' Task Scheduler can take a moment to answer.
    g_startWithWindows = StartupTaskIsOurs();
    if (commandLine.find(L"--start-with-windows") != std::wstring::npos) {   // 1.94: just moved to Program Files.
        if (!SetStartWithWindows(true)) StartupTaskRefused();
    } else if (g_startWithWindows) RegisterStartupTask();
#if FLATLINE_SCREENSHOTS
    if (screenshotTab >= 0) ShowScreenshotDemo(screenshotTab);
#endif
    if (const auto open = core::ParseTestOpen(updater::TestSwitch(L"FLATLINE_TEST_OPEN"))) OpenForTest(*open);
    if (updated) ShowUpdatedNotice();
    if (!startup) PostMessageW(g_settingsWindow, kStartupPlaceMessage, 0, 0);
    StartExperimentalFeatures();   // 1.48.
    ScheduleAutoUpdateCheck();     // 1.79: once a day, after a short wait.
    MSG message{};
    while (GetMessageW(&message, nullptr, 0, 0) > 0) {
        if (IsDialogMessageW(g_settingsWindow, &message)) {
            if (message.message == WM_KEYDOWN && message.wParam == VK_TAB) ScrollFocusIntoView();
            continue;
        }
        TranslateMessage(&message); DispatchMessageW(&message);
    }
    for (auto& entry : g_osdFontCache) DeleteOsdFonts(entry.second);
    for (HFONT font : {g_uiFont, g_boldFont, g_tileFont, g_captionFont})
        if (font) DeleteObject(font);
    if (g_pageBrush) DeleteObject(g_pageBrush);
    if (g_editBrush) DeleteObject(g_editBrush);
    return static_cast<int>(message.wParam);
}
