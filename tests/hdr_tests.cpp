#include "check.h"

#include "core/hdr.h"

#include <string>

using namespace spikebuster::core;

TEST(TenBitSdrIsNotReadAsHdr10) {
    // Unreal Engine games draw SDR into 10-bit buffers: only the PQ color space makes them HDR10.
    CHECK(DxgiHdrSignal(kDxgiFormatR10G10B10A2Unorm, kDxgiColorSpaceSrgb, true) == HdrSignal::Sdr);
    CHECK(DxgiHdrSignal(kDxgiFormatR10G10B10A2Unorm, kDxgiColorSpaceHdr10, true) == HdrSignal::Hdr10);
    CHECK(DxgiHdrSignal(kDxgiFormatR10G10B10A2Unorm, kDxgiColorSpaceHdr10, false) == HdrSignal::Hdr10);
    // Color space set before Flatline joined: the old guess, reported as a guess.
    CHECK(DxgiHdrSignal(kDxgiFormatR10G10B10A2Unorm, kColorSpaceUnknown, true) == HdrSignal::Hdr10);
    CHECK(HdrSignalGuessed(kDxgiFormatR10G10B10A2Unorm, kColorSpaceUnknown, true));
    CHECK(!HdrSignalGuessed(kDxgiFormatR10G10B10A2Unorm, kDxgiColorSpaceSrgb, true));
    CHECK(DxgiHdrSignal(kDxgiFormatR10G10B10A2Unorm, kColorSpaceUnknown, false) == HdrSignal::Sdr);
    CHECK(!HdrSignalGuessed(kDxgiFormatR10G10B10A2Unorm, kColorSpaceUnknown, false));
}

TEST(FloatBuffersAreScrgbAndOthersSdr) {
    CHECK(DxgiHdrSignal(kDxgiFormatR16G16B16A16Float, kDxgiColorSpaceSrgb, true) == HdrSignal::Scrgb);   // RenoDX can leave sRGB set.
    CHECK(DxgiHdrSignal(kDxgiFormatR16G16B16A16Float, kColorSpaceUnknown, false) == HdrSignal::Scrgb);
    CHECK(DxgiHdrSignal(28 /* R8G8B8A8_UNORM */, kColorSpaceUnknown, true) == HdrSignal::Sdr);
    CHECK(DxgiHdrSignal(0, kColorSpaceUnknown, true) == HdrSignal::Unknown);
    CHECK(MotionEncodingFor(HdrSignal::Sdr) == 0);
    CHECK(MotionEncodingFor(HdrSignal::Scrgb) == 1);
    CHECK(MotionEncodingFor(HdrSignal::Hdr10) == 2);
    CHECK(MotionEncodingFor(HdrSignal::Unknown) == 0);
}

TEST(HdrToolsAreFoundByFileName) {
    CHECK(HdrToolFromModule(L"renodx-ffviiremake.addon64") == HdrTool::RenoDx);
    CHECK(HdrToolFromModule(L"renodx-unrealengine.addon64") == HdrTool::RenoDx);
    CHECK(HdrToolFromModule(L"luma-unity_engine.addon64") == HdrTool::Luma);
    CHECK(HdrToolFromModule(L"autohdr.addon32") == HdrTool::AutoHdrAddon);
    CHECK(HdrToolFromModule(L"specialk64.dll") == HdrTool::SpecialK);
    CHECK(!HdrToolFromModule(L"zzz_display_commander.addon64"));
    CHECK(!HdrToolFromModule(L"renodx.dll"));   // Not an add-on file.
    CHECK(IsReshadeAddonName(L"zzz_display_commander.addon64"));
    CHECK(!IsReshadeAddonName(L"dxgi.dll"));
}

TEST(WindowsAutoHdrSettingsAreParsed) {
    CHECK(AutoHdrGlobalOn(L"SwapEffectUpgradeEnable=1;AutoHDREnable=2097;"));
    CHECK(AutoHdrGlobalOn(L"AutoHDREnable=1;"));
    CHECK(!AutoHdrGlobalOn(L"SwapEffectUpgradeEnable=1;AutoHDREnable=2096;"));
    CHECK(!AutoHdrGlobalOn(L"SwapEffectUpgradeEnable=1;"));
    CHECK(!AutoHdrGlobalOn(L"NoAutoHDREnable=1;"));
    CHECK(AutoHdrForcedFor(L"BufferUpgradeOverride=1;BufferUpgradeEnable10Bit=1"));
    CHECK(!AutoHdrForcedFor(L"BufferUpgradeOverride=0"));
    CHECK(!AutoHdrForcedFor(L""));
}

TEST(HdrNotesWarnAboutStackedConversions) {
    HdrDisplayFacts display;
    display.known = true;
    display.hdrOn = true;
    display.calibrated = 1;
    HdrGameFacts game;
    game.running = true;
    game.tools = {HdrTool::RenoDx};
    game.rtxHdr = 1;
    auto notes = HdrNotes(display, game);
    CHECK(notes.size() == 1);
    CHECK(notes[0].warning);
    CHECK(notes[0].text.find(L"Turn RTX HDR off") != std::wstring::npos);
    game.rtxHdr = 0;
    CHECK(HdrNotes(display, game).empty());
    game.autoHdrGlobal = true;
    notes = HdrNotes(display, game);
    CHECK(notes.size() == 1 && notes[0].text.find(L"Turn Windows Auto HDR off") != std::wstring::npos);
    // HDR off on the display with a mod loaded.
    game.autoHdrGlobal = false;
    display.hdrOn = false;
    notes = HdrNotes(display, game);
    CHECK(notes.size() == 1 && notes[0].text.find(L"Turn Windows HDR on") != std::wstring::npos);
}

TEST(HdrNotesAskForCalibration) {
    HdrDisplayFacts display;
    display.known = true;
    display.hdrOn = true;
    display.calibrated = 0;
    HdrGameFacts game;
    auto notes = HdrNotes(display, game);
    CHECK(notes.size() == 1);
    CHECK(!notes[0].warning);
    CHECK(notes[0].text.find(L"Windows HDR Calibration") != std::wstring::npos);
    display.calibrated = -1;   // Windows 10: can't tell, say nothing.
    CHECK(HdrNotes(display, game).empty());
    display.calibrated = 0;
    display.hdrOn = false;     // Calibration only matters with HDR on.
    CHECK(HdrNotes(display, game).empty());
}

TEST(HdrSummariesReadWell) {
    HdrDisplayFacts display;
    CHECK(HdrDisplaySummary(display).empty());
    display.known = true;
    display.hdrOn = true;
    display.peakNits = 1000;
    display.fullFrameNits = 250;
    display.sdrWhiteNits = 240;
    display.calibrated = 1;
    CHECK(HdrDisplaySummary(display) == L"Peak 1000 nits, full screen 250 nits, SDR 240 nits, calibrated.");
    display.hdrOn = false;   // The switch says it.
    CHECK(HdrDisplaySummary(display).empty());
    HdrGameFacts game;
    CHECK(HdrGameSummary(game).empty());
    game.running = true;
    game.name = L"Jusant";
    game.signal = HdrSignal::Sdr;
    game.reshade = true;
    game.rtxHdr = 1;
    CHECK(HdrGameSummary(game) == L"Output: SDR\nHDR tools: ReShade, RTX HDR");
    game.tools = {HdrTool::RenoDx};
    game.signal = HdrSignal::Scrgb;
    game.rtxHdr = 0;
    CHECK(HdrGameSummary(game) == L"Output: HDR\nHDR tools: RenoDX");
    game.signal = HdrSignal::Hdr10;
    game.signalGuessed = true;
    CHECK(HdrGameSummary(game).find(L"Output: HDR10 (probably)") != std::wstring::npos);
}

namespace {
const char* kRenoList =
    "# Installation\n"
    "Text.\n"
    "# List\n"
    "### Legend\n"
    ":white_check_mark:: Working\n"
    "| Name | Maintainer | Links | Status |\n"
    "| :--- | :--- | :--- | :---: |\n"
    "| 007 First Light | Musa | [![Nexus Mods](https://img.shields.io/static/v1?label=Nexus)](https://www.nexusmods.com/007firstlight/mods/37) &middot; [![Snapshot](https://img.shields.io/x)](https://github.com/x/renodx/releases/download/snapshot/renodx-007firstlight.addon64) | :white_check_mark: |\n"
    "| Final Fantasy VII Remake Intergrade | Someone | [![Snapshot](https://img.shields.io/x)](https://clshortfuse.github.io/renodx/renodx-ffviiremake.addon64) | :construction: |\n"
    "## Multi-Game Mods\n"
    "### Unreal Engine Extended [![Snapshot](https://img.shields.io/x)](https://marat569.github.io/renodx/renodx-ue-extended.addon64)\n"
    "| Name | Status | Notes |\n"
    "| :--- | :---: | :--- |\n"
    "| ABZ\xC3\x9B | :white_check_mark: | SDR to HDR <br> `B8G8R8A8_TYPELESS` |\n"
    "# Deprecated mods\n"
    "| Name | Maintainer | Links | Status |\n"
    "| :--- | :--- | :--- | :---: |\n"
    "| Old Game | X | | :white_check_mark: |\n";
}

TEST(RenoDxModListIsParsed) {
    const auto mods = ParseHdrModList(kRenoList, HdrModSource::RenoDx, L"https://github.com/clshortfuse/renodx/wiki/Mods");
    CHECK(mods.size() == 3);
    CHECK(mods[0].name == L"007 First Light");
    CHECK(mods[0].link == L"https://www.nexusmods.com/007firstlight/mods/37");
    CHECK(mods[0].group.empty());
    CHECK(!mods[0].inProgress);
    CHECK(mods[1].inProgress);
    CHECK(mods[2].name == L"ABZÛ");
    CHECK(mods[2].group == L"Unreal Engine Extended");
    // 1.50: never a direct download: the group's add-on file gives way to the list's page.
    CHECK(mods[2].link == L"https://github.com/clshortfuse/renodx/wiki/Mods");
    CHECK(mods[1].link == L"https://github.com/clshortfuse/renodx/wiki/Mods");   // Only a snapshot file in the row.
}

TEST(LumaModListIsParsed) {
    const char* luma =
        "**Legend**\n"
        "# Completed Mods\n"
        "| Name | Author | Download Link |   Status   | Special Notes | Features |\n"
        "|------|--------|---------------|------------|---------------|----------|\n"
        "| BioShock Remastered | Pumbo | [![GitHub][gh]](https://github.com/Filoppi/Luma-Framework/releases/latest/download/Luma-BioShock_Series-x32.zip)<br>[![Nexus Mods][nexus]](https://www.nexusmods.com/bioshock/mods/94) | \xE2\x9C\x85 | | |\n"
        "| Some Planned Game | X | | \xF0\x9F\x92\xA1 | | |\n";
    const auto mods = ParseHdrModList(luma, HdrModSource::Luma, L"https://github.com/Filoppi/Luma-Framework/wiki");
    CHECK(mods.size() == 1);
    CHECK(mods[0].name == L"BioShock Remastered");
    // 1.50: the Nexus Mods page, not the zip that comes first in the row.
    CHECK(mods[0].link == L"https://www.nexusmods.com/bioshock/mods/94");
    CHECK(mods[0].warning.empty());
}

// 1.50: the lists' notes about bans and anti-cheat are kept as plain text.
TEST(ModListWarningsAreKept) {
    const char* luma =
        "# Completed Mods\n"
        "| Name | Author | Download Link | Status | Special Notes | Features |\n"
        "|------|--------|---------------|--------|---------------|----------|\n"
        "| Call of Duty: Black Ops III | X | [![GitHub][gh]](https://github.com/Filoppi/Luma-Framework/releases/latest/download/Luma-CoD.zip) | \xE2\x9C\x85 | You may get **banned** on official public matchmaking.<br>Avoid online modes. | [x](https://github.com/Filoppi/Luma-Framework/wiki#cod) |\n"
        "| Quiet Game | X | | \xE2\x9C\x85 | Enable SSAO.<br>Turn off in-game AA. | |\n"
        "| Banana Story | X | | \xE2\x9C\x85 | Bananas need ripening. | |\n"
        "| Arena | X | | \xE2\x9C\x85 | Blocked by Easy Anti-Cheat | |\n";
    const auto mods = ParseHdrModList(luma, HdrModSource::Luma, L"https://github.com/Filoppi/Luma-Framework/wiki");
    CHECK(mods.size() == 4);
    CHECK(mods[0].warning == L"You may get banned on official public matchmaking. Avoid online modes.");
    CHECK(mods[0].link == L"https://github.com/Filoppi/Luma-Framework/wiki#cod");   // The wiki entry, not the zip.
    CHECK(mods[1].warning.empty());
    CHECK(mods[2].warning.empty());   // "Banana" is not "ban".
    CHECK(mods[3].warning == L"Blocked by Easy Anti-Cheat");
}

// 1.50: a list row can only point Flatline at pages on the hosts the lists use.
TEST(ModLinksAreChecked) {
    CHECK(IsAllowedModLink(L"https://www.nexusmods.com/game/mods/1"));
    CHECK(IsAllowedModLink(L"https://github.com/Filoppi/Luma-Framework/wiki#x"));
    CHECK(IsAllowedModLink(L"https://clshortfuse.github.io/renodx/"));
    CHECK(!IsAllowedModLink(L"http://www.nexusmods.com/game/mods/1"));
    CHECK(!IsAllowedModLink(L"javascript:alert(1)"));
    CHECK(!IsAllowedModLink(L"file:///C:/Windows/System32/calc.exe"));
    CHECK(!IsAllowedModLink(L"\\\\host\\share\\x.exe"));
    CHECK(!IsAllowedModLink(L"https://github.com.evil.example/x"));
    CHECK(!IsAllowedModLink(L"https://evilgithub.com/x"));
    CHECK(!IsAllowedModLink(L"https://user@github.com/x"));
    CHECK(!IsAllowedModLink(L"https://github.com:8443/x"));
    CHECK(!IsAllowedModLink(L"https://a.b.github.io/x"));
    CHECK(!IsAllowedModLink(L"https://discord.gg/abc"));
    CHECK(!IsAllowedModLink(L"https://github.com/x y"));
    CHECK(IsDownloadLink(L"https://github.com/a/b/releases/latest/download/x.zip"));
    CHECK(IsDownloadLink(L"https://x.github.io/renodx/renodx-game.addon64"));
    CHECK(IsDownloadLink(L"https://github.com/a/b/releases/download/snapshot/file?x=1"));
    CHECK(!IsDownloadLink(L"https://www.nexusmods.com/game/mods/1"));
    // Rows whose only links are hostile fall back to the list's page.
    const char* list =
        "| Name | Links | Status |\n|---|---|---|\n"
        "| Evil Game | [a](https://github.com.evil.example/page) [b](https://discord.gg/x) | :white_check_mark: |\n";
    const auto mods = ParseHdrModList(list, HdrModSource::RenoDx, L"https://github.com/clshortfuse/renodx/wiki/Mods");
    CHECK(mods.size() == 1 && mods[0].link == L"https://github.com/clshortfuse/renodx/wiki/Mods");
}

TEST(HdrModsMatchGameNames) {
    CHECK(HdrModKey(L"The Witcher 3: Wild Hunt") == L"witcher3wildhunt");
    CHECK(HdrModKey(L"ABZÛ") == L"abz");
    const auto mods = ParseHdrModList(kRenoList, HdrModSource::RenoDx, L"https://github.com/clshortfuse/renodx/wiki/Mods");
    auto found = MatchHdrMods(mods, {L"FINAL FANTASY VII REMAKE INTERGRADE", L"ff7remake_.exe"});
    CHECK(found.size() == 1 && found[0].name == L"Final Fantasy VII Remake Intergrade");
    found = MatchHdrMods(mods, {L"Final Fantasy VII Remake"});   // Store name shorter than the listed one.
    CHECK(found.size() == 1);
    CHECK(MatchHdrMods(mods, {L"Final"}).empty());   // Too short to match on a prefix.
    CHECK(MatchHdrMods(mods, {L"Some Other Game"}).empty());
}

// 1.58: EeK's Game Pass copy of MARVEL Cosmic Invasion (XboxGames\<game>\Content)
// matched RenoDX's "Content Warning" through its "Content" folder.
TEST(HdrModsDontMatchGenericFolders) {
    const char* list =
        "### Unity Engine\n\n| Name | Status | Notes |\n|---|---|---|\n"
        "| Content Warning | :construction: | |\n| Control | :white_check_mark: | |\n";
    const auto mods = ParseHdrModList(list, HdrModSource::RenoDx, L"https://github.com/clshortfuse/renodx/wiki/Mods");
    CHECK(mods.size() == 2);
    const auto names = HdrGameNamesFromPath(L"C:\\XboxGames\\MARVEL Cosmic Invasion\\Content\\MarvelCosmicInvasion.exe");
    CHECK(names.size() == 1 && names[0] == L"MARVEL Cosmic Invasion");
    std::vector<std::wstring> all{L"MARVEL Cosmic Invasion", L"MarvelCosmicInvasion"};
    all.insert(all.end(), names.begin(), names.end());
    CHECK(MatchHdrMods(mods, all).empty());
    // Even if a single short word gets through, it is no prefix of a longer name.
    CHECK(MatchHdrMods(mods, {L"Content"}).empty());
    CHECK(MatchHdrMods(mods, {L"Control"}).size() == 1);   // The same name still matches.
}

TEST(HdrGameNamesComeFromLibraryFolders) {
    auto names = HdrGameNamesFromPath(L"D:\\SteamLibrary\\steamapps\\common\\Hades II\\Ship\\Hades2.exe");
    CHECK(names.size() == 2 && names[0] == L"Hades II" && names[1] == L"Ship");
    names = HdrGameNamesFromPath(L"C:/Games/Epic Games/Jusant/Jusant/Binaries/Win64/ASC-Win64-Shipping.exe");
    CHECK(names.size() == 1 && names[0] == L"Jusant");
    names = HdrGameNamesFromPath(L"C:\\Program Files\\WindowsApps\\Publisher.SomeGame_1.0.0.0_x64__abc\\Content\\Game.exe");
    CHECK(names.size() == 1 && names[0] == L"Publisher.SomeGame");
    CHECK(HdrGameNamesFromPath(L"Game.exe").empty());
}

TEST(GameEngineIsFoundFromItsFiles) {
    CHECK(DetectGameEngine(L"MarvelCosmicInvasion.exe", {L"UnityPlayer.dll", L"MarvelCosmicInvasion_Data"}) == GameEngine::Unity);
    CHECK(DetectGameEngine(L"Game.exe", {L"Game_Data"}) == GameEngine::Unity);
    CHECK(DetectGameEngine(L"ASC-Win64-Shipping.exe", {}) == GameEngine::Unreal);
    CHECK(DetectGameEngine(L"Hades2.exe", {L"Content", L"fmod.dll"}) == GameEngine::Unknown);
    const auto unity = EngineHdrMods(GameEngine::Unity);
    CHECK(unity.size() == 1 && IsAllowedModLink(unity[0].link) && !IsDownloadLink(unity[0].link));
    const auto unreal = EngineHdrMods(GameEngine::Unreal);
    CHECK(unreal.size() == 1 && IsAllowedModLink(unreal[0].link));
    CHECK(EngineHdrMods(GameEngine::Unknown).empty());
}

// 1.58: "Fix this game's HDR" said "Turn HDR on in the game's settings" for every
// SDR game, and fixed Flatline's own SDR to HDR a second time.
TEST(HdrFixSaysWhyItIsIdle) {
    HdrGameFacts game;
    game.running = true;
    game.signal = HdrSignal::Sdr;
    CHECK(HdrFixIdleText(game).find(L"use Make this game HDR") != std::wstring::npos);
    game.autoHdrGlobal = true;
    CHECK(HdrFixIdleText(game).find(L"Windows Auto HDR makes this game's HDR") != std::wstring::npos);
    game.autoHdrGlobal = false;
    game.rtxHdr = 1;
    CHECK(HdrFixIdleText(game).find(L"RTX HDR") != std::wstring::npos);
    game.rtxHdr = 0;
    game.signal = HdrSignal::Scrgb;
    game.madeBy = HdrMadeBy::Flatline;
    CHECK(HdrFixIdleText(game).find(L"Not needed") != std::wstring::npos);
    game.madeBy = HdrMadeBy::Phosphor;
    CHECK(HdrFixIdleText(game).find(L"Phosphor") != std::wstring::npos);
}

TEST(HdrSummaryNamesWhoMadeTheHdr) {
    HdrGameFacts game;
    game.running = true;
    game.name = L"MARVEL Cosmic Invasion";
    game.signal = HdrSignal::Scrgb;
    game.madeBy = HdrMadeBy::Phosphor;
    CHECK(HdrGameSummary(game) == L"Output: HDR, converted by Phosphor");
    game.madeBy = HdrMadeBy::Flatline;
    CHECK(HdrGameSummary(game).find(L"converted by Flatline") != std::wstring::npos);
}

// 2.11: the Windows HDR switch.
TEST(HdrSwitchFollowsWindowsAndStaysOutOfPhosphorsWay) {
    HdrDisplayFacts display;
    CHECK(!HdrSwitchFor(display, false).enabled);   // Nothing read yet.
    display.known = true;
    auto s = HdrSwitchFor(display, false);
    CHECK(!s.on && !s.enabled && s.note.find(L"no HDR") != std::wstring::npos);
    display.hdrSupported = true;
    s = HdrSwitchFor(display, false);
    CHECK(!s.on && s.enabled && s.note.empty());
    CHECK(HdrSwitchFor(display, true).enabled);   // Phosphor waits for HDR: turning it on helps.
    display.hdrOn = true;
    s = HdrSwitchFor(display, false);
    CHECK(s.on && s.enabled && s.note.empty());
    s = HdrSwitchFor(display, true);
    CHECK(s.on && !s.enabled && s.note == L"Phosphor has HDR on for this game.");
}

TEST(SdrGameOnHdrDisplayGetsANote) {
    HdrDisplayFacts display;
    display.known = true;
    display.hdrOn = true;
    display.calibrated = 1;
    HdrGameFacts game;
    game.running = true;
    game.signal = HdrSignal::Sdr;
    auto notes = HdrNotes(display, game);
    CHECK(notes.size() == 1 && notes[0].game && notes[0].text.find(L"Make this game HDR") != std::wstring::npos);
    game.autoHdrForced = true;
    notes = HdrNotes(display, game);
    CHECK(notes.size() == 1 && notes[0].text.find(L"Windows Auto HDR makes this game's HDR") != std::wstring::npos);
    display.hdrOn = false;
    CHECK(HdrNotes(display, game).empty());
}

// 2.19: "Fix this game's HDR" is for HDR of the game's own or from a mod.
TEST(HdrFixIsOfferedWhereThereIsHdrToFix) {
    HdrDisplayFacts display;
    display.known = display.hdrSupported = display.hdrOn = true;
    HdrGameFacts game;
    CHECK(HdrFixOfferFor(display, game, false).enabled);   // Not running: nobody knows yet.
    game.running = true;
    for (const auto signal : {HdrSignal::Hdr10, HdrSignal::Scrgb}) {
        game.signal = signal;
        CHECK(HdrFixOfferFor(display, game, false).enabled);
        CHECK(HdrFixOfferFor(display, game, true).enabled);   // Make this game HDR stays out of a game with its own.
    }
    game.madeBy = HdrMadeBy::Flatline;
    const auto made = HdrFixOfferFor(display, game, true);
    CHECK(!made.enabled && made.note.find(L"Make this game HDR") != std::wstring::npos);
    game.madeBy = HdrMadeBy::Phosphor;
    CHECK(!HdrFixOfferFor(display, game, false).enabled);
    game.madeBy = HdrMadeBy::Game;
    game.signal = HdrSignal::Sdr;
    const auto sdr = HdrFixOfferFor(display, game, false);
    CHECK(!sdr.enabled && !sdr.note.empty());
    for (const auto tool : {HdrTool::RenoDx, HdrTool::Luma}) {   // Their HDR can start later than the game.
        auto modded = game;
        modded.tools.insert(tool);
        CHECK(HdrFixOfferFor(display, modded, false).enabled);
    }
    game.signal = HdrSignal::Unknown;
    display.hdrOn = false;
    CHECK(!HdrFixOfferFor(display, game, false).enabled);
}

TEST(SdrHdrLeavesTheDriversOwnSwapChainAlone) {
    for (const wchar_t* driver : {L"nvoglv64.dll", L"NVOGLV32.DLL", L"atioglxx.dll", L"amdvlk64.dll", L"igvk64.dll", L"ig9icd64.dll", L"vulkan_lvp.dll"}) CHECK(IsVulkanOrOpenGlDriver(driver));
    for (const wchar_t* other : {L"game.exe", L"d3d11.dll", L"dxgi.dll", L"vulkan-1.dll", L"nvwgf2umx.dll", L"igd10iumd64.dll", L"ignite.exe", L""}) CHECK(!IsVulkanOrOpenGlDriver(other));
}
