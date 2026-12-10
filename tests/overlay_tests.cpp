#include "check.h"

#include "core/overlays.h"

using namespace spikebuster::core;

namespace {
const OverlayFinding* FindingFor(const std::vector<OverlayFinding>& all, OverlayId id) {
    for (const auto& f : all)
        if (f.id == id) return &f;
    return nullptr;
}
} // namespace

TEST(OverlayNamesFromProcessesWindowsAndModules) {
    CHECK(OverlayFromProcess(L"rtss.exe") == OverlayId::Rtss);
    CHECK(OverlayFromProcess(L"msiafterburner.exe") == OverlayId::Afterburner);
    CHECK(!OverlayFromProcess(L"discord.exe"));   // Only its window over the game counts.
    CHECK(OverlayFromWindowProcess(L"discord.exe") == OverlayId::DiscordOverlay);
    CHECK(OverlayFromModule(L"rtsshooks64.dll", L"") == OverlayId::Rtss);
    CHECK(OverlayFromModule(L"gameoverlayrenderer64.dll", L"") == OverlayId::SteamOverlay);
}

TEST(ProxyDllIsReshadeOnlyWhenItsFileSaysSo) {
    CHECK(!OverlayFromModule(L"dxgi.dll", L""));
    CHECK(!OverlayFromModule(L"dxgi.dll", L"dxvk"));
    CHECK(OverlayFromModule(L"dxgi.dll", L"reshade") == OverlayId::Reshade);
    CHECK(OverlayFromModule(L"dxgi.dll", L"special k") == OverlayId::SpecialK);
    CHECK(OverlayFromModule(L"winmm.dll", L"optiscaler") == OverlayId::OptiScaler);
    CHECK(!OverlayFromModule(L"kernel32.dll", L"reshade"));   // Not a proxy name.
}

TEST(WatchedModulesAreOverlaysProxiesAndUpscalers) {
    CHECK(IsWatchedModuleName(L"discordhook64.dll"));
    CHECK(IsWatchedModuleName(L"dxgi.dll"));
    CHECK(IsWatchedModuleName(L"nvngx_dlssg.dll"));
    CHECK(IsWatchedModuleName(L"renodx-ffviiremake.addon64"));   // HDR mods (1.41).
    CHECK(!IsWatchedModuleName(L"xinput1_3.dll"));
}

TEST(RtssWithLimitIsConflictClosableOnlyWithoutAfterburner) {
    OverlayState s;
    s.processes = {OverlayId::Rtss};
    s.modules = {OverlayId::Rtss};
    s.rtssLimitFps = 141;
    auto all = AssessOverlays(s);
    auto rtss = FindingFor(all, OverlayId::Rtss);
    CHECK(rtss && rtss->kind == OverlayKind::Conflict && rtss->closable);
    CHECK(rtss && rtss->summary.find(L"141 fps") != std::wstring::npos);

    s.processes.insert(OverlayId::Afterburner);
    all = AssessOverlays(s);
    rtss = FindingFor(all, OverlayId::Rtss);
    CHECK(rtss && rtss->kind == OverlayKind::Conflict && !rtss->closable);
    CHECK(rtss && rtss->steps.find(L"Afterburner") != std::wstring::npos);
    const auto ab = FindingFor(all, OverlayId::Afterburner);
    CHECK(ab && ab->kind == OverlayKind::Info && !ab->closable);
    CHECK_EQ(ConflictNames(all), std::wstring(L"RTSS"));
}

TEST(RtssWithoutLimitOrNotInGameIsInfo) {
    OverlayState s;
    s.processes = {OverlayId::Rtss};
    s.modules = {OverlayId::Rtss};
    s.rtssLimitFps = 0;
    auto all = AssessOverlays(s);
    auto rtss = FindingFor(all, OverlayId::Rtss);
    CHECK(rtss && rtss->kind == OverlayKind::Info);

    s.modules.clear();
    s.rtssLimitFps = 141;   // Detection level None: not in the game.
    all = AssessOverlays(s);
    rtss = FindingFor(all, OverlayId::Rtss);
    CHECK(rtss && rtss->kind == OverlayKind::Info);

    s.modulesReadable = false;   // Anti-cheat: can't rule it out.
    all = AssessOverlays(s);
    rtss = FindingFor(all, OverlayId::Rtss);
    CHECK(rtss && rtss->kind == OverlayKind::Conflict);
}

TEST(ReshadeAndSteamAreNeverConflicts) {
    OverlayState s;
    s.modules = {OverlayId::Reshade, OverlayId::SteamOverlay};
    s.composed = true;
    const auto all = AssessOverlays(s);
    for (const auto& f : all) CHECK(f.kind == OverlayKind::Info && !f.closable);
    CHECK(ConflictNames(all).empty());
}

TEST(OverlayWindowIsLatencyOnlyWhenComposed) {
    OverlayState s;
    s.windowsOverGame = {OverlayId::DiscordOverlay};
    auto all = AssessOverlays(s);
    auto d = FindingFor(all, OverlayId::DiscordOverlay);
    CHECK(d && d->kind == OverlayKind::Info);
    s.composed = true;
    all = AssessOverlays(s);
    d = FindingFor(all, OverlayId::DiscordOverlay);
    CHECK(d && d->kind == OverlayKind::Latency && !d->closable);
}

TEST(ConflictsComeFirstAndReportSaysWhenBlocked) {
    OverlayState s;
    s.modules = {OverlayId::Reshade};
    s.processes = {OverlayId::LosslessScaling, OverlayId::SpecialK};
    s.modulesReadable = false;
    const auto all = AssessOverlays(s);
    CHECK(!all.empty() && all.front().kind == OverlayKind::Conflict);
    CHECK_EQ(ConflictNames(all), std::wstring(L"Special K and Lossless Scaling"));
    const auto report = OverlayReportText(all, false);
    CHECK(report.find(L"anti-cheat") != std::wstring::npos);
    CHECK_EQ(OverlayReportText({}, true), std::wstring(L"No other overlays or frame tools seen.\n"));
}

TEST(RtssFractionalLimit) {
    CHECK_EQ(RtssLimitFps(0, 1), 0);
    CHECK_EQ(RtssLimitFps(141, 1), 141);
    CHECK_EQ(RtssLimitFps(5994, 100), 60);
}

TEST(PhosphorModulesAreWatched) {
    CHECK(IsPhosphorModuleName(L"phosphor_dx.dll"));
    CHECK(IsPhosphorModuleName(L"phosphor_layer.dll"));
    CHECK(IsWatchedModuleName(L"phosphor_dx32.dll"));
    CHECK(!IsPhosphorModuleName(L"phosphor.exe"));
}

// 1.47: more overlays inside the game, and Windows/Steam extras that cost frame time.
TEST(MoreOverlaysAreRecognizedByFileAndPath) {
    CHECK(OverlayFromModule(L"eosovh-win64-shipping.dll", L"") == OverlayId::EpicOverlay);
    CHECK(OverlayFromModule(L"igo64.dll", L"") == OverlayId::EaOverlay);
    CHECK(OverlayFromModule(L"galaxyoverlay.dll", L"") == OverlayId::GogOverlay);
    CHECK(OverlayFromModule(L"nvspcap64.dll", L"") == OverlayId::NvidiaCapture);
    CHECK(OverlayFromModule(L"amdihk64.dll", L"") == OverlayId::AmdOverlay);
    CHECK(OverlayFromModule(L"steamfossilizevulkanlayer64.dll", L"") == OverlayId::SteamFossilize);
    CHECK(OverlayFromModule(L"rtssvklayer64.dll", L"") == OverlayId::Rtss);
    CHECK(OverlayFromModule(L"ow-graphics-hook64.dll", L"") == OverlayId::Overwolf);
    // overlay64.dll is too common a name: Ubisoft's only from its own folder.
    CHECK(!OverlayFromModule(L"overlay64.dll", L""));
    CHECK(OverlayFromModulePath(L"c:\\program files (x86)\\ubisoft\\ubisoft game launcher\\overlay64.dll", L"") == OverlayId::UbisoftOverlay);
    CHECK(!OverlayFromModulePath(L"c:\\games\\somegame\\overlay64.dll", L""));
    CHECK(OverlayFromModulePath(L"c:\\windows\\system32\\nvspcap64.dll", L"") == OverlayId::NvidiaCapture);
    CHECK(IsWatchedModuleName(L"eosovh-win64-shipping.dll"));
    CHECK(IsWatchedModuleName(L"overlay64.dll"));
}

TEST(SensorAppsAreNamedOnceInOneLine) {
    CHECK(SensorAppFromProcess(L"icue.exe") == std::wstring(L"iCUE"));
    CHECK(SensorAppFromProcess(L"signalrgb.exe") == std::wstring(L"SignalRGB"));
    CHECK(!SensorAppFromProcess(L"gcc.exe"));
    OverlayState s;
    s.sensorApps = {L"iCUE", L"SignalRGB"};
    const auto all = AssessOverlays(s);
    const auto f = FindingFor(all, OverlayId::SensorApps);
    CHECK(f && f->kind == OverlayKind::Info && !f->closable);
    CHECK(f && f->summary.find(L"iCUE") != std::wstring::npos && f->summary.find(L"SignalRGB") != std::wstring::npos);
    CHECK(f && f->steps.find(L"fan") != std::wstring::npos);
}

TEST(FossilizeEveryFrameNeedsTheDumpPathSet) {
    using namespace std::string_literals;
    CHECK(FossilizeEveryFrame(L"PATH=c:\\x\0STEAM_FOSSILIZE_PIPELINE_USE_DUMP_PATH=c:\\dump\0\0"s));
    CHECK(FossilizeEveryFrame(L"steam_fossilize_pipeline_use_dump_path=d\0\0"s));
    CHECK(!FossilizeEveryFrame(L"STEAM_FOSSILIZE_PIPELINE_USE_DUMP_PATH=\0\0"s));
    CHECK(!FossilizeEveryFrame(L"STEAM_FOSSILIZE_DUMP_PATH=c:\\dump\0PATH=x\0\0"s));
    CHECK(!FossilizeEveryFrame(L""));
    OverlayState s;
    s.modules = {OverlayId::SteamFossilize};
    CHECK(!FindingFor(AssessOverlays(s), OverlayId::SteamFossilize));   // Normal recording: not worth a line.
    s.fossilizeEveryFrame = true;
    const auto all = AssessOverlays(s);
    const auto f = FindingFor(all, OverlayId::SteamFossilize);
    CHECK(f && f->kind == OverlayKind::Latency);
}

TEST(FaultTolerantHeapMatchesTheGamesFullPath) {
    const std::vector<std::wstring> list{L"C:\\Games\\Old\\old.exe", L"C:\\Games\\Some Game\\Game.exe"};
    CHECK(FthListsGame(list, L"c:\\games\\some game\\game.exe"));
    CHECK(!FthListsGame(list, L"d:\\other\\game.exe"));
    CHECK(!FthListsGame(list, L""));
    OverlayState s;
    s.fthActive = true;
    const auto all = AssessOverlays(s);
    const auto f = FindingFor(all, OverlayId::FaultTolerantHeap);
    CHECK(f && f->kind == OverlayKind::Latency && f->steps.find(L"FTH\\State") != std::wstring::npos);
}

TEST(GameModeLineOnlyWhenWindowsDoesntListTheGame) {
    OverlayState s;
    CHECK(!FindingFor(AssessOverlays(s), OverlayId::GameModeList));   // Unknown.
    s.gameModeListed = 1;
    CHECK(!FindingFor(AssessOverlays(s), OverlayId::GameModeList));
    s.gameModeListed = 0;
    const auto all = AssessOverlays(s);
    const auto f = FindingFor(all, OverlayId::GameModeList);
    CHECK(f && f->kind == OverlayKind::Info && f->steps.find(L"Remember this is a game") != std::wstring::npos);
}

TEST(CaptureHelpersAreFineToKeepWithTheirOwnSwitch) {
    OverlayState s;
    s.modules = {OverlayId::NvidiaCapture, OverlayId::AmdOverlay, OverlayId::EpicOverlay};
    const auto all = AssessOverlays(s);
    for (auto id : {OverlayId::NvidiaCapture, OverlayId::AmdOverlay, OverlayId::EpicOverlay}) {
        const auto f = FindingFor(all, id);
        CHECK(f && f->kind == OverlayKind::Info && !f->closable);
    }
    CHECK(FindingFor(all, OverlayId::NvidiaCapture)->summary.find(L"even with") != std::wstring::npos);
    CHECK(ConflictNames(all).empty());
    CHECK(OverlayReportText(all, true).find(L"Fine to keep: ") != std::wstring::npos);
}

TEST(OledTextFixesAreRecognizedAndExplained) {
    CHECK(OverlayFromProcess(L"oledtextfix.exe") == OverlayId::OledTextFix);
    CHECK(OverlayFromWindowProcess(L"oledtextfix.exe") == OverlayId::OledTextFix);
    CHECK(OverlayFromProcess(L"puretype.exe") == OverlayId::PureType);
    CHECK(OverlayFromProcess(L"mactray.exe") == OverlayId::MacType);
    CHECK(OverlayFromModule(L"puretype64.dll", L"") == OverlayId::PureType);
    CHECK(OverlayFromModule(L"mactype64.dll", L"") == OverlayId::MacType);
    CHECK(IsWatchedModuleName(L"mactype64.dll"));

    // OLEDTextFix running but paused: fine to keep, with how to pause it.
    OverlayState s;
    s.processes = {OverlayId::OledTextFix};
    auto all = AssessOverlays(s);
    auto fix = FindingFor(all, OverlayId::OledTextFix);
    CHECK(fix && fix->kind == OverlayKind::Info && !fix->closable);
    CHECK(fix && fix->steps.find(L"Ctrl+Alt+F") != std::wstring::npos);

    // Its window over a composed game: "might add delay", listed once.
    s.windowsOverGame = {OverlayId::OledTextFix};
    s.composed = true;
    all = AssessOverlays(s);
    int count = 0;
    for (const auto& f : all) count += f.id == OverlayId::OledTextFix;
    CHECK_EQ(count, 1);
    fix = FindingFor(all, OverlayId::OledTextFix);
    CHECK(fix && fix->kind == OverlayKind::Latency);

    // Text hooks inside the game: explained with where to exclude it; never offered to close.
    OverlayState h;
    h.processes = {OverlayId::PureType, OverlayId::MacType};
    h.modules = {OverlayId::PureType};
    all = AssessOverlays(h);
    const auto pure = FindingFor(all, OverlayId::PureType);
    CHECK(pure && pure->kind == OverlayKind::Info && !pure->closable);
    CHECK(pure && pure->steps.find(L"Process Blacklist") != std::wstring::npos);
    CHECK(!FindingFor(all, OverlayId::MacType));   // Running, but not in this readable game.
    h.modulesReadable = false;
    all = AssessOverlays(h);
    CHECK(FindingFor(all, OverlayId::MacType) != nullptr);
    CHECK(ConflictNames(all).empty());
}

// 1.56: Check other apps shows what Phosphor's filter adds per frame (EeK asked for
// Phosphor's "Filter on (0.xx ms per frame)" in Flatline too).
TEST(PhosphorFilterCostIsListedAsFineToKeep) {
    OverlayState s;
    CHECK(!FindingFor(AssessOverlays(s), OverlayId::Phosphor));   // Not in the game.
    s.phosphorFilter = 1;
    s.phosphorGpuMs = 0.4237f;
    auto all = AssessOverlays(s);
    const auto on = FindingFor(all, OverlayId::Phosphor);
    CHECK(on && on->kind == OverlayKind::Info && !on->closable);
    CHECK(on && on->summary == L"Phosphor's CRT filter is on: it adds about 0.42 ms of GPU time per frame.");
    CHECK(ConflictNames(all).empty());
    CHECK_EQ(PhosphorCostText(1, 12.34f), std::wstring(L"Phosphor's CRT filter is on: it adds about 12.3 ms of GPU time per frame."));
    CHECK(PhosphorCostText(1, -1).find(L"once it has measured") != std::wstring::npos);
    CHECK(PhosphorCostText(0, 0.4f).find(L"filter off") != std::wstring::npos);
    CHECK(PhosphorCostText(-1, 0.4f).empty());
    CHECK_EQ(OverlayName(OverlayId::Phosphor), std::wstring(L"Phosphor"));
}
