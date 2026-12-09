#include "check.h"

#include "core/overlay_block.h"

using namespace spikebuster::core;

TEST(BlockableFilesAreKnownOverlaysOutsideWindows) {
    CHECK(BlockableFromPath(L"c:\\program files (x86)\\steam\\gameoverlayrenderer64.dll") == OverlayId::SteamOverlay);
    CHECK(BlockableFromPath(L"c:\\users\\<you>\\appdata\\local\\discord\\app-1.0.9\\modules\\discord_hook-1\\discord_hook\\4\\discordhook64.dll") == OverlayId::DiscordOverlay);
    CHECK(BlockableFromPath(L"c:\\program files (x86)\\rivatuner statistics server\\rtsshooks64.dll") == OverlayId::Rtss);
    CHECK(BlockableFromPath(L"c:\\programdata\\obs-studio-hook\\graphics-hook64.dll") == OverlayId::ObsCapture);
    CHECK(BlockableFromPath(L"c:\\program files (x86)\\ubisoft\\ubisoft game launcher\\overlay64.dll") == OverlayId::UbisoftOverlay);
    CHECK(BlockableFromPath(L"c:\\program files (x86)\\overwolf\\0.250\\ow-graphics-hook64.dll") == OverlayId::Overwolf);
}

TEST(NeverBlocksModsDriversOrWindowsFiles) {
    // ReShade and Special K are the user's own mods; the GPU makers' helpers live in the driver store.
    CHECK(!BlockableFromPath(L"c:\\games\\x\\reshade64.dll").has_value());
    CHECK(!BlockableFromPath(L"c:\\games\\x\\specialk64.dll").has_value());
    CHECK(!BlockableFromPath(L"c:\\windows\\system32\\driverstore\\filerepository\\nv_dispi.inf_amd64\\nvspcap64.dll").has_value());
    CHECK(!BlockableFromPath(L"c:\\program files\\amd\\amdihk64.dll").has_value());
    CHECK(!BlockableFromPath(L"c:\\windows\\system32\\gameoverlayrenderer64.dll").has_value());
    // A plain overlay64.dll elsewhere is some other app's file.
    CHECK(!BlockableFromPath(L"c:\\games\\x\\overlay64.dll").has_value());
    // Only DLLs.
    CHECK(!BlockableFromPath(L"c:\\program files (x86)\\steam\\gameoverlayui.exe").has_value());
}

TEST(EveryBlockableOverlaySaysWhatStops) {
    CHECK(!BlockableOverlays().empty());
    for (const auto& b : BlockableOverlays()) {
        CHECK(b.stops != nullptr);
        CHECK(std::wstring(b.stops).size() > 10);
    }
    CHECK(FindBlockable(OverlayId::Reshade) == nullptr);
    CHECK(FindBlockable(OverlayId::NvidiaCapture) == nullptr);
}

TEST(OnlyFlatlinesOwnEntryIsRecognized) {
    CHECK(IsFlatlineBlockEntry(1, 0x20, 0, L"S-1-5-4"));
    CHECK(!IsFlatlineBlockEntry(1, 0x20, 0x10, L"S-1-5-4"));       // Inherited from the folder.
    CHECK(!IsFlatlineBlockEntry(1, 0x1200A9, 0, L"S-1-1-0"));      // ZeroHook's deny read and execute for Everyone.
    CHECK(!IsFlatlineBlockEntry(1, 0x1200A9, 0, L"S-1-5-4"));
    CHECK(!IsFlatlineBlockEntry(0, 0x20, 0, L"S-1-5-4"));           // An allow entry.
    CHECK(!IsFlatlineBlockEntry(1, 0x20, 0, L"S-1-5-11"));
}

TEST(BlockedFileNoteRoundTrips) {
    const std::vector<std::wstring> files{L"C:\\A\\one.dll", L"D:\\B\\two.dll"};
    CHECK(FormatBlockedFiles(files) == L"C:\\A\\one.dll|D:\\B\\two.dll");
    CHECK(ParseBlockedFiles(FormatBlockedFiles(files)) == files);
    CHECK(ParseBlockedFiles(L"").empty());
    CHECK(ParseBlockedFiles(L"|c:\\a.dll| C:\\A.DLL |").size() == 1);   // Duplicates differ only in case.
}

TEST(SearchRootsStayInTheirOwnFolders) {
    for (const auto& r : OverlaySearchRoots()) {
        CHECK(r.base >= 0 && r.base <= 4);
        CHECK(r.depth >= 0 && r.depth <= 6);
        CHECK(std::wstring(r.folder).find(L"..") == std::wstring::npos);
    }
}
