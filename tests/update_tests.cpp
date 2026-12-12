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
