#include "check.h"

#include "core/update.h"

using namespace spikebuster::core;

TEST(LatestJsonParses) {
    const auto info = ParseLatestJson(R"({ "version": "1.18.70", "notes": "Line one\nLine \"two\" é",
        "zip": "Flatline-1.18.70-portable.zip", "sha256": "ABCDEF0123456789abcdef0123456789abcdef0123456789abcdef0123456789" })");
    CHECK(info.has_value());
    CHECK_EQ(info->version, std::string("1.18.70"));
    CHECK_EQ(info->zip, std::string("Flatline-1.18.70-portable.zip"));
    CHECK_EQ(info->notes, std::string("Line one\nLine \"two\" \xC3\xA9"));
    CHECK_EQ(info->sha256, std::string("abcdef0123456789abcdef0123456789abcdef0123456789abcdef0123456789"));
}

TEST(LatestJsonRejectsBadInput) {
    CHECK(!ParseLatestJson("{}").has_value());
    CHECK(!ParseLatestJson(R"({"version":"x","zip":"Flatline-1-portable.zip"})").has_value());
    CHECK(!ParseLatestJson(R"({"version":"1.2.3","zip":"..\\evil.zip"})").has_value());
    CHECK(!ParseLatestJson(R"({"version":"1.2.3","zip":"Other-1.2.3.zip"})").has_value());
    CHECK(!ParseLatestJson(R"({"version":"1.2.3","zip":"Flatline-1.2.3-portable.zip","sha256":"12"})").has_value());
    CHECK(ParseLatestJson(R"({"version":"1.2.3","zip":"Flatline-1.2.3-portable.zip"})").has_value());
}

TEST(VersionsCompareNumerically) {
    CHECK(CompareVersions("1.18.70", "1.17.65") > 0);
    CHECK(CompareVersions("1.9.0", "1.10.0") < 0);
    CHECK(CompareVersions("v1.18", "1.18.0") == 0);
    CHECK(CompareVersions("1.18.5", "1.18.40") < 0);
    CHECK(!ParseVersion("1.2.3.4").has_value());
    CHECK(!ParseVersion("").has_value());
    const unsigned char bytes[] = {0x00, 0xAB, 0xFF};
    CHECK_EQ(HexDigest(bytes, 3), std::string("00abff"));
}

TEST(ChannelsUseTheirOwnLatestFile) {
    CHECK_EQ(std::string(LatestFileName(UpdateChannel::Stable)), std::string("latest.json"));
    CHECK_EQ(std::string(LatestFileName(UpdateChannel::Experimental)), std::string("latest-experimental.json"));
    CHECK(IsExperimentalZip("Flatline-1.48.230-experimental-portable.zip"));
    CHECK(!IsExperimentalZip("Flatline-1.48.230-portable.zip"));
    CHECK(!IsExperimentalZip("Other-1.48.230-experimental-portable.zip"));
    CHECK(!IsExperimentalZip("-experimental-portable.zip"));
    // The Experimental zip passes the same file name check as Stable's.
    const auto info = ParseLatestJson(R"({"version":"1.48.230","zip":"Flatline-1.48.230-experimental-portable.zip"})");
    CHECK(info.has_value());
}

TEST(StableCopyOnStableChannelOffersOnlyNewer) {
    UpdateInfo stable{"1.48.230", "", "Flatline-1.48.230-portable.zip", ""};
    CHECK(DecideUpdate("1.47.218", false, UpdateChannel::Stable, stable) == UpdateOffer::Newer);
    CHECK(DecideUpdate("1.48.230", false, UpdateChannel::Stable, stable) == UpdateOffer::None);
    CHECK(DecideUpdate("1.49.1", false, UpdateChannel::Stable, stable) == UpdateOffer::None);
}

TEST(ExperimentalCopyOnExperimentalChannelOffersOnlyNewer) {
    UpdateInfo exp{"1.48.231", "", "Flatline-1.48.231-experimental-portable.zip", ""};
    CHECK(DecideUpdate("1.48.230", true, UpdateChannel::Experimental, exp) == UpdateOffer::Newer);
    CHECK(DecideUpdate("1.48.231", true, UpdateChannel::Experimental, exp) == UpdateOffer::None);
}

TEST(GoingBackToStableIsOfferedEvenWhenNotNewer) {
    UpdateInfo stable{"1.48.230", "", "Flatline-1.48.230-portable.zip", ""};
    CHECK(DecideUpdate("1.48.230", true, UpdateChannel::Stable, stable) == UpdateOffer::SwitchChannel);
    CHECK(DecideUpdate("1.49.240", true, UpdateChannel::Stable, stable) == UpdateOffer::SwitchChannel);
    CHECK(DecideUpdate("1.47.218", true, UpdateChannel::Stable, stable) == UpdateOffer::SwitchChannel);
}

TEST(MovingToExperimentalNeverGoesBackInVersion) {
    UpdateInfo exp{"1.48.230", "", "Flatline-1.48.230-experimental-portable.zip", ""};
    CHECK(DecideUpdate("1.48.230", false, UpdateChannel::Experimental, exp) == UpdateOffer::SwitchChannel);
    CHECK(DecideUpdate("1.47.218", false, UpdateChannel::Experimental, exp) == UpdateOffer::SwitchChannel);
    CHECK(DecideUpdate("1.49.1", false, UpdateChannel::Experimental, exp) == UpdateOffer::None);
}

TEST(ZipOfTheWrongKindIsNeverOffered) {
    UpdateInfo stableZip{"1.50.1", "", "Flatline-1.50.1-portable.zip", ""};
    UpdateInfo expZip{"1.50.1", "", "Flatline-1.50.1-experimental-portable.zip", ""};
    CHECK(DecideUpdate("1.48.230", true, UpdateChannel::Experimental, stableZip) == UpdateOffer::Mismatch);
    CHECK(DecideUpdate("1.48.230", false, UpdateChannel::Stable, expZip) == UpdateOffer::Mismatch);
}

TEST(SwitchToExperimentalSaysWhatItInstalls) {
    CHECK(ToExperimentalText(L"1.54.3", L"1.54.3") ==
          L"You have Flatline 1.54.3 (Stable). This installs the Experimental build of the same version, which adds features that are still being tested.");
    CHECK(ToExperimentalText(L"1.54.3", L"1.55.1").find(L"Experimental build 1.55.1,") != std::wstring::npos);
}

TEST(EmptyExperimentalChannelFallsBackToStable) {
    UpdateInfo stable{"1.67.70", "", "Flatline-1.67.70-portable.zip", ""};
    UpdateInfo same{"1.67.70", "", "Flatline-1.67.70-experimental-portable.zip", ""};
    UpdateInfo old{"1.66.68", "", "Flatline-1.66.68-experimental-portable.zip", ""};
    UpdateInfo newer{"1.68.1", "", "Flatline-1.68.1-experimental-portable.zip", ""};
    // No Experimental file, or one left over from before the last Stable publish: nothing to test.
    CHECK(ExperimentalChannelEmpty(std::nullopt, stable));
    CHECK(ExperimentalChannelEmpty(old, stable));
    // Experimental built from the same commit as Stable (features exist) is a real channel.
    CHECK(!ExperimentalChannelEmpty(same, stable));
    CHECK(!ExperimentalChannelEmpty(newer, stable));
    // Empty channel: the Stable file decides, so a Stable copy stays put and an Experimental copy goes back.
    CHECK(DecideUpdate("1.67.70", false, UpdateChannel::Stable, stable) == UpdateOffer::None);
    CHECK(DecideUpdate("1.66.68", false, UpdateChannel::Stable, stable) == UpdateOffer::Newer);
    CHECK(DecideUpdate("1.66.68", true, UpdateChannel::Stable, stable) == UpdateOffer::SwitchChannel);
    CHECK(NoExperimentalText().find(L"No experimental features right now") == 0);
}

TEST(StartUpCheckRunsOncePerDayAndOnlyWhenOn) {
    const long long day = 24 * 60 * 60, now = 1800000000;
    CHECK(kAutoCheckIntervalSeconds == day);
    CHECK(AutoCheckDue(true, 0, now));                // never checked
    CHECK(!AutoCheckDue(true, now - 60, now));        // a minute ago
    CHECK(!AutoCheckDue(true, now - day + 1, now));   // one second short of a day
    CHECK(AutoCheckDue(true, now - day, now));        // a day
    CHECK(AutoCheckDue(true, now - 7 * day, now));
    CHECK(AutoCheckDue(true, now + 3600, now));       // the clock went back: don't wait years
    CHECK(AutoCheckDue(true, -5, now));               // a bad saved value counts as never
    CHECK(!AutoCheckDue(false, 0, now));              // off: never
    CHECK(!AutoCheckDue(false, now - 7 * day, now));
    CHECK(kAutoCheckDelayMs == 10000);
}

TEST(StartUpCheckOnlyNoticesANewerBuildOnTheUsersChannel) {
    CHECK(AutoNoticeWanted(UpdateOffer::Newer));
    CHECK(!AutoNoticeWanted(UpdateOffer::SwitchChannel));   // would repeat every day
    CHECK(!AutoNoticeWanted(UpdateOffer::None));
    CHECK(!AutoNoticeWanted(UpdateOffer::Mismatch));
    // The same decision the check makes: a Stable copy on Stable sees a newer Stable build, an Experimental copy on the
    // Stable channel is only offered a switch, so it stays silent.
    UpdateInfo newer{"1.80.1", "", "Flatline-1.80.1-portable.zip", ""};
    CHECK(AutoNoticeWanted(DecideUpdate("1.79.1", false, UpdateChannel::Stable, newer)));
    CHECK(!AutoNoticeWanted(DecideUpdate("1.79.1", true, UpdateChannel::Stable, newer)));
    CHECK(!AutoNoticeWanted(DecideUpdate("1.80.1", false, UpdateChannel::Stable, newer)));
}

namespace {
struct FakeResponse { unsigned long status = 0; };
// Answers with `api` or `plain` and notes which address was asked: "A", "P".
struct FakeGitHub {
    unsigned long api = 200, plain = 200;
    std::string asked;
    bool limited = false;
    unsigned long Fetch() {
        return GetFromBuilds([&](BuildsSource source) {
            asked += source == BuildsSource::Api ? 'A' : 'P';
            return FakeResponse{source == BuildsSource::Api ? api : plain};
        }, limited).status;
    }
};
}

TEST(PlainAddressIsAskedOnlyWhenGitHubsLimitIsReached) {
    for (const unsigned long status : {200ul, 404ul, 500ul, 0ul}) {
        FakeGitHub github{status, 200, "", false};
        CHECK_EQ(github.Fetch(), status);
        CHECK_EQ(github.asked, std::string("A"));
    }
    for (const unsigned long status : {403ul, 429ul}) {
        FakeGitHub github{status, 200, "", false};
        CHECK_EQ(github.Fetch(), 200ul);
        CHECK_EQ(github.asked, std::string("AP"));
        // The rest of the same check leaves the API alone.
        CHECK_EQ(github.Fetch(), 200ul);
        CHECK_EQ(github.asked, std::string("APP"));
    }
}

TEST(GitHubsLimitIsNamedWhenThePlainAddressGivesNoAnswer) {
    FakeGitHub github{403, 0, "", false};
    CHECK_EQ(github.Fetch(), 403ul);
    FakeGitHub missing{403, 404, "", false};   // An Experimental file that doesn't exist stays "not found".
    CHECK_EQ(missing.Fetch(), 404ul);
}

TEST(OldExperimentalFileFromThePlainAddressIsNotAnEmptyChannel) {
    const UpdateInfo stable{"1.92.300", "", "Flatline-1.92.300-portable.zip", ""};
    const UpdateInfo old{"1.89.282", "", "Flatline-1.89.282-experimental-portable.zip", ""};
    const UpdateInfo same{"1.92.300", "", "Flatline-1.92.300-experimental-portable.zip", ""};
    CHECK(ExperimentalFileMayBeBehind(old, stable, true));
    CHECK(!ExperimentalFileMayBeBehind(old, stable, false));            // The API is never behind: really empty.
    CHECK(!ExperimentalFileMayBeBehind(same, stable, true));
    CHECK(!ExperimentalFileMayBeBehind(std::nullopt, stable, true));    // No Experimental file: really empty.
}

TEST(OnlyADownloadWithItsPublishedChecksumIsInstalled) {
    const std::string sha(64, 'a');
    CHECK(DownloadVerified(sha, sha));
    CHECK(!DownloadVerified(sha, std::string(64, 'b')));
    CHECK(!DownloadVerified("", sha));   // No checksum, no install.
    CHECK(!DownloadVerified("", ""));
}

TEST(BuildsFileAddresses) {
    CHECK(BuildsFileUrl(BuildsSource::Api, L"EeK9X/Flatline", L"latest.json") == L"https://api.github.com/repos/EeK9X/Flatline/contents/latest.json?ref=builds");
    CHECK(BuildsFileUrl(BuildsSource::Plain, L"EeK9X/Flatline", L"latest.json") == L"https://raw.githubusercontent.com/EeK9X/Flatline/builds/latest.json");
}

TEST(UpdateLinkSaysWhatFlatlineIsDoing) {
    CHECK(UpdateLinkText(UpdateWork::None, L"") == L"Check for updates");
    CHECK(UpdateLinkText(UpdateWork::None, L"2.12.490 Experimental") == L"Update to 2.12.490 Experimental");
    CHECK(UpdateLinkText(UpdateWork::Checking, L"2.12.490") == L"Checking\u2026");
    CHECK(UpdateLinkText(UpdateWork::Downloading, L"2.12.490") == L"Downloading\u2026");
}
