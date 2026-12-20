#include "check.h"

#include "core/feedback.h"

using namespace spikebuster::core;

TEST(WindowsNameTellsTenFromEleven) {
    CHECK_EQ(WindowsName("10.0.26100.4652"), std::string("Windows 11 (10.0.26100.4652)"));
    CHECK_EQ(WindowsName("10.0.22000.1"), std::string("Windows 11 (10.0.22000.1)"));
    CHECK_EQ(WindowsName("10.0.19045.5737"), std::string("Windows 10 (10.0.19045.5737)"));
    CHECK_EQ(WindowsName("6.1.7601.0"), std::string("Windows (6.1.7601.0)"));
    CHECK_EQ(WindowsName(""), std::string("Windows ()"));
    CHECK_EQ(WindowsName("10.0"), std::string("Windows (10.0)"));
    CHECK_EQ(WindowsName("10.0.x"), std::string("Windows (10.0.x)"));
}

TEST(QueryEncodeKeepsOnlySafeCharacters) {
    CHECK_EQ(QueryEncode("Az09-._~"), std::string("Az09-._~"));
    CHECK_EQ(QueryEncode("a b\n#&?=+/"), std::string("a%20b%0A%23%26%3F%3D%2B%2F"));
    CHECK_EQ(QueryEncode("\xC3\xA9"), std::string("%C3%A9"));   // UTF-8 bytes
}

TEST(FeedbackUrlHoldsTheAppVersionAndWindowsOnly) {
    const std::string url = FeedbackUrl("EeK9X/Flatline", "1.80.170", false, "Windows 11 (10.0.26100)");
    CHECK(url.rfind("https://github.com/EeK9X/Flatline/issues/new?body=", 0) == 0);
    CHECK(url.find("Flatline%201.80.170%20%28Stable%29") != std::string::npos);
    CHECK(url.find("Windows%2011%20%2810.0.26100%29") != std::string::npos);
    CHECK(url.find("labels=") == std::string::npos);   // needs write access: GitHub would answer 404
    CHECK(url.find('&') == std::string::npos);         // one query value, nothing else
    CHECK(url.size() < 2000);                          // short enough for any browser
    CHECK(FeedbackUrl("EeK9X/Flatline", "1.80.170", true, "Windows 10 (10.0.19045)").find("%28Experimental%29") != std::string::npos);
}
