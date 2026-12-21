#include "check.h"

#include "core/test_switches.h"

using namespace spikebuster::core;

TEST(TestOpenNamesATabOrASettingsSection) {
    CHECK(ParseTestOpen(L"overview")->tab == 0);
    CHECK(ParseTestOpen(L"hdr")->tab == 5);
    CHECK(ParseTestOpen(L"hdr")->section == -1);
    const auto about = ParseTestOpen(L"settings/about");
    CHECK(about && about->tab == 6 && about->section == 7);
    CHECK(ParseTestOpen(L"settings/gpu-power")->section == 6);
    CHECK(ParseTestOpen(L"settings/experimental")->section == 8);
}

TEST(TestOpenRejectsAnythingElse) {
    CHECK(!ParseTestOpen(L""));
    CHECK(!ParseTestOpen(L"Settings"));          // names are lower case, as in the screenshot build
    CHECK(!ParseTestOpen(L"settings/"));
    CHECK(!ParseTestOpen(L"settings/nope"));
    CHECK(!ParseTestOpen(L"overview/about"));    // sections are on Settings only
    CHECK(!ParseTestOpen(L"settings/about/x"));
}

TEST(TestClockTakesWholeSecondsOnly) {
    CHECK(ParseTestClock(L"1900000000") == 1900000000LL);
    CHECK(ParseTestClock(L"0") == 0LL);
    CHECK(!ParseTestClock(L""));
    CHECK(!ParseTestClock(L"-5"));
    CHECK(!ParseTestClock(L"12a"));
    CHECK(!ParseTestClock(L"1.5"));
    CHECK(!ParseTestClock(L"9999999999999"));   // too long: not a date
}

TEST(TestBuildsFolderGivesOnlyTheUpdateInformation) {
    CHECK(TestBuildsFileAllowed(L"latest.json"));
    CHECK(TestBuildsFileAllowed(L"latest-experimental.json"));
    CHECK(!TestBuildsFileAllowed(L"Flatline-1.80.1-portable.zip"));   // never a download
    CHECK(!TestBuildsFileAllowed(L"..\\latest.json"));
    CHECK(!TestBuildsFileAllowed(L"Flatline.exe"));
}
