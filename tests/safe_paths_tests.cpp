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

TEST(OnlyDriveLettersAreLocalPaths) {
    CHECK(IsLocalPath(L"C:\\Reports"));
    CHECK(IsLocalPath(L" d:/Reports "));
    CHECK(IsLocalPath(L"\\\\?\\C:\\Reports"));
    CHECK(!IsLocalPath(L"\\\\server\\share"));
    CHECK(!IsLocalPath(L"//server/share"));
    CHECK(!IsLocalPath(L"\v\\\\server\\share"));
    CHECK(!IsLocalPath(L"\"\\\\server\\share\""));
    CHECK(!IsLocalPath(L"\\\\?\\UNC\\server\\share"));
    CHECK(!IsLocalPath(L"\\??\\UNC\\server\\share"));
    CHECK(!IsLocalPath(L"\\\\.\\UNC\\server\\share"));
    CHECK(!IsLocalPath(L"Reports"));
    CHECK(!IsLocalPath(L""));
}

TEST(RestoredSettingsLeaveOutNetworkFolders) {
    CHECK(RestoredSettings("theme=1\nreportFolder=\\\\other\\share\nhotkey=Alt+F\n", L"") == "theme=1\nhotkey=Alt+F\n");
    CHECK(RestoredSettings("ReportFolder = //other/share\r\ntheme=1\r\n", L"") == "theme=1\r\n");
    // LoadSettings trims every kind of space, so these say the same.
    CHECK(RestoredSettings("\vreportFolder\f=\v\\\\other\\share\n", L"") == "");
    CHECK(RestoredSettings("reportFolder=\\??\\UNC\\other\\share\n", L"") == "");
    // The network folder in use now stays, accented letters included, and so does any folder on this PC.
    CHECK(RestoredSettings("reportFolder=\\\\nas\\reports\n", L"\\\\NAS\\reports\\") == "reportFolder=\\\\nas\\reports\n");
    CHECK(RestoredSettings("reportFolder=\\\\nas\\Caf\xE9\n", L"\\\\nas\\Caf\u00E9") == "reportFolder=\\\\nas\\Caf\xE9\n");
    CHECK(RestoredSettings("reportFolder=D:\\Reports", L"") == "reportFolder=D:\\Reports");
    CHECK(RestoredSettings("reportFolder=\nx=1\n", L"") == "reportFolder=\nx=1\n");
    CHECK(RestoredSettings("exp.overlayblock.files=C:\\a.dll|\\\\other\\b.dll|C:\\c.dll\nx=1\n", L"") ==
          "exp.overlayblock.files=C:\\a.dll|C:\\c.dll\nx=1\n");
    CHECK(RestoredSettings("exp.overlayblock.files=\\\\other\\b.dll\nx=1\n", L"") == "x=1\n");
    CHECK(RestoredSettings("exp.overlayblock.files=C:\\a.dll|C:\\c.dll\r\nx=1\n", L"") == "exp.overlayblock.files=C:\\a.dll|C:\\c.dll\r\nx=1\n");
    CHECK(RestoredSettings("", L"") == "");
    CHECK(RestoredSettings("=\n==\nnothing", L"") == "=\n==\nnothing");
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
