#include "check.h"

#include "core/sdr_hdr.h"

#include <algorithm>
#include <array>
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
    // New games start with brighter highlights (2.19); a game that already had SDR to HDR on before 1.51 has them too.
    CHECK(GameRule{}.sdrHdrHighlights == 1);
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

// 2.19: "Off" was the default before, so it stays only where SDR to HDR was on.
TEST(SdrHdrHighlightsFromBefore219) {
    const auto old = [](bool on) {
        GameRule rule;
        rule.sdrHdr = on;
        rule.sdrHdrHighlights = 0;
        GameRules rules;
        rules.Set(L"game.exe", rule);
        std::wstringstream text;
        rules.Write(text);
        std::wstring line = text.str();
        line = line.substr(line.find(L"game.exe"));
        line = line.substr(0, line.rfind(L'|'));   // Without field 26, the colors.
        std::wstringstream cut(line + L"\n");
        GameRules back;
        back.Read(cut);
        return back.Get(L"game.exe");
    };
    CHECK(old(true).sdrHdrHighlights == 0);
    CHECK(old(false).sdrHdrHighlights == 1);
    CHECK(old(true).sdrHdrColors == kSdrHdrColorsDefault);
}

// 2.19: the Colors slider.
TEST(SdrHdrColorsMoveAwayFromGrayAndKeepTheRest) {
    const auto luma = [](const double* c) { return 0.2126 * c[0] + 0.7152 * c[1] + 0.0722 * c[2]; };
    const auto spread = [](const double* c) { return std::max({c[0], c[1], c[2]}) - std::min({c[0], c[1], c[2]}); };
    for (const auto& color : {std::array<double, 3>{0.8, 0.3, 0.2}, {0.1, 0.5, 0.9}, {0.6, 0.6, 0.1}}) {
        double same[3]{color[0], color[1], color[2]};
        SdrHdrColors(same, 100, 5.0);
        for (size_t i = 0; i < 3; ++i) CHECK(same[i] == color[i]);
        double last = spread(color.data());
        for (int percent : {120, 150, 200}) {
            double c[3]{color[0], color[1], color[2]};
            SdrHdrColors(c, percent, 5.0);
            CHECK(spread(c) > last);
            CHECK(Near(luma(c), luma(color.data()), 0.12 * luma(color.data())));   // The edge of BT.2020 may take a little.
            last = spread(c);
        }
    }
    double gray[3]{0.4, 0.4, 0.4};
    SdrHdrColors(gray, 200, 5.0);
    for (double v : gray) CHECK(Near(v, 0.4, 1e-4));
    double red[3]{1.0, 0.0, 0.0};
    SdrHdrColors(red, 200, 1.0);
    CHECK(red[0] > 1.0 && red[1] < 0.0);   // Past BT.709's red, as scRGB writes it.
    for (double v : red) CHECK(std::isfinite(v));
}

// 2.21: games in another API were told "Starting…" for good.
TEST(SdrHdrSaysWhichApisItWorksIn) {
    for (bool atStart : {false, true}) {
        for (uint32_t api : {kMotionApiNone, kMotionApiD3D11, kMotionApiD3D12}) CHECK(SdrHdrWorksIn(api, atStart));
        for (uint32_t api : {kMotionApiD3D9, kMotionApiOpenGl}) CHECK(!SdrHdrWorksIn(api, atStart));
        for (uint32_t api : {kMotionApiD3D10, kMotionApiVulkan}) CHECK(SdrHdrWorksIn(api, atStart) == atStart);
    }
}
