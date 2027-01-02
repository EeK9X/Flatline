#include "check.h"

#include "core/game_filter.h"
#include "core/text.h"
#include "core/upscaler.h"

using namespace spikebuster::core;

TEST(BuiltInListBlocksDesktopAppsByNameInAnyCase) {
    CHECK(IsBuiltInBlocked(L"LosslessScaling.exe"));   // The name of its program; the list had a space in it until 2.02.
    CHECK(IsBuiltInBlocked(L"chrome.exe"));
    CHECK(IsBuiltInBlocked(L"C:\\Program Files\\Mozilla Firefox\\FIREFOX.EXE"));
    CHECK(IsBuiltInBlocked(L"msedge.exe"));
    CHECK(IsBuiltInBlocked(L"Discord.exe"));
    CHECK(IsBuiltInBlocked(L"MSIAfterburner.exe"));
    CHECK(IsBuiltInBlocked(L"OLEDTextFix.exe"));   // OLED text-fringing fixes are never games.
    CHECK(IsBuiltInBlocked(L"PureType.exe"));
    CHECK(IsBuiltInBlocked(L"MacTray.exe"));
    CHECK(!IsBuiltInBlocked(L"ff7remake_.exe"));
    CHECK(!IsBuiltInBlocked(L"chrome"));
    CHECK(std::wstring(BuiltInCategory(L"firefox.exe")) == L"Browsers");
    CHECK(BuiltInBlockCount() > 100);
}

TEST(BuiltInListHasNoDuplicatesAndOnlyLowerCaseExeNames) {
    size_t entries = 0;
    for (const auto& category : BuiltInBlocklist())
        for (const auto* app : category.apps) {
            ++entries;
            const std::wstring name(app);
            CHECK(name == Lower(name));
            CHECK(name.size() > 4 && name.substr(name.size() - 4) == L".exe");
        }
    CHECK_EQ(entries, BuiltInBlockCount());
}

TEST(ReShadeAndGamesAreNeverOnTheBuiltInList) {
    // ReShade is needed for mods and HDR: Flatline never flags it.
    for (const auto& category : BuiltInBlocklist())
        for (const auto* app : category.apps) CHECK(std::wstring(app).find(L"reshade") == std::wstring::npos);
}

TEST(ClassifyFollowsAllowThenBlockThenBuiltInThenWindowsFolder) {
    const std::wstring windows = L"C:\\Windows";
    CHECK(ClassifyApp(L"D:\\Games\\Game.exe", windows, {}, {}) == AppVerdict::Unlisted);
    CHECK(ClassifyApp(L"C:\\Program Files\\Google\\Chrome\\Application\\chrome.exe", windows, {}, {}) == AppVerdict::BuiltIn);
    CHECK(ClassifyApp(L"C:\\Windows\\System32\\mmc.exe", windows, {}, {}) == AppVerdict::WindowsFolder);
    CHECK(ClassifyApp(L"c:/windows/SystemApps/Foo/foo.exe", L"C:\\Windows\\", {}, {}) == AppVerdict::WindowsFolder);
    CHECK(ClassifyApp(L"C:\\WindowsGames\\game.exe", windows, {}, {}) == AppVerdict::Unlisted);   // Not inside C:\Windows.
    CHECK(ClassifyApp(L"D:\\Games\\Game.exe", windows, {L"game.exe"}, {}) == AppVerdict::UserBlocked);
    CHECK(ClassifyApp(L"D:\\Tools\\chrome.exe", windows, {}, {L"chrome.exe"}) == AppVerdict::UserAllowed);
    CHECK(ClassifyApp(L"D:\\Games\\Game.exe", windows, {L"game.exe"}, {L"game.exe"}) == AppVerdict::UserAllowed);
    CHECK(ClassifyApp(L"C:\\Windows\\System32\\mmc.exe", L"", {}, {}) == AppVerdict::Unlisted);
    CHECK(ClassifyApp(L"", windows, {}, {}) == AppVerdict::Unlisted);
    CHECK(IsBlocked(AppVerdict::WindowsFolder) && IsBlocked(AppVerdict::BuiltIn) && IsBlocked(AppVerdict::UserBlocked));
    CHECK(!IsBlocked(AppVerdict::UserAllowed) && !IsBlocked(AppVerdict::Unlisted));
}

TEST(OldDefaultsMoveToTheBuiltInList) {
    const std::wstring before = L"steam.exe,epicgameslauncher.exe,goggalaxy.exe,battle.net.exe,explorer.exe,searchhost.exe,startmenuexperiencehost.exe,gamebar.exe";
    CHECK(WithoutBuiltIns(before).empty());
    CHECK(WithoutBuiltIns(L"steam.exe, MyTool.exe,\r\nmytool.exe , Other.exe") == L"MyTool.exe, Other.exe");
}

TEST(SplitListTakesCommasSemicolonsAndLines) {
    const auto items = SplitList(L"A.exe;b.exe\r\nC.exe, d.exe\n");
    CHECK_EQ(items.size(), size_t{4});
    CHECK(items[2] == L"c.exe");
}

TEST(WindowedGameCheckUsesTheBuiltInList) {
    CHECK(!LooksLikeWindowedGame(L"discord.exe", {L"d3d11.dll"}));
    CHECK(!LooksLikeWindowedGame(L"wallpaper64.exe", {L"d3d11.dll"}));
    CHECK(LooksLikeWindowedGame(L"oldgame.exe", {L"d3d8.dll", L"dinput8.dll", L"xinput1_3.dll"}));
}

TEST(DesktopAppsWithDirect3DAreNotGames) {
    // 1.21: a desktop app that draws with Direct3D (and loads XInput, as Electron does) isn't a game.
    CHECK(!LooksLikeWindowedGame(L"C:\\Tools\\MyApp\\MyApp.exe", {L"d3d11.dll", L"dxgi.dll"}));
    CHECK(!LooksLikeWindowedGame(L"C:\\Tools\\MyApp\\MyApp.exe", {L"d3d11.dll", L"xinput1_4.dll", L"XInput9_1_0.dll"}));
    CHECK(!LooksLikeWindowedGame(L"D:\\SteamLibrary\\steamapps\\common\\Game\\Game.exe", {L"kernel32.dll"}));   // No 3D runtime yet.
}

TEST(GameSignsMakeAWindowedAppAGame) {
    CHECK(LooksLikeWindowedGame(L"D:\\SteamLibrary\\steamapps\\common\\Game\\Game.exe", {L"d3d12.dll"}));
    CHECK(LooksLikeWindowedGame(L"C:\\XboxGames\\Game\\Content\\Game.exe", {L"d3d12.dll"}));
    CHECK(LooksLikeWindowedGame(L"Racer-Win64-Shipping.exe", {L"d3d12.dll"}));
    CHECK(LooksLikeWindowedGame(L"D:\\Indie\\Indie.exe", {L"d3d11.dll", L"UnityPlayer.dll"}));
    CHECK(LooksLikeWindowedGame(L"D:\\Indie\\Indie.exe", {L"vulkan-1.dll", L"SDL2.dll", L"fmodstudio.dll"}));
    CHECK(LooksLikeWindowedGame(L"retroarch.exe", {L"opengl32.dll"}));   // Built-in emulator.
    const auto signs = FindGameSignals(L"D:\\Indie\\Indie.exe", {L"xinput1_4.dll", L"xinput1_3.dll"});
    CHECK(signs.evidence == GameEvidence::Weak);
    CHECK_EQ(signs.weak, 1);   // Two XInput versions are one sign.
    CHECK(FindGameSignals(L"x.exe", {L"nvngx_dlss.dll"}).sign == L"nvngx_dlss.dll");
    CHECK(FindGameSignals(L"x.exe", {}).evidence == GameEvidence::None);
}

TEST(EmulatorsAreBuiltInGamesButUserListsWin) {
    const std::wstring windows = L"C:\\Windows";
    CHECK(ClassifyApp(L"D:\\Emu\\RetroArch.exe", windows, {}, {}) == AppVerdict::BuiltInGame);
    CHECK(ClassifyApp(L"D:\\Emu\\RetroArch.exe", windows, {L"retroarch.exe"}, {}) == AppVerdict::UserBlocked);
    CHECK(!IsBlocked(AppVerdict::BuiltInGame));
    for (const auto* game : BuiltInGames()) CHECK(!IsBuiltInBlocked(game));
}

TEST(ToggleListItemAddsAndRemoves) {
    std::wstring list = L"a.exe, B.exe";
    CHECK(ToggleListItem(list, L"Surreal.exe"));
    CHECK(list == L"a.exe, B.exe, Surreal.exe");
    CHECK(!ToggleListItem(list, L"surreal.EXE"));
    CHECK(list == L"a.exe, B.exe");
    std::wstring lines = L"a.exe\r\nb.exe\n";
    CHECK(!ToggleListItem(lines, L"a.exe"));
    CHECK(lines == L"b.exe");
    std::wstring empty;
    CHECK(ToggleListItem(empty, L"x.exe"));
    CHECK(empty == L"x.exe");
}

TEST(ListItemsKeepTheNamesAsWritten) {
    CHECK(ListItems(L" A.exe, b.EXE;\r\nc d.exe,, ") == (std::vector<std::wstring>{L"A.exe", L"b.EXE", L"c d.exe"}));
    CHECK(ListItems(L"").empty());
}
