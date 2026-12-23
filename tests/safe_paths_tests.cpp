// 1.94: what Flatline trusts while it runs as administrator.
#include "check.h"

#include "core/background_apps.h"
#include "core/gsync.h"
#include "core/safe_paths.h"

using namespace spikebuster::core;

TEST(PathInsideNeedsTheWholeFolderName) {
    CHECK(PathInside(L"C:\\Program Files", L"C:\\Program Files\\Flatline"));
    CHECK(PathInside(L"C:\\Program Files\\", L"c:/program files/Flatline/Flatline.exe"));
    CHECK(!PathInside(L"C:\\Program Files", L"C:\\Program Files"));
    CHECK(!PathInside(L"C:\\Program Files", L"C:\\Program Files\\"));
    CHECK(!PathInside(L"C:\\Program Files", L"C:\\Program Files Extra\\Flatline"));
    CHECK(!PathInside(L"C:\\Program Files", L"C:\\Users\\Public\\Program Files\\Flatline"));
    CHECK(!PathInside(L"C:\\Program Files", L"D:\\Program Files\\Flatline"));
}

TEST(PathInsideRefusesStepsUpAndPartPaths) {
    CHECK(!PathInside(L"C:\\Flatline", L"C:\\Flatline\\..\\Windows\\x.txt"));
    CHECK(!PathInside(L"C:\\Flatline", L"C:\\Flatline\\a\\../..\\x.txt"));
    CHECK(PathInside(L"C:\\Flatline", L"C:\\Flatline\\a..b.txt"));   // Dots inside a name are fine.
    CHECK(!PathInside(L"C:\\Flatline", L"links.txt"));
    CHECK(!PathInside(L"", L"C:\\Flatline"));
    CHECK(!PathInside(L"", L""));
    CHECK(!PathInside(L"Flatline", L"Flatline\\links.txt"));
}

TEST(NetworkPathsAreToldFromLocalOnes) {
    CHECK(IsNetworkPath(L"\\\\server\\share"));
    CHECK(IsNetworkPath(L"//server/share"));
    CHECK(IsNetworkPath(L" \"\\\\server\\share\""));
    CHECK(IsNetworkPath(L"\\\\?\\UNC\\server\\share"));
    CHECK(!IsNetworkPath(L"C:\\Reports"));
    CHECK(!IsNetworkPath(L"\\\\?\\C:\\Reports"));
    CHECK(!IsNetworkPath(L""));
}

TEST(RestoredSettingsLeaveOutNetworkFolders) {
    CHECK(RestoredSettings("theme=1\nreportFolder=\\\\other\\share\nhotkey=Alt+F\n", "") == "theme=1\nhotkey=Alt+F\n");
    CHECK(RestoredSettings("ReportFolder = //other/share\r\ntheme=1\r\n", "") == "theme=1\r\n");
    // The network folder in use now stays, and so does any folder on this PC.
    CHECK(RestoredSettings("reportFolder=\\\\nas\\reports\n", "\\\\nas\\reports") == "reportFolder=\\\\nas\\reports\n");
    CHECK(RestoredSettings("reportFolder=D:\\Reports", "") == "reportFolder=D:\\Reports");
    CHECK(RestoredSettings("exp.overlayblock.files=C:\\a.dll|\\\\other\\b.dll|C:\\c.dll\nx=1\n", "") ==
          "exp.overlayblock.files=C:\\a.dll|C:\\c.dll\nx=1\n");
    CHECK(RestoredSettings("exp.overlayblock.files=\\\\other\\b.dll\nx=1\n", "") == "x=1\n");
    CHECK(RestoredSettings("", "") == "");
    CHECK(RestoredSettings("=\n==\nnothing", "") == "=\n==\nnothing");
}

TEST(TaskCommandReadsTheProgram) {
    CHECK(TaskCommand(L"<Task><Actions><Exec><Command>\"C:\\R&amp;D\\Flatline.exe\"</Command><Arguments>--startup</Arguments></Exec></Actions></Task>") ==
          L"C:\\R&D\\Flatline.exe");
    CHECK(TaskCommand(L"<Command>&quot;C:\\a b\\Flatline.exe&quot;</Command>") == L"C:\\a b\\Flatline.exe");
    CHECK(TaskCommand(L"<Command></Command>").empty());
    CHECK(TaskCommand(L"<Command>C:\\x").empty());
    CHECK(TaskCommand(L"").empty());
}

TEST(StartWithWindowsStaysWithTheProtectedCopy) {
    CHECK(!TaskFollowsThisCopy(true, true, false));   // A second copy, unzipped elsewhere, doesn't take it over.
    CHECK(TaskFollowsThisCopy(true, false, false));   // The protected copy is gone.
    CHECK(TaskFollowsThisCopy(true, true, true));
    CHECK(TaskFollowsThisCopy(false, true, false));   // As before 1.94: a moved folder keeps working.
    CHECK(TaskFollowsThisCopy(false, true, true));
}

TEST(UndoTouchesOnlyAppsFlatlineStops) {
    // The note lives in Flatline.ini, which can come from someone else: the service's own program decides.
    CHECK(UndoMayChange(L"\"C:\\Program Files\\Corsair\\Corsair.Service.exe\""));
    CHECK(!UndoMayChange(L"C:\\Windows\\System32\\svchost.exe -k LocalServiceNoNetworkFirewall -p"));
    CHECK(!UndoMayChange(L"\"C:\\ProgramData\\Microsoft\\Windows Defender\\MsMpEng.exe\""));
    CHECK(!UndoMayChange(L""));
}

TEST(GsyncBackupHoldsOnlyFlatlinesValues) {
    for (const auto& tweak : GsyncTweaks()) CHECK(IsGsyncTweakValue(tweak.valueName));
    CHECK(!IsGsyncTweakValue(L"VRRAlwaysOn"));
    CHECK(!IsGsyncTweakValue(L"vrrMonAdj2"));
    CHECK(!IsGsyncTweakValue(L""));
}
