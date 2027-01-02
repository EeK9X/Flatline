// Test switches (dev-rules "Built for Claude to drive"): environment variables that only tests set, so a test can
// open any screen and set the clock without clicking through. Unset, Flatline behaves exactly as without them.
//
//   FLATLINE_TEST_OPEN=<tab>[/<section>]   opens that tab, and on Settings that section, as a click would
//                                          (tabs: overview overlay analyzer gsync motion hdr settings;
//                                          sections: general shortcuts display detection reports limiter
//                                          gpu-power about experimental)
//   FLATLINE_TEST_NOW=<unix seconds>       the clock the once-a-day update check reads
//   FLATLINE_TEST_BUILDS=<folder>          the update check reads latest*.json from this folder and never GitHub
//                                          (a file named "limited" there: the API's hourly limit is reached)
//   FLATLINE_TEST_HDR=<file>               a file with "on" or "off" in it stands in for the display's Windows HDR (2.11);
//                                          a number after it: how many ms each reading takes (2.26);
//                                          <file>.colors beside it: "Automatically manage color for apps" (2.16);
//                                          SDR to HDR takes the game's display for this one (2.16)
//   FLATLINE_TEST_LINKS=<file>             web links are added to this file instead of opening the browser
//   FLATLINE_TEST_NO_AUTO_CHECK=1          no update check at start (1.79)
//
// The folder and the file must be inside Flatline's own folder (1.94); anywhere else they are ignored.
#pragma once

#include <optional>
#include <string>

namespace spikebuster::core {

struct TestOpenTarget {
    int tab = -1;       // 0..6, as the tab row
    int section = -1;   // Settings section 0..8, or -1
};

// nullopt when the text names no tab, or a section on a tab other than Settings.
std::optional<TestOpenTarget> ParseTestOpen(const std::wstring& text);

// Whole seconds since 1970, nullopt for anything else (empty, signs, letters, out of range).
std::optional<long long> ParseTestClock(const std::wstring& text);

// The only files a test builds folder gives; any other (a zip) is "not found" and GitHub is never asked.
bool TestBuildsFileAllowed(const std::wstring& name);

}  // namespace spikebuster::core
