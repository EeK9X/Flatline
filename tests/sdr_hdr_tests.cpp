#include "check.h"

#include "core/sdr_hdr.h"

#include <cmath>

using namespace spikebuster::core;

namespace {
bool Near(double a, double b, double e = 1e-6) { return std::fabs(a - b) <= e; }
}

TEST(SdrDecodeCurves) {
    CHECK(Near(SdrDecode(0.0, false), 0.0));
    CHECK(Near(SdrDecode(1.0, false), 1.0));
    CHECK(Near(SdrDecode(0.5, false), std::pow(0.5, 2.2)));
    CHECK(Near(SdrDecode(0.5, true), 0.214041, 1e-5));
    CHECK(SdrDecode(0.02, true) > SdrDecode(0.02, false));   // sRGB: lighter shadows.
    CHECK(Near(SdrDecode(2.0, false), 1.0));
}

TEST(SdrHdrExpandKeepsMidtonesAndReachesPeak) {
    // Below the knee: SDR brightness at paper white.
    CHECK(Near(SdrHdrExpand(0.25, 200, 600, 1.0), 50.0));
    CHECK(Near(SdrHdrExpand(0.5, 200, 600, 1.0), 100.0));
    // White on the peak.
    CHECK(Near(SdrHdrExpand(1.0, 200, 600, 1.0), 600.0));
    // Half the stretch: halfway to the peak.
    CHECK(Near(SdrHdrExpand(1.0, 200, 600, 0.5), 400.0));
    // No stretch, or a peak under paper white: plain SDR.
    CHECK(Near(SdrHdrExpand(1.0, 200, 600, 0.0), 200.0));
    CHECK(Near(SdrHdrExpand(1.0, 300, 250, 1.0), 300.0));
    // Smooth and rising.
    double last = 0;
    for (int i = 0; i <= 100; ++i) {
        const double v = SdrHdrExpand(i / 100.0, 200, 1000, 1.0);
        CHECK(v >= last);
        last = v;
    }
    CHECK(SdrHdrExpand(0.51, 200, 1000, 1.0) - 0.51 * 200 < 0.5);   // No jump at the knee.
}

TEST(SdrHdrLimiterHoldsTheBudget) {
    CHECK(Near(SdrHdrSceneAmount(50, 100, 0), 1.0));      // Limiter off.
    CHECK(Near(SdrHdrSceneAmount(50, 100, 250), 1.0));    // Dark scene: the full stretch fits.
    CHECK(Near(SdrHdrSceneAmount(150, 200, 250), 0.5));   // Half of it fits.
    CHECK(Near(SdrHdrSceneAmount(260, 200, 250), 0.0));   // Brighter than the budget already.
    CHECK(Near(SdrHdrSceneAmount(100, 0, 250), 1.0));     // Nothing to stretch.
    // Darkens fast, brightens slowly.
    CHECK(Near(SdrHdrSmooth(1.0, 0.0), 0.75));
    CHECK(Near(SdrHdrSmooth(0.0, 1.0), 0.05));
    CHECK(Near(SdrHdrBudgetNits(false, 250, 200, 600), 0.0));
    CHECK(Near(SdrHdrBudgetNits(true, 250, 200, 600), 250.0));
    CHECK(Near(SdrHdrBudgetNits(true, 0, 200, 1000), 400.0));
    CHECK(Near(SdrHdrBudgetNits(true, 150, 200, 600), 200.0));   // Never under paper white.
}

TEST(SdrHdrPeakFollowsTheDisplay) {
    CHECK(SdrHdrPeakFor(0, 1000) == kSdrHdrDefaultPeakNits);
    CHECK(SdrHdrPeakFor(800, 600) == 600);
    CHECK(SdrHdrPeakFor(100, 600) == kSdrHdrMinPeakNits);
    CHECK(SdrHdrPeakFor(0, 400) == 400);
}

#include "core/limiter_store.h"

#include <sstream>
#include <string>

TEST(SdrHdrSettingsAreSavedPerGame) {
    GameRule rule;
    rule.sdrHdr = true;
    rule.sdrHdrPeakNits = 650;
    rule.sdrHdrLimit = false;
    rule.sdrHdrSrgb = true;
    std::wstring exe;
    GameRule read;
    CHECK(ReadAppProfile(WriteAppProfile(L"game.exe", rule), exe, read));
    CHECK(read.sdrHdr && read.sdrHdrPeakNits == 650 && !read.sdrHdrLimit && read.sdrHdrSrgb);
    GameRules rules;
    rules.Set(L"Game.exe", rule);
    std::wstringstream text;
    rules.Write(text);
    GameRules back;
    back.Read(text);
    const auto again = back.Get(L"game.exe");
    CHECK(again.sdrHdr && again.sdrHdrPeakNits == 650 && !again.sdrHdrLimit && again.sdrHdrSrgb);
    // Rules files from 1.42 keep the defaults.
    GameRule old;
    CHECK(!old.sdrHdr && old.sdrHdrLimit && !old.sdrHdrSrgb && old.sdrHdrPeakNits == 0);
}

TEST(SdrHdrShoulderFollowsPumbo) {
    // pow 2.5 (PumboAutoHDR): white stays at paper white, the top reaches the peak, and the
    // highlights between rise more slowly than the old square curve.
    CHECK(Near(SdrHdrExpand(1.0, 200, 1000, 1.0), 1000.0));
    CHECK(Near(SdrHdrExpand(0.5, 200, 1000, 1.0), 100.0));
    // Halfway up the shoulder: 150 + 800 x 0.5^2.5.
    CHECK(Near(SdrHdrExpand(0.75, 200, 1000, 1.0), 150.0 + 800.0 * std::pow(0.5, 2.5), 1e-9));
    CHECK(SdrHdrExpand(0.75, 200, 1000, 1.0) < 150.0 + 800.0 * 0.25);
    CHECK(Near(kSdrHdrShoulderPow, 2.5));
}

TEST(SdrHdrBrightColorsBlendLumaAndMax) {
    const double red[3] = {1.0, 0.0, 0.0};
    const double gray[3] = {0.5, 0.5, 0.5};
    const double normalRed = SdrHdrBrightness(red, SdrHdrHighlights::Normal);
    const double brightRed = SdrHdrBrightness(red, SdrHdrHighlights::BrightColors);
    CHECK(Near(normalRed, 0.2126, 1e-3));                         // BT.709 luminance.
    CHECK(Near(brightRed, 1.0 + (0.2126 - 1.0) * 2.0 / 3.0, 1e-3));  // MaxG3D's blend.
    CHECK(brightRed > normalRed);
    // Gray is the same either way.
    CHECK(Near(SdrHdrBrightness(gray, SdrHdrHighlights::Normal), SdrHdrBrightness(gray, SdrHdrHighlights::BrightColors), 1e-9));
}

TEST(SdrHdrHighlightsAreSavedAndOldRulesKeepTheirLook) {
    for (int value : {0, 1, 2}) {
        GameRule rule;
        rule.sdrHdr = true;
        rule.sdrHdrHighlights = value;
        std::wstring exe;
        GameRule read;
        CHECK(ReadAppProfile(WriteAppProfile(L"game.exe", rule), exe, read));
        CHECK(read.sdrHdrHighlights == value);
        GameRules rules;
        rules.Set(L"Game.exe", rule);
        std::wstringstream text;
        rules.Write(text);
        GameRules back;
        back.Read(text);
        CHECK(back.Get(L"game.exe").sdrHdrHighlights == value);
    }
    // New games start with Off; a game that already had SDR to HDR on before 1.51 keeps Normal.
    CHECK(GameRule{}.sdrHdrHighlights == 0);
    GameRule on;
    on.sdrHdr = true;
    std::wstring profile = WriteAppProfile(L"game.exe", on);
    const auto at = profile.find(L"sdr-hdr-highlights=");
    CHECK(at != std::wstring::npos);
    profile.erase(at, profile.find(L'\n', at) - at + 1);
    std::wstring exe;
    GameRule old;
    CHECK(ReadAppProfile(profile, exe, old));
    CHECK(old.sdrHdr && old.sdrHdrHighlights == 1);
}
