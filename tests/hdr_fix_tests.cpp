#include "check.h"

#include "core/hdr_fix.h"
#include "core/limiter_store.h"

#include <cmath>
#include <sstream>

using namespace spikebuster::core;

namespace {
bool Near(double a, double b, double tolerance) { return std::fabs(a - b) <= tolerance; }
}

TEST(PqRoundTrips) {
    for (double nits : {0.0, 0.01, 1.0, 80.0, 203.0, 1000.0, 4000.0, 10000.0})
        CHECK(Near(NitsFromPq(PqFromNits(nits)), nits, nits * 1e-6 + 1e-6));
    CHECK(Near(PqFromNits(100.0), 0.5081, 0.0005));    // BT.2100 table: 100 nits ~ 0.508.
    CHECK(Near(PqFromNits(1000.0), 0.7518, 0.0005));
}

TEST(Bt2390KeepsMidtonesAndFitsHighlights) {
    // 1000-nit display, 10,000-nit source: dark and mid tones unchanged.
    CHECK(Bt2390(1.0, 1000, 10000) == 1.0);
    CHECK(Bt2390(100.0, 1000, 10000) == 100.0);
    // The brightest source value lands on the display's peak, never above.
    CHECK(Near(Bt2390(10000, 1000, 10000), 1000, 0.5));
    CHECK(Bt2390(4000, 1000, 10000) <= 1000);
    // No reversals: brighter in, never darker out.
    double last = 0;
    for (double nits = 1; nits <= 10000; nits *= 1.05) {
        const double out = Bt2390(nits, 800, 10000);
        CHECK(out + 1e-9 >= last);
        last = out;
    }
    // A display as bright as the source needs nothing.
    CHECK(Bt2390(5000, 10000, 10000) == 5000);
}

TEST(BlackFloorDeepensShadowsOnly) {
    HdrFixSettings settings;
    settings.on = true;
    settings.tonemap = false;
    const auto params = MakeHdrFixParams(settings, 1000);
    CHECK(params.whiteNits == 203);             // 1.50: the HDR standard's white, not Windows' SDR brightness.
    double dark[3]{1.0, 1.0, 1.0};
    ApplyHdrFix(params, dark);
    CHECK(dark[0] < 1.0);                       // sRGB-encoded shadows come out darker on gamma 2.2.
    double white[3]{203, 203, 203};
    ApplyHdrFix(params, white);
    CHECK(Near(white[0], 203, 1e-9));           // The reference white is kept.
    double bright[3]{600, 600, 600};
    ApplyHdrFix(params, bright);
    CHECK(bright[0] == 600);                    // Highlights untouched.
}

TEST(HighlightFitKeepsHue) {
    HdrFixSettings settings;
    settings.on = true;
    settings.blackFloor = false;
    const auto params = MakeHdrFixParams(settings, 800);
    CHECK(params.targetNits == 800);
    double color[3]{4000, 2000, 400};
    ApplyHdrFix(params, color, false);   // HDR10: already BT.2020.
    CHECK(color[0] <= 800);
    CHECK(Near(color[1] / color[0], 0.5, 1e-9));
    CHECK(Near(color[2] / color[0], 0.1, 1e-9));
    // Brightness scales before the fit; 0 peak in the settings means the display's.
    settings.brightnessPct = 150;
    settings.peakNits = 0;
    CHECK(MakeHdrFixParams(settings, 800).gain == 1.5);
    settings.peakNits = 600;
    CHECK(MakeHdrFixParams(settings, 800).targetNits == 600);
    settings.brightnessPct = 100;
    settings.on = false;
    double untouched[3]{4000, 1, 1};
    ApplyHdrFix(MakeHdrFixParams(settings, 800), untouched);
    CHECK(untouched[0] == 4000);
}

TEST(HdrFixSettingsAreSavedPerGame) {
    GameRule rule;
    rule.hdrFix = true;
    rule.hdrBlackFloor = false;
    rule.hdrPeakNits = 750;
    rule.hdrBrightness = 120;
    std::wstring exe;
    GameRule read;
    CHECK(ReadAppProfile(WriteAppProfile(L"game.exe", rule), exe, read));
    CHECK(read.hdrFix && !read.hdrBlackFloor && read.hdrTonemap && read.hdrPeakNits == 750 && read.hdrBrightness == 120);
    GameRules rules;
    rules.Set(L"Game.exe", rule);
    std::wstringstream text;
    rules.Write(text);
    GameRules back;
    back.Read(text);
    const auto again = back.Get(L"game.exe");
    CHECK(again.hdrFix && !again.hdrBlackFloor && again.hdrPeakNits == 750 && again.hdrBrightness == 120);
}

// 1.50: a game set to the display's peak in its own HDR menu is left as it is
// (before, the curve assumed 10,000 nits and dimmed an 800-nit highlight to ~551).
TEST(GameThatFitsTheDisplayIsLeftAlone) {
    HdrFixSettings settings;
    settings.on = true;
    settings.blackFloor = false;
    settings.gamePeakNits = 800;
    auto params = MakeHdrFixParams(settings, 800);
    CHECK(params.targetNits == 0);              // No curve at all.
    double color[3]{800, 400, 100};
    ApplyHdrFix(params, color, false);
    CHECK(color[0] == 800 && color[1] == 400);
    // A game set below the display's peak: also untouched.
    settings.gamePeakNits = 600;
    CHECK(MakeHdrFixParams(settings, 800).targetNits == 0);
    // Brightness raises the game's peak with it: 800 x 150% = 1,200 needs fitting.
    settings.gamePeakNits = 800;
    settings.brightnessPct = 150;
    params = MakeHdrFixParams(settings, 800);
    CHECK(params.targetNits == 800);
    CHECK(Near(params.sourceNits, 1200, 1e-9));
}

TEST(FitStartsFromTheGamesOwnPeak) {
    // 800-nit display. Old curve (10,000-nit source): 400 -> ~369, 800 -> ~551.
    CHECK(Bt2390(400, 800, 10000) < 380);
    CHECK(Bt2390(800, 800, 10000) < 560);
    // A game whose menu says 1,000 nits: mid and upper tones keep their level,
    // only the top 200 nits are folded under the peak.
    CHECK(Bt2390(400, 800, 1000) == 400);
    CHECK(Bt2390(600, 800, 1000) == 600);
    CHECK(Bt2390(800, 800, 1000) > 760);
    CHECK(Near(Bt2390(1000, 800, 1000), 800, 0.5));
    // Above its stated peak the game is held at the display's peak.
    CHECK(Bt2390(3000, 800, 1000) == 800);
    double last = 0;
    for (double nits = 1; nits <= 1000; nits *= 1.02) {
        const double out = Bt2390(nits, 800, 1000);
        CHECK(out + 1e-9 >= last);
        last = out;
    }
    // No game peak set: 10,000 nits, as before.
    HdrFixSettings settings;
    settings.on = true;
    CHECK(MakeHdrFixParams(settings, 800).sourceNits == 10000);
    CHECK(HdrFixSourceNits(0, 1.0) == 10000);
    CHECK(HdrFixSourceNits(20000, 1.0) == 10000);
    CHECK(!HdrFixNeedsFit(800, 800) && HdrFixNeedsFit(1000, 800) && !HdrFixNeedsFit(1000, 0));
}

TEST(BrightestChannelIsMeasuredInBt2020) {
    // Pure scRGB white is white in BT.2020 too.
    const double white[3]{100, 100, 100};
    CHECK(Near(MaxChannelBt2020(white, true), 100, 1e-6));
    // A saturated BT.709 red is less extreme in BT.2020's wider primaries.
    const double red[3]{1000, 0, 0};
    CHECK(Near(MaxChannelBt2020(red, true), 627.4, 0.1));
    // A wide-gamut scRGB color (negative channel) uses its real BT.2020 size,
    // not the size of the negative channel.
    const double wide[3]{-50, 500, 0};
    const double m = MaxChannelBt2020(wide, true);
    CHECK(m < 500 && m > 400);
    // HDR10 is BT.2020 already.
    const double pq[3]{300, 900, 10};
    CHECK(MaxChannelBt2020(pq, false) == 900);
}

TEST(BlackFloorKeepsWideColorsNegativeChannels) {
    HdrFixSettings settings;
    settings.on = true;
    settings.tonemap = false;
    const auto params = MakeHdrFixParams(settings, 800);
    // Before 1.50 the shader re-shaped the size of a negative channel and flipped
    // it back, shifting the hue of colors outside BT.709. Now it stays as it is.
    double color[3]{-2.0, 5.0, 1.0};
    ApplyHdrFix(params, color);
    CHECK(color[0] == -2.0);
    CHECK(color[1] < 5.0 && color[2] < 1.0);
}

TEST(GamePeakIsSavedPerGame) {
    GameRule rule;
    rule.hdrFix = true;
    rule.hdrGamePeakNits = 1000;
    std::wstring exe;
    GameRule read;
    CHECK(ReadAppProfile(WriteAppProfile(L"game.exe", rule), exe, read));
    CHECK(read.hdrGamePeakNits == 1000);
    GameRules rules;
    rules.Set(L"Game.exe", rule);
    std::wstringstream text;
    rules.Write(text);
    GameRules back;
    back.Read(text);
    CHECK(back.Get(L"game.exe").hdrGamePeakNits == 1000);
    // Older files without the value: no peak setting (0).
    GameRule old;
    CHECK(ReadAppProfile(L"exe=game.exe\nhdr-fix=1\n", exe, old) && old.hdrGamePeakNits == 0);
}
