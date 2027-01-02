#include "check.h"

#include "core/limiter_store.h"
#include "core/motion.h"
#include "core/vulkan_sharing.h"
#include "core/strobe_guard.h"
#include "core/text.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <sstream>
#include <vector>

using namespace spikebuster::core;

namespace {
bool Near(double a, double b, double eps = 1e-6) { return std::fabs(a - b) <= eps; }

// Total light a pixel puts out over `frames` game frames, summed over every
// subframe the schedule presents: the same image every frame (n), so frames c,
// c-1 and c-2 all have it.
double TotalLight(double n, double tube, double ratio, double gain, int frames, std::vector<double>* perSubframe = nullptr) {
    SubframeSchedule schedule;
    schedule.Reset(ratio);
    double total = 0;
    for (int f = 0; f < frames; ++f) {
        double start = 0;
        const int count = schedule.NextFrame(start);
        for (int i = 0; i < count; ++i) {
            const double light = BeamLight(n, f >= 1 ? n : 0, f >= 2 ? n : 0, tube, ratio, gain, start + i);
            if (perSubframe) perSubframe->push_back(light);
            total += light;
        }
    }
    return total;
}
} // namespace

TEST(SplitScreenSaysWhatItsRightHalfShows) {
    CHECK(MotionSplitLabel(MotionMode::Steady, false, 0) == L"Steady motion");
    CHECK(MotionSplitLabel(MotionMode::Steady, true, 0) == L"Steady motion");   // It needs no permission to strobe, and Flatline gives it none.
    CHECK(MotionSplitLabel(MotionMode::CrtBeam, false, 0) == L"CRT beam");
    CHECK(MotionSplitLabel(MotionMode::CrtBeam, false, 12) == L"Display check: 12 s left");   // Both halves look the same until it ends.
    CHECK(MotionSplitLabel(MotionMode::BlackFrames, true, 0) == L"Black frames · check only");
}

TEST(MotionRatesAt144Hz) {
    const auto bfi = MotionRates(MotionMode::BlackFrames, 144.0);
    CHECK_EQ(bfi.size(), size_t{1});   // 72 fps; 48 fps flickers too hard.
    CHECK_EQ(bfi[0].contentMilliHz, 72000);
    CHECK(Near(bfi[0].ratio, 2.0));
    const auto crt = MotionRates(MotionMode::CrtBeam, 144.0);
    CHECK_EQ(crt.size(), size_t{1});   // 72 fps. 1.60: no 60 fps at 2.4 refreshes (its light swings at 36 Hz).
    CHECK_EQ(crt[0].contentMilliHz, 72000);
    CHECK(!crt[0].fractional);
    const auto pulsar = MotionRates(MotionMode::Pulsar, 144.0);
    CHECK_EQ(pulsar.size(), size_t{1});
    CHECK_EQ(MotionRateLabel(MotionMode::Pulsar, pulsar[0]), std::wstring(L"Up to 72 fps"));
}

TEST(MotionRatesOtherDisplays) {
    CHECK(MotionRates(MotionMode::BlackFrames, 60.0).empty());
    CHECK(MotionRates(MotionMode::Off, 144.0).empty());
    const auto at120 = MotionRates(MotionMode::CrtBeam, 120.0);
    CHECK_EQ(at120.size(), size_t{1});    // 60 fps is already 2 refreshes: no fractional entry.
    CHECK_EQ(at120[0].contentMilliHz, 60000);
    const auto at240 = MotionRates(MotionMode::BlackFrames, 240.0);
    CHECK_EQ(at240.size(), size_t{3});    // 120, 80, 60.
    CHECK_EQ(at240[2].contentMilliHz, 60000);
    CHECK_EQ(PickMotionRate(MotionMode::BlackFrames, 240.0, 60).contentMilliHz, 60000);
    CHECK_EQ(PickMotionRate(MotionMode::BlackFrames, 240.0, 0).contentMilliHz, 120000);
    // A saved 60 fps on a 144 Hz display in black frames mode: nearest offered.
    CHECK_EQ(PickMotionRate(MotionMode::BlackFrames, 144.0, 60).contentMilliHz, 72000);
}

// 1.97: steady motion darkens nothing, so none of the strobing's limits and settings concern it.
TEST(SteadyMotionRunsAtTheDisplaysOwnRate) {
    CHECK(!MotionStrobes(MotionMode::Off));
    CHECK(!MotionStrobes(MotionMode::Steady));
    CHECK(MotionStrobes(MotionMode::BlackFrames) && MotionStrobes(MotionMode::CrtBeam) && MotionStrobes(MotionMode::Pulsar));
    for (double hz : {60.0, 143.99, 240.0}) {
        const auto rates = MotionRates(MotionMode::Steady, hz, true);
        CHECK_EQ(rates.size(), size_t{1});
        CHECK_EQ(rates[0].contentMilliHz, static_cast<int>(std::lround(hz * 1000)));
        CHECK_EQ(rates[0].displayHz, 0);   // The display is never switched to 120 Hz for it.
        CHECK_EQ(PickMotionRate(MotionMode::Steady, hz, 60, 120, true).contentMilliHz, rates[0].contentMilliHz);
    }
    CHECK(MotionRates(MotionMode::Steady, 0).empty());
    CHECK_EQ(MotionRateLabel(MotionMode::Steady, MotionRates(MotionMode::Steady, 143.99)[0]), std::wstring(L"144 pictures a second"));
    CHECK_EQ(MotionOsdRowFor(MotionMode::Steady, 143990, true, static_cast<int32_t>(MotionState::Running)).text, std::wstring(L"Steady motion · on"));
}

TEST(SteadyMotionIsInTheReportAndTheProfile) {
    MotionReport r;
    r.setting = r.game = r.loaded = r.steady = true;
    r.choice = L"Steady motion";
    r.dllVersion = kMotionSteadyDll;
    r.state = static_cast<int32_t>(MotionState::Running);
    r.checkOnly = true;   // The build may not strobe: that is not about this mode.
    r.steadyAdvanced = 1200; r.steadyRepeats = 3; r.steadyCuts = 2;
    r.steadyCompareMicros = 1400; r.steadyShowMicros = 600;
    const auto text = MotionReportText(r);
    CHECK(text.find(L"1200 pictures moved on to their refresh, 3 game frames that were the one before again, 2 shown as they were") != std::wstring::npos);
    CHECK(text.find(L"1.40 ms per game frame and 0.60 ms per refresh") != std::wstring::npos);
    CHECK(text.find(L"Lock check: not made, steady motion sets its own pace. Strobing in this game: none") != std::wstring::npos);
    // 2.00: what a TV with G-SYNC really showed (1.99 counted 144 a second and 813 s), and hitches on their own.
    r.dllVersion = kMotionPaceDll;
    r.steadyTorn = 5; r.steadyLate = 7;
    r.refreshHz = 144; r.landPictures = 117000; r.landLongest = 7900; r.landMillis = 1480000;
    const auto paced = MotionReportText(r);
    CHECK(paced.find(L"2 shown as they were (a cut or a flash) and 5 after a hitch, 7 pictures too late for their refresh.") != std::wstring::npos);
    CHECK(paced.find(L"slips in about 1480 s") != std::wstring::npos);
    CHECK(paced.find(L"7900 pictures (99.9 s); 79.1 pictures a second") != std::wstring::npos);
    r.steady = false;
    CHECK(MotionReportText(r).find(L"  Steady motion:") == std::wstring::npos);
    CHECK(SteadyCostText(0, 0).empty());

    GameRule rule;
    rule.motionMode = static_cast<int>(MotionMode::Steady);
    const auto profile = WriteAppProfile(L"game.exe", rule);
    CHECK(profile.find(L"motion=steady-motion") != std::wstring::npos);
    std::wstring exe;
    GameRule back;
    CHECK(ReadAppProfile(profile, exe, back));
    CHECK_EQ(back.motionMode, static_cast<int>(MotionMode::Steady));
}

TEST(MotionRatioSnapsNearWholeNumbers) {
    CHECK(Near(MotionRatio(143.86, 72.0, false), 2.0));
    CHECK(Near(MotionRatio(144.0, 60.0, false), 2.4));
    CHECK(Near(MotionRatio(144.0, 60.0, true), 2.0));
    CHECK(Near(MotionRatio(119.88, 60.0, false), 2.0));
}

TEST(SubframeScheduleWholeRatio) {
    SubframeSchedule s;
    s.Reset(2.0);
    double start = -1;
    for (int f = 0; f < 5; ++f) {
        CHECK_EQ(s.NextFrame(start), 2);
        CHECK(Near(start, 0.0));   // Frame c's first refresh starts its own scan: no added delay.
    }
}

TEST(SubframeScheduleFractionalRatio) {
    SubframeSchedule s;
    s.Reset(2.4);
    std::vector<int> counts;
    double start = 0;
    int total = 0;
    for (int f = 0; f < 5; ++f) { counts.push_back(s.NextFrame(start)); total += counts.back(); CHECK(start > -1.0 && start <= 0.0 + 1e-9); }
    CHECK_EQ(total, 12);    // 5 frames x 2.4.
    CHECK_EQ(counts[0], 2);
    CHECK_EQ(counts[2], 3);
}

// Every pixel gives off gain x its own light per game frame on average, whatever
// the scan position and ratio: no bands, and brightness only follows the gain.
TEST(BeamConservesLight) {
    for (double ratio : {2.0, 2.4, 3.0, 4.0}) {
        for (double tube : {0.0, 0.13, 0.5, 0.77, 1.0}) {
            for (double n : {0.05, 0.4, 1.0}) {
                const double gain = 0.5;
                const int frames = 50;
                // Skip the first two frames (no c-1, c-2 yet) by differencing two runs.
                const double total = TotalLight(n, tube, ratio, gain, frames) - TotalLight(n, tube, ratio, gain, 10);
                const double expected = n * ratio * gain * (frames - 10);
                // The last frame's light may still be partly ahead of the last window.
                CHECK(std::fabs(total - expected) <= n * ratio * gain + 1e-6);
            }
        }
    }
}

TEST(BeamNeverExceedsOneRefresh) {
    std::vector<double> light;
    TotalLight(1.0, 0.6, 2.4, 1.0, 40, &light);
    for (double l : light) CHECK(l <= 1.0 + 1e-9);
}

// Black frames: global scan at gain 1/ratio puts the whole frame on its first
// refresh and nothing on the others.
TEST(BlackFramesAreBlack) {
    std::vector<double> light;
    TotalLight(0.8, 0.0, 2.0, 0.5, 6, &light);
    CHECK_EQ(light.size(), size_t{12});
    for (size_t i = 4; i < light.size(); ++i) CHECK(Near(light[i], i % 2 == 0 ? 0.8 : 0.0));
}

// The CRT scan lights the top first: top rows on the first refresh, bottom rows
// mostly on the second (at 2 refreshes per frame).
TEST(BeamScansTopToBottom) {
    std::vector<double> top, bottom;
    TotalLight(0.3, 0.05, 2.0, 0.5, 6, &top);
    TotalLight(0.3, 0.6, 2.0, 0.5, 6, &bottom);
    CHECK(top[4] > top[5]);
    CHECK(bottom[5] > bottom[4]);
}

TEST(MotionGainDefaults) {
    CHECK(Near(MotionDefaultGain(MotionMode::BlackFrames, 2.0, false), 0.5));
    CHECK(Near(MotionDefaultGain(MotionMode::BlackFrames, 3.0, false), 1.0 / 3.0));
    CHECK(Near(MotionDefaultGain(MotionMode::CrtBeam, 2.4, false), 0.5));
    CHECK(Near(MotionDefaultGain(MotionMode::CrtBeam, 4.0, false), 0.7));
    CHECK(Near(MotionDefaultGain(MotionMode::CrtBeam, 2.0, true), 1.0));
    // 1.31: HDR has headroom above the game's white, so every mode runs at full brightness.
    CHECK(Near(MotionDefaultGain(MotionMode::BlackFrames, 2.0, true), 1.0));
    CHECK(Near(MotionDefaultGain(MotionMode::Pulsar, 2.0, true), 1.0));
}

TEST(Motion60At120Hz) {
    CHECK(MotionOffers120(144.0, true));
    CHECK(MotionOffers120(165.0, true));
    CHECK(!MotionOffers120(144.0, false));    // No 120 Hz mode on this display.
    CHECK(!MotionOffers120(120.0, true));     // Already 120 Hz: 60 fps is native.
    CHECK(!MotionOffers120(240.0, true));     // 60 fps is 4 refreshes there.
    const auto bfi = MotionRates(MotionMode::BlackFrames, 144.0, true);
    CHECK_EQ(bfi.size(), size_t{2});
    CHECK_EQ(bfi[1].contentMilliHz, 60000);
    CHECK_EQ(bfi[1].displayHz, 120);
    CHECK(Near(bfi[1].ratio, 2.0));
    CHECK_EQ(MotionRateLabel(MotionMode::BlackFrames, bfi[1]), std::wstring(L"60 fps · display at 120 Hz"));
    const auto crt = MotionRates(MotionMode::CrtBeam, 144.0, true);
    CHECK_EQ(crt.size(), size_t{2});          // 72, 60 at 120 Hz.
    CHECK_EQ(crt[1].displayHz, 120);
    const auto pulsar = MotionRates(MotionMode::Pulsar, 144.0, true);
    CHECK_EQ(pulsar.size(), size_t{2});
    CHECK_EQ(MotionRateLabel(MotionMode::Pulsar, pulsar[1]), std::wstring(L"Up to 60 fps · display at 120 Hz"));
    // Picking: the 120 Hz entry when asked for, or when it is nearer to the saved rate than any of the display's own.
    CHECK_EQ(PickMotionRate(MotionMode::BlackFrames, 144.0, 0, 120, true).displayHz, 120);
    CHECK_EQ(PickMotionRate(MotionMode::BlackFrames, 144.0, 0, 0, true).contentMilliHz, 72000);
    CHECK_EQ(PickMotionRate(MotionMode::CrtBeam, 144.0, 72, 0, true).displayHz, 0);
    // 1.60: 60 fps saved for the 2.4-refresh rate (no longer offered) runs at 120 Hz, or at 72 fps without that mode.
    CHECK_EQ(PickMotionRate(MotionMode::CrtBeam, 144.0, 60, 0, true).displayHz, 120);
    CHECK_EQ(PickMotionRate(MotionMode::CrtBeam, 144.0, 60, 0, true).contentMilliHz, 60000);
    CHECK_EQ(PickMotionRate(MotionMode::CrtBeam, 144.0, 60, 0, false).contentMilliHz, 72000);
    CHECK(!PickMotionRate(MotionMode::CrtBeam, 144.0, 60, 0, false).fractional);
    // Without a 120 Hz mode a saved 120 Hz choice falls back to the first offered.
    CHECK_EQ(PickMotionRate(MotionMode::BlackFrames, 144.0, 0, 120, false).contentMilliHz, 72000);
}

TEST(MotionGammaRoundTrip) {
    for (double v : {0.0, 0.2, 0.5, 1.0}) CHECK(Near(MotionEncode(MotionDecode(v, 2.2), 2.2), v, 1e-9));
}

namespace {
FrameRecord Present(int64_t qpc, float between, float display) {
    FrameRecord f;
    f.presentQpc = static_cast<uint64_t>(qpc);
    f.swapChain = 7;
    f.msBetweenPresents = between;
    f.msBetweenDisplayChange = display;
    f.msUntilDisplayed = 10;
    return f;
}
} // namespace

// 72 fps game with Flatline's presenter at 144 Hz in the same process: Flatline
// must count the game's 72 frames, not the presenter's 144 pictures.
TEST(DropOverlayPresentsKeepsOnlyTheGamesFrames) {
    std::vector<FrameRecord> frames;
    for (int i = 0; i < 12; ++i) {
        auto overlay = Present(1'000'000 + i * 69444, 6.94f, 6.94f);
        overlay.swapChain = 99;
        frames.push_back(overlay);
        if (i % 2 == 0) frames.push_back(Present(1'000'100 + i * 69444, 13.89f, 13.89f));
    }
    auto untouched = frames;
    CHECK_EQ(DropOverlayPresents(untouched, 0), size_t{0});   // Motion clarity not running.
    CHECK_EQ(untouched.size(), size_t{18});
    CHECK_EQ(DropOverlayPresents(frames, 99), size_t{12});
    CHECK_EQ(frames.size(), size_t{6});
    for (const auto& f : frames) {
        CHECK_EQ(f.swapChain, uint64_t{7});
        CHECK(std::fabs(f.msBetweenPresents - 13.89f) < 0.001f);
    }
}

TEST(MotionRulesRoundTrip) {
    GameRules rules;
    GameRule rule;
    rule.motionMode = 2;
    rule.motionFps = 60;
    rules.Set(L"Game.exe", rule);
    std::wostringstream out;
    rules.Write(out);
    GameRules back;
    std::wistringstream in(out.str());
    back.Read(in);
    CHECK_EQ(back.Get(L"game.exe").motionMode, 2);
    CHECK_EQ(back.Get(L"game.exe").motionFps, 60);
    // A 1.23 line (seven fields) reads as motion off.
    std::wistringstream old(L"old.exe|1|90|0|2|0|-1\n");
    back.Read(old);
    CHECK_EQ(back.Get(L"old.exe").motionMode, 0);
    std::wstring exe;
    GameRule fromProfile;
    CHECK(ReadAppProfile(WriteAppProfile(L"Game.exe", rule), exe, fromProfile));
    CHECK_EQ(fromProfile.motionMode, 2);
    CHECK_EQ(fromProfile.motionFps, 60);
    // 1.31: the 120 Hz display choice, in both files; a 1.30 line reads as 0.
    rule.motionHz = 120;
    rules.Set(L"Game.exe", rule);
    std::wostringstream out2;
    rules.Write(out2);
    std::wistringstream in2(out2.str());
    back.Read(in2);
    CHECK_EQ(back.Get(L"game.exe").motionHz, 120);
    CHECK(ReadAppProfile(WriteAppProfile(L"Game.exe", rule), exe, fromProfile));
    CHECK_EQ(fromProfile.motionHz, 120);
    std::wistringstream v130(L"v130.exe|1|90|0|2|0|-1|1|72\n");
    back.Read(v130);
    CHECK_EQ(back.Get(L"v130.exe").motionHz, 0);
}

namespace {
// Histogram of `samples` samples all at `light` (fraction of peak per refresh).
void FillBins(float* bins, double light, double samples) {
    for (int i = 0; i < 2 * kAblBins; ++i) bins[i] = 0;
    int b = 0;
    while (b < kAblBins - 1 && light >= AblBinUpper(b)) ++b;
    bins[2 * b] += static_cast<float>(samples);
    bins[2 * b + 1] += static_cast<float>(samples * light);
}
} // namespace

TEST(AblBinsAndBudget) {
    CHECK(Near(AblBinUpper(kAblBins - 2), 1.0));
    CHECK(Near(AblBinUpper(kAblBins - 3), std::sqrt(0.5)));
    CHECK(AblBinUpper(kAblBins - 1) > 1e20);
    CHECK(Near(AblBudgetNits(0, 1000), kAblDefaultBudgetNits));
    CHECK(Near(AblBudgetNits(300, 1000), 300));
    CHECK(Near(AblBudgetNits(1500, 1000), 1000));   // Never above the peak.
    CHECK(Near(AblBudgetNits(0, 200), 200));
}

TEST(AblDarkSceneIsLeftAlone) {
    float bins[2 * kAblBins];
    // Lit refresh at 20% of a 1000-nit peak (200 nits) is within a 250-nit budget.
    FillBins(bins, 0.2, 2304);
    CHECK(Near(AblDemand(bins, 1.0), 0.2));
    CHECK(Near(AblTargetCeiling(bins, 1000, 250, 2.0), 1.0));
}

TEST(AblBrightSceneGetsCeiling) {
    float bins[2 * kAblBins];
    // Half the screen at 0.6 of peak in the lit refresh (game: 0.3), the rest dark: 300 nits average.
    for (int i = 0; i < 2 * kAblBins; ++i) bins[i] = 0;
    FillBins(bins, 0.6, 1152);
    bins[0] += 1152.0f;
    CHECK(Near(AblDemand(bins, 1.0), 0.3, 1e-6));
    const double c = AblTargetCeiling(bins, 1000, 250, 2.0);
    // Demand at the ceiling: half the samples at c = 0.25 -> c = 0.5.
    CHECK(Near(c, 0.5, 1e-3));
    CHECK(AblDemand(bins, c) <= 0.25 + 1e-6);
}

TEST(AblNeverBelowTheGamesOwnLight) {
    float bins[2 * kAblBins];
    // A white screen: the game alone asks for 0.4 of peak (400 nits > 250 budget).
    FillBins(bins, 0.8, 2304);
    CHECK(Near(AblGameAverage(bins, 2.0), 0.4));
    const double c = AblTargetCeiling(bins, 1000, 250, 2.0);
    CHECK(Near(c, 0.4, 1e-3));   // Lit refresh at the game's own level: no more than without motion clarity.
}

TEST(AblSmootherDownFastUpSlow) {
    AblSmoother s;
    CHECK(Near(s.Update(0.5), 0.75));
    for (int i = 0; i < 10; ++i) s.Update(0.5);
    CHECK(Near(s.value, 0.5, 1e-3));
    s.Update(1.0);
    CHECK(s.value < 0.52);
    for (int i = 0; i < 200; ++i) s.Update(1.0);
    CHECK(s.value > 0.99);
}

TEST(LcdSaverPicksStyleByRatio) {
    CHECK(LcdSaverFor(2.0) == LcdSaverStyle::Sudden);
    CHECK(LcdSaverFor(2.01) == LcdSaverStyle::Sudden);
    CHECK(LcdSaverFor(4.0) == LcdSaverStyle::Gradual);
    CHECK(LcdSaverFor(6.0) == LcdSaverStyle::Gradual);
    CHECK(LcdSaverFor(3.0) == LcdSaverStyle::Off);   // Odd: alternates by itself.
    CHECK(LcdSaverFor(2.4) == LcdSaverStyle::Off);   // Fractional: alternates too.
    CHECK(LcdSaverFor(1.0) == LcdSaverStyle::Off);
}

TEST(LcdSaverPhaseHoldsAndSlides) {
    const double s = 1e7;
    CHECK(Near(LcdSaverPhase(LcdSaverStyle::Off, 3 * s, s), 0));
    CHECK(Near(LcdSaverPhase(LcdSaverStyle::Sudden, 1 * s, s), 0));
    CHECK(Near(LcdSaverPhase(LcdSaverStyle::Sudden, 5.25 * s, s), 0.5));
    CHECK(Near(LcdSaverPhase(LcdSaverStyle::Sudden, 7 * s, s), 1));
    CHECK(Near(LcdSaverPhase(LcdSaverStyle::Sudden, 10.75 * s, s), 0.5));
    CHECK(Near(LcdSaverPhase(LcdSaverStyle::Sudden, 12 * s, s), 0));
    // Equal time at each side over a whole cycle.
    double sum = 0;
    for (int i = 0; i < 1100; ++i) sum += LcdSaverPhase(LcdSaverStyle::Sudden, i * 0.01 * s, s);
    CHECK(Near(sum / 1100, 0.5, 0.01));
    CHECK(Near(LcdSaverPhase(LcdSaverStyle::Gradual, 250 * s, s), 0.5));
    CHECK(Near(LcdSaverPhase(LcdSaverStyle::Gradual, 750 * s, s), 0.5));
    CHECK(Near(LcdSaverPhase(LcdSaverStyle::Gradual, 500 * s, s), 1));
}

TEST(LcdSaverPhaseKeepsLightPerFrame) {
    // A shift by `phase` refreshes is the beam start moved by phase / ratio.
    for (double phase : {0.0, 0.3, 0.5, 1.0}) {
        std::vector<double> sub;
        const double total = TotalLight(0.8, phase / 2.0, 2.0, 0.5, 20, &sub);
        CHECK(Near(total, 0.8 * 2.0 * 0.5 * 20, 0.8 * 2.0 * 0.5 * 1.01));   // All but the last frame's carry.
        if (phase == 1.0) { CHECK(Near(sub[10], 0)); CHECK(Near(sub[11], 0.8)); }   // Light moved to the second refresh.
        if (phase == 0.0) { CHECK(Near(sub[10], 0.8)); CHECK(Near(sub[11], 0)); }
    }
}

// ---------------------------------------------------------------------------
// 1.49: CRT beam's global refresh and colors kept together (core::BeamLightRgb).
// ---------------------------------------------------------------------------

namespace {
// Each subframe's light for one pixel shown every frame (n), as TotalLight does.
std::vector<std::array<double, 3>> RgbSubframes(const double n[3], double tube, double ratio, double gain, int scan, int frames) {
    SubframeSchedule schedule;
    schedule.Reset(ratio);
    const double zero[3]{0, 0, 0};
    std::vector<std::array<double, 3>> out;
    for (int f = 0; f < frames; ++f) {
        double start = 0;
        const int count = schedule.NextFrame(start);
        for (int i = 0; i < count; ++i) {
            std::array<double, 3> light{};
            BeamLightRgb(n, f >= 1 ? n : zero, f >= 2 ? n : zero, tube, ratio, gain, start + i, scan, light.data());
            out.push_back(light);
        }
    }
    return out;
}
} // namespace

TEST(CrtScanValues) {
    CHECK(CrtScanFromInt(0) == CrtScan::Rolling);
    CHECK(CrtScanFromInt(1) == CrtScan::Global);
    CHECK(CrtScanFromInt(2) == CrtScan::Sharp);      // 1.52: Rolling, sharper.
    CHECK(CrtScanFromInt(7) == CrtScan::Rolling);    // Unknown values from a newer settings file: rolling.
    CHECK(CrtScanFromInt(-1) == CrtScan::Rolling);
    CHECK_EQ(MotionShaderScan(MotionMode::CrtBeam, CrtScan::Rolling), kShaderScanRolling + kShaderScanKeepColors);
    CHECK_EQ(MotionShaderScan(MotionMode::CrtBeam, CrtScan::Global), kShaderScanKeepColors);
    CHECK_EQ(MotionShaderScan(MotionMode::CrtBeam, CrtScan::Sharp), kShaderScanRolling + kShaderScanKeepColors + kShaderScanSharp);
    CHECK_EQ(MotionShaderScan(MotionMode::BlackFrames, CrtScan::Sharp), 0);
    // Black frames and Pulsar-style keep the shader's old value, whatever the setting.
    CHECK_EQ(MotionShaderScan(MotionMode::BlackFrames, CrtScan::Global), 0);
    CHECK_EQ(MotionShaderScan(MotionMode::Pulsar, CrtScan::Rolling), 0);
    CHECK_EQ(MotionShaderScan(MotionMode::Off, CrtScan::Global), 0);
}

TEST(BeamLightRgbMatchesOldFormulaForGray) {
    // A gray pixel has no colors to keep apart: every scan gives the old result.
    for (double ratio : {2.0, 2.4, 3.0, 4.0}) {
        for (double n : {0.0, 0.05, 0.3, 0.8, 1.0}) {
            for (double tube : {0.0, 0.37, 0.99}) {
                for (double ws : {-0.4, 0.0, 0.6, 1.0, 2.0}) {
                    const double px[3]{n, n, n};
                    double rolling[3]{}, oldRolling[3]{};
                    BeamLightRgb(px, px, px, tube, ratio, 0.6, ws, kShaderScanRolling + kShaderScanKeepColors, rolling);
                    BeamLightRgb(px, px, px, tube, ratio, 0.6, ws, kShaderScanRolling, oldRolling);
                    const double old = BeamLight(n, n, n, tube, ratio, 0.6, ws);
                    for (int c = 0; c < 3; ++c) { CHECK(Near(rolling[c], old)); CHECK(Near(oldRolling[c], old)); }
                    double global[3]{};
                    BeamLightRgb(px, px, px, tube, ratio, 0.6, ws, kShaderScanKeepColors, global);
                    CHECK(Near(global[0], BeamLight(n, n, n, 0.0, ratio, 0.6, ws)));
                }
            }
        }
    }
}

TEST(GlobalRefreshKeepsBrightnessPerFrame) {
    // Light per game frame is gain x ratio x the pixel, as with the rolling scan.
    for (double ratio : {2.0, 2.4, 3.0}) {
        const double px[3]{0.9, 0.4, 0.05};
        const auto light = RgbSubframes(px, 0.0, ratio, 0.7, kShaderScanKeepColors, 60);
        double total[3]{};
        // Skip the first frames (the trail of frames before the start is missing).
        for (size_t i = 10; i < light.size(); ++i) for (int c = 0; c < 3; ++c) total[c] += light[i][c];
        const double refreshes = static_cast<double>(light.size() - 10);
        for (int c = 0; c < 3; ++c) CHECK(Near(total[c] / refreshes, px[c] * 0.7, 0.01));
    }
}

TEST(GlobalRefreshHasNoBandsOnAMismatchedDisplay) {
    // The display adds up light as gamma 2.4 while Flatline encodes for 2.2, and
    // crushes the darkest steps to black: rows split differently over the
    // refreshes come out at different brightness with the rolling scan (bands),
    // while global refresh splits every row the same way.
    auto seen = [](double linear) {
        const double encoded = MotionEncode(linear, 2.2);
        return encoded < 10.0 / 255.0 ? 0.0 : std::pow(encoded, 2.4);
    };
    auto rowBrightness = [&](double tube, int scan) {
        const double px[3]{0.5, 0.5, 0.5};
        const auto light = RgbSubframes(px, tube, 2.4, 0.5, scan, 60);
        double sum = 0;
        for (size_t i = 12; i < light.size(); ++i) sum += seen(light[i][0]);
        return sum / static_cast<double>(light.size() - 12);
    };
    double rollingMin = 1e9, rollingMax = 0, globalMin = 1e9, globalMax = 0;
    for (int row = 0; row < 40; ++row) {
        const double tube = (row + 0.5) / 40.0;
        const double r = rowBrightness(tube, kShaderScanRolling + kShaderScanKeepColors);
        const double g = rowBrightness(tube, kShaderScanKeepColors);
        rollingMin = std::min(rollingMin, r); rollingMax = std::max(rollingMax, r);
        globalMin = std::min(globalMin, g); globalMax = std::max(globalMax, g);
    }
    CHECK((rollingMax - rollingMin) / rollingMax > 0.003);   // Rows differ with the rolling scan (bands).
    CHECK(Near(globalMax, globalMin, 1e-12));        // Every row the same with global refresh.
}

TEST(KeepColorsKeepsEachRefreshsColor) {
    // A bright, saturated red: red spills into the second refresh, green and blue don't.
    const double px[3]{1.0, 0.2, 0.1};
    const double zero[3]{0, 0, 0};
    for (int scan : {kShaderScanKeepColors, kShaderScanKeepColors + kShaderScanRolling}) {
        double first[3]{}, second[3]{};
        BeamLightRgb(px, zero, zero, 0.0, 2.0, 0.7, 0.0, scan, first);
        BeamLightRgb(px, zero, zero, 0.0, 2.0, 0.7, 1.0, scan, second);
        // Same light in total as the old per-channel spread...
        double oldFirst[3]{}, oldSecond[3]{};
        BeamLightRgb(px, zero, zero, 0.0, 2.0, 0.7, 0.0, scan & kShaderScanRolling, oldFirst);
        BeamLightRgb(px, zero, zero, 0.0, 2.0, 0.7, 1.0, scan & kShaderScanRolling, oldSecond);
        for (int c = 0; c < 3; ++c) CHECK(Near(first[c] + second[c], oldFirst[c] + oldSecond[c]));
        // ...but both refreshes have the pixel's own color (red : green : blue = 10 : 2 : 1).
        CHECK(Near(first[1] / first[0], 0.2));
        CHECK(Near(first[2] / first[0], 0.1));
        CHECK(second[0] > 0);
        CHECK(Near(second[1] / second[0], 0.2));
        // The old way: the first refresh is grayer (green at 2x its share), the second pure red.
        CHECK(oldFirst[1] / oldFirst[0] > 0.25);
        CHECK(Near(oldSecond[1], 0.0));
        // Never more than full brightness in a refresh.
        for (int c = 0; c < 3; ++c) { CHECK(first[c] <= 1.0 + 1e-9); CHECK(second[c] <= 1.0 + 1e-9); }
    }
}

TEST(KeepColorsBlackStaysBlack) {
    const double black[3]{0, 0, 0};
    double out[3]{1, 1, 1};
    BeamLightRgb(black, black, black, 0.5, 2.4, 0.5, 0.6, kShaderScanKeepColors + kShaderScanRolling, out);
    for (double v : out) CHECK(Near(v, 0.0));
}

// 1.52 Rolling, sharper (Lottes' anti scan-and-hold row timing).
TEST(SharpenStartKeepsWholeNumbersAndMovesPastTheMiddle) {
    for (double w : {-3.0, -1.0, 0.0, 1.0, 2.0, 5.0}) {
        CHECK(Near(SharpenStart(w), w));
        CHECK(Near(SharpenStart(w + 0.5), w + 0.5));   // The exact middle stays.
        CHECK(SharpenStart(w + 0.25) - w < 0.001);      // A quarter in: almost at the start...
        CHECK(w + 1.0 - SharpenStart(w + 0.75) < 0.001);   // ...three quarters: almost at the end.
    }
    // Always in order (rows never swap) and never leaves its refresh.
    double last = -2.0;
    for (int i = 0; i <= 4000; ++i) {
        const double s = -2.0 + i * 0.001;
        const double t = SharpenStart(s);
        CHECK(t >= last - 1e-12);
        CHECK(t >= std::floor(s) - 1e-12 && t <= std::floor(s) + 1.0 + 1e-12);
        last = t;
    }
}

TEST(SharpRollingKeepsBrightnessPerFrame) {
    const int scan = kShaderScanRolling + kShaderScanKeepColors + kShaderScanSharp;
    for (double ratio : {2.0, 2.4, 3.0, 4.0}) {
        for (double tube : {0.0, 0.13, 0.37, 0.5, 0.81, 0.99}) {
            const double px[3]{0.9, 0.4, 0.05};
            const auto light = RgbSubframes(px, tube, ratio, 0.7, scan, 60);
            double total[3]{};
            for (size_t i = 10; i < light.size(); ++i) for (int c = 0; c < 3; ++c) total[c] += light[i][c];
            const double refreshes = static_cast<double>(light.size() - 10);
            for (int c = 0; c < 3; ++c) CHECK(Near(total[c] / refreshes, px[c] * 0.7, 0.01));
        }
    }
}

TEST(SharpRollingLightsMostRowsInOneRefresh) {
    // 2 refreshes per frame at gain 1/2: each frame's light lasts one refresh.
    // A row is sharp when one refresh carries (nearly) all of it.
    auto sharpRows = [](int scan) {
        int count = 0;
        const double px[3]{1.0, 1.0, 1.0}, zero[3]{0, 0, 0};
        for (int row = 0; row < 200; ++row) {
            const double tube = (row + 0.5) / 200.0;
            double best = 0;
            for (int w = 0; w < 3; ++w) {
                double out[3]{};
                BeamLightRgb(px, zero, zero, tube, 2.0, 0.5, w, scan, out);
                best = std::max(best, out[0]);
            }
            if (best > 0.98) ++count;
        }
        return count;
    };
    const int rolling = sharpRows(kShaderScanRolling + kShaderScanKeepColors);
    const int sharp = sharpRows(kShaderScanRolling + kShaderScanKeepColors + kShaderScanSharp);
    CHECK(rolling < 10);    // Plain rolling: only rows right at a refresh's start.
    CHECK(sharp > 140);     // Sharper: most rows.
}

TEST(SharpRollingLcdGuardShiftStillSlides) {
    // The LCD guard's shift is added after the sharpening: a half-refresh shift
    // moves every row's light by exactly half a refresh.
    const double px[3]{1.0, 1.0, 1.0}, zero[3]{0, 0, 0};
    const int scan = kShaderScanRolling + kShaderScanKeepColors + kShaderScanSharp;
    for (double tube : {0.1, 0.3, 0.6}) {
        const double start = SharpenStart(tube * 2.0);
        double out[3]{};
        BeamLightRgb(px, zero, zero, tube, 2.0, 0.5, std::floor(start + 0.5), scan, out, 0.5);
        const double expected = std::max(0.0, std::min(start + 1.5, std::floor(start + 0.5) + 1.0) - std::max(start + 0.5, std::floor(start + 0.5)));
        CHECK(Near(out[0], expected));
    }
}

// 1.63: on the first real PC motion clarity never started, and neither the
// Motion tab nor the report said why. The report now always has its lines.
namespace {
bool Has(const std::wstring& text, const wchar_t* part) { return text.find(part) != std::wstring::npos; }

MotionReport ReadyReport() {
    MotionReport r;
    r.setting = true;
    r.game = true;
    r.choice = L"CRT beam, 60 fps \u00B7 display at 120 Hz";
    r.display = L"switched to 120 Hz from 144 Hz";
    r.loaded = true;
    r.dllVersion = kMotionReasonsDll;
    r.state = static_cast<int32_t>(MotionState::Paused);
    r.api = L"DirectX 11";
    r.refreshHz = 120;
    r.ratio = 2;
    return r;
}
} // namespace

TEST(MotionReportAlwaysSaysTheSettingAndTheGame) {
    MotionReport none;
    CHECK(MotionReportText(none) == L"Motion clarity (experimental): setting off, no game\n");
    none.setting = true;
    none.game = true;
    CHECK(MotionReportText(none) == L"Motion clarity (experimental): setting on, this game: off, Flatline's limiter is not in the game\n");
    auto r = ReadyReport();
    const auto text = MotionReportText(r);
    CHECK(Has(text, L"setting on, this game: CRT beam, 60 fps \u00B7 display at 120 Hz, display switched to 120 Hz from 144 Hz, state: ready, not showing\n"));
    CHECK(Has(text, L"Setup: no step failed. For a first picture: shared images no, own swap chain no, game frame no, copy finished no (no shared fence)\n"));
    CHECK(Has(text, L"Window shown 0 times, frames handed over 0, pictures 0, game frames 0"));
    CHECK(Has(text, L"DirectX 11, refresh 120 Hz, 2 refreshes each, display timing not reported"));
    CHECK(text.back() == L'\n');
}

TEST(MotionReportSaysWhyItIsNotShowing) {
    auto r = ReadyReport();
    r.wait = static_cast<int32_t>(MotionWait::OtherWindow);
    r.waitSeen = (1u << static_cast<uint32_t>(MotionWait::Starting)) | (1u << static_cast<uint32_t>(MotionWait::OtherWindow));
    auto text = MotionReportText(r);
    CHECK(Has(text, L"  Not showing now because: another window of the game is in front, not the one it draws in. "
                    L"Reasons seen in this run: Flatline's presenter is starting; another window of the game is in front, not the one it draws in\n"));
    // After a failure the reason of the moment is left out (it would be the last one before the failure): what was seen stays.
    r.state = static_cast<int32_t>(MotionState::Failed);
    text = MotionReportText(r);
    CHECK(!Has(text, L"Not showing now because"));
    CHECK(Has(text, L"  Reasons seen in this run: Flatline's presenter is starting; another window"));
    r.state = static_cast<int32_t>(MotionState::Paused);
    r.wait = 0;
    r.waitSeen = 0;
    CHECK(Has(MotionReportText(r), L"  Reasons seen in this run: none\n"));
    // Every reason and every step has words of its own (a new one must get them too).
    for (int32_t wait = 1; wait <= static_cast<int32_t>(MotionWait::FirstFrame); ++wait) {
        CHECK(!MotionWaitText(wait).empty());
        CHECK(!Has(MotionWaitText(wait), L"reason "));
    }
    for (int32_t step = 1; step <= static_cast<int32_t>(MotionStep::PresentPicture); ++step) {
        CHECK(!MotionStepText(step).empty());
        CHECK(!Has(MotionStepText(step), L"step "));
    }
    CHECK(MotionWaitText(0).empty());
    CHECK(MotionStepText(0).empty());
}

TEST(MotionReportNamesTheSetupStepThatFailed) {
    auto r = ReadyReport();
    r.state = static_cast<int32_t>(MotionState::Unsupported);
    r.error = kMotionErrorSharing;
    r.step = static_cast<int32_t>(MotionStep::OpenImages);
    r.stepError = static_cast<int32_t>(0x80070057);
    const auto text = MotionReportText(r);
    CHECK(Has(text, L"state: not supported (0x464C0008)\n"));
    CHECK(Has(text, L"Setup: failed at opening the shared images on the game's device (0x80070057). For a first picture: "));
    // A copy that never finishes shows as: everything there but the finished copy.
    CHECK(MotionHaveText(kMotionHaveImages | kMotionHaveSwapChain | kMotionHaveFrame | kMotionHaveFence) ==
          L"shared images yes, own swap chain yes, game frame yes, copy finished no (shared fence)");
    CHECK(MotionHaveText(kMotionHaveAll) == L"shared images yes, own swap chain yes, game frame yes, copy finished yes (shared fence)");
}

TEST(MotionReportWithAnOlderLimiterInTheGame) {
    auto r = ReadyReport();
    r.dllVersion = 15900;
    CHECK(Has(MotionReportText(r), L"The game runs an older Flatline limiter (15900): restart the game.\n"));
    // 1.60 and 1.61 have the presenter but not the reasons: counters only, the rest says unknown.
    r.dllVersion = kMotionPresenterDll;
    r.pictures = 240;
    r.frames = 120;
    const auto text = MotionReportText(r);
    CHECK(!Has(text, L"Reasons seen in this run"));
    CHECK(Has(text, L"Window shown unknown, frames handed over unknown, pictures 240, game frames 120"));
}

TEST(MotionReadyTextSaysWhetherItHasShownAtAll) {
    const std::wstring ready = L"Ready. It shows while the game's window is in front.";
    CHECK(ready.find(L':') == std::wstring::npos);   // 1.85 (EeK): "Status: Ready: ..." read as a double colon.
    CHECK(MotionReadyText(false, 0, 0) == ready);   // An older limiter in the game: nothing more is known.
    CHECK(MotionReadyText(true, 0, 0) == ready + L" Not shown in this game yet.");
    CHECK(MotionReadyText(true, 1, 0) == ready);
    // Flatline's own window in front is no news; a window of the game that isn't the one it draws in is.
    const uint32_t usual = (1u << static_cast<uint32_t>(MotionWait::Starting)) | (1u << static_cast<uint32_t>(MotionWait::OtherApp)) |
                           (1u << static_cast<uint32_t>(MotionWait::FirstFrame));
    CHECK(MotionReadyText(true, 0, usual) == ready + L" Not shown in this game yet.");
    CHECK(MotionReadyText(true, 0, usual | (1u << static_cast<uint32_t>(MotionWait::OtherWindow))) ==
          ready + L" Not shown in this game yet. Seen so far: another window of the game is in front, not the one it draws in.");
}

TEST(MotionNoticeIsSaidOncePerState) {
    const auto off = static_cast<int32_t>(MotionState::Off), running = static_cast<int32_t>(MotionState::Running),
               paused = static_cast<int32_t>(MotionState::Paused), unsupported = static_cast<int32_t>(MotionState::Unsupported),
               failed = static_cast<int32_t>(MotionState::Failed);
    CHECK(MotionNoticeFor(off, 0) == MotionNotice::None);
    CHECK(MotionNoticeFor(paused, 0) == MotionNotice::None);
    CHECK(MotionNoticeFor(running, 0) == MotionNotice::Showing);
    CHECK(MotionNoticeFor(running, running) == MotionNotice::None);
    CHECK(MotionNoticeFor(paused, running) == MotionNotice::None);   // To Flatline's window and back: not again.
    CHECK(MotionNoticeFor(unsupported, 0) == MotionNotice::CantRun);
    CHECK(MotionNoticeFor(unsupported, unsupported) == MotionNotice::None);
    CHECK(MotionNoticeFor(failed, running) == MotionNotice::CantRun);
    CHECK(MotionNoticeFor(running, failed) == MotionNotice::Showing);
}

TEST(MotionHealthTextSaysOnlyWhatHappened) {
    CHECK(MotionHealthText(false, 0, 0, false).empty());
    CHECK(MotionHealthText(false, 1, 0, false) == L" \u00B7 held steady 1 time");
    CHECK(MotionHealthText(false, 2, 7, false) == L" \u00B7 held steady 2 times \u00B7 display skipped 7 refreshes");
    CHECK(MotionHealthText(true, 2, 1, true).find(L"held steady until") != std::wstring::npos);
    CHECK(MotionHealthText(true, 2, 1, true).find(L"show twice") == std::wstring::npos);   // Not while held: nothing strobes.
    CHECK(MotionHealthText(false, 0, 0, true) == L" \u00B7 some frames show twice: the game runs below this rate");
}

TEST(MotionOverlayRowSaysTheModeTheRateAndWhetherItShows) {
    const auto running = static_cast<int32_t>(MotionState::Running), paused = static_cast<int32_t>(MotionState::Paused),
               unsupported = static_cast<int32_t>(MotionState::Unsupported), failed = static_cast<int32_t>(MotionState::Failed),
               off = static_cast<int32_t>(MotionState::Off);
    // No mode picked for the game: no row.
    CHECK(MotionOsdRowFor(MotionMode::Off, 60000, true, running).text.empty());
    auto row = MotionOsdRowFor(MotionMode::CrtBeam, 60000, true, running);
    CHECK_EQ(row.text, std::wstring(L"CRT beam · 60 fps"));
    CHECK(row.tone == MotionOsdTone::Showing);
    row = MotionOsdRowFor(MotionMode::BlackFrames, 71995, true, running);
    CHECK_EQ(row.text, std::wstring(L"Black frames · 72 fps"));
    // Picked, but not showing: the row says so instead of looking like it works.
    row = MotionOsdRowFor(MotionMode::BlackFrames, 60000, true, paused);
    CHECK_EQ(row.text, std::wstring(L"Black frames · not showing"));
    CHECK(row.tone == MotionOsdTone::Waiting);
    row = MotionOsdRowFor(MotionMode::CrtBeam, 60000, true, off);
    CHECK_EQ(row.text, std::wstring(L"CRT beam · not showing"));
    CHECK(row.tone == MotionOsdTone::Waiting);
    row = MotionOsdRowFor(MotionMode::CrtBeam, 60000, false, running);   // Another game's status: not this game's.
    CHECK_EQ(row.text, std::wstring(L"CRT beam · starting"));
    CHECK(row.tone == MotionOsdTone::Waiting);
    for (const auto state : {unsupported, failed}) {
        row = MotionOsdRowFor(MotionMode::CrtBeam, 60000, true, state);
        CHECK_EQ(row.text, std::wstring(L"CRT beam · can't run"));
        CHECK(row.tone == MotionOsdTone::CantRun);
    }
    row = MotionOsdRowFor(MotionMode::BlackFrames, 0, true, running);   // A 60 Hz display.
    CHECK_EQ(row.text, std::wstring(L"Black frames · display too slow"));
    CHECK(row.tone == MotionOsdTone::CantRun);
}

TEST(MotionCheckOnlyReadsAsCheckOnlyEverywhere) {
    const auto checking = static_cast<int32_t>(MotionState::Checking);
    // 1.64: the state has its own words, so nothing reads as "showing" while only measuring.
    CHECK(MotionStateName(checking).find(L"check only") != std::wstring::npos);
    const auto row = MotionOsdRowFor(MotionMode::BlackFrames, 60000, true, checking);
    CHECK_EQ(row.text, std::wstring(L"Black frames · check only"));
    CHECK(MotionNoticeFor(checking, 0) == MotionNotice::Checking);
    CHECK(MotionNoticeFor(checking, checking) == MotionNotice::None);
}

TEST(MotionSaysHowFarTheCheckIs) {
    // 1.98: from the check to the strobing and out of it.
    MotionProof p;
    p.needed = 120;
    p.checkOnly = true;
    CHECK(MotionStageOf(p) == MotionStage::NotAllowed);
    p.checkOnly = false;
    CHECK(MotionStageOf(p) == MotionStage::Checking);
    p.clean = 45;
    CHECK(MotionStageText(MotionStageOf(p), p) == L"Checking your display: flashing starts after 2 minutes without a missed refresh (45 of 120 s).");
    const auto running = static_cast<int32_t>(MotionState::Running);
    CHECK_EQ(MotionOsdRowFor(MotionMode::BlackFrames, 72000, true, running, MotionStageOf(p)).text, std::wstring(L"Black frames · checking"));
    // The notice before it starts, only near the end of the check.
    CHECK(!MotionStartsSoon(MotionStageOf(p), p));
    p.clean = 112;
    CHECK(MotionStartsSoon(MotionStageOf(p), p));
    p.state = StrobeProof::Proven; p.clean = 120; p.standby = true;
    CHECK(MotionStageOf(p) == MotionStage::Starting);
    CHECK(!MotionStartsSoon(MotionStageOf(p), p));
    p.standby = false;
    CHECK(MotionStageOf(p) == MotionStage::NoStandby);
    p.strobing = true;
    CHECK(MotionStageOf(p) == MotionStage::Strobing);
    CHECK_EQ(MotionOsdRowFor(MotionMode::BlackFrames, 72000, true, running, MotionStageOf(p)).text, std::wstring(L"Black frames · 72 fps"));
    p.strobing = false; p.state = StrobeProof::Checking; p.failures = 1; p.last = StrobeFault::Repeat; p.clean = 0; p.needed = 300;
    const auto again = MotionStageText(MotionStageOf(p), p);   // The next check takes longer.
    CHECK(again.find(L"Your display missed a refresh") != std::wstring::npos);
    CHECK(again.find(L"after 5 minutes") != std::wstring::npos);
    p.last = StrobeFault::NoTiming;
    CHECK(MotionStageOf(p) == MotionStage::Checking);   // Every check starts without numbers: "Off" only once it has ended (2.17).
    p.state = StrobeProof::GaveUp;
    CHECK(MotionStageOf(p) == MotionStage::NoTiming);
    p.last = StrobeFault::Repeat;
    CHECK(MotionStageOf(p) == MotionStage::GaveUp);
    CHECK(MotionStageText(MotionStageOf(p), p) == MotionEndedText(kMotionErrorUnsteady));   // The check itself couldn't pass (2.17).
    p.failures = 3;
    CHECK(MotionStageText(MotionStageOf(p), p).find(L"until the game restarts") != std::wstring::npos);
    // Each reason names what to use instead, and only the last one can't be tried again.
    for (int32_t error : {kMotionErrorUnsteady, kMotionErrorNoTiming, kMotionErrorNoStandby, kMotionErrorMisses}) {
        CHECK(MotionEndedText(error).find(L"Steady motion") != std::wstring::npos);
        CHECK((MotionEndedStatus(error).find(L"check again") != std::wstring::npos) == (error != kMotionErrorMisses));
    }
    CHECK(MotionEndedStatus(kMotionErrorSlow).empty());
    // With G-SYNC still on until the game restarts, the notice says so: no check passes before that.
    CHECK(MotionEndedNotice(kMotionErrorUnsteady, true).find(L"restart the game once") != std::wstring::npos);
    CHECK(MotionEndedNotice(kMotionErrorUnsteady, false) == MotionEndedText(kMotionErrorUnsteady));
    CHECK(MotionEndedNotice(kMotionErrorNoTiming, true) == MotionEndedText(kMotionErrorNoTiming));
    CHECK(MotionEndedNotice(kMotionErrorSlow, true).empty());
    CHECK(MotionCheckEnded(kMotionErrorNoStandby) && !MotionCheckEnded(kMotionErrorSlow) && !MotionCheckEnded(0));
    CHECK(MotionWaitLength(15) == L"15 seconds");
    CHECK(MotionWaitLength(120) == L"2 minutes");
    // Steady motion has nothing to check.
    CHECK_EQ(MotionOsdRowFor(MotionMode::Steady, 72000, true, running, MotionStageOf(p)).text, std::wstring(L"Steady motion · on"));
}

TEST(MotionPresenterShowsWhileItStrobesOrChecks) {
    // Its presents are dropped from the game's frame times in both states.
    CHECK(MotionPresenterShows(MotionState::Running));
    CHECK(MotionPresenterShows(MotionState::Checking));
    for (MotionState s : {MotionState::Off, MotionState::Paused, MotionState::Unsupported, MotionState::Failed}) CHECK(!MotionPresenterShows(s));
}

TEST(MotionLockVerdictNamesWhatTheFirstRealPcDid) {
    // 600,967 pictures in 95 s on a 120 Hz display: the display held next to none of them.
    CHECK_EQ(MotionLockVerdict(false, 600967, 589500, 0, 0), std::wstring(L"NOT locked: the display did not hold 589500 of 600967 pictures"));
    // The presenter waited itself, but the display still counted several presents per refresh.
    CHECK_EQ(MotionLockVerdict(false, 12000, 0, 12000, 6000), std::wstring(L"NOT locked: the display counted 12000 presents on 6000 refreshes"));
    CHECK_EQ(MotionLockVerdict(true, 12000, 2, 11990, 11990), std::wstring(L"proven: one picture per refresh"));
    CHECK_EQ(MotionLockVerdict(false, 100, 0, 99, 99), std::wstring(L"not proven yet"));
    CHECK_EQ(MotionLockVerdict(false, 0, 0, 0, 0), std::wstring(L"nothing measured yet"));
    // A stray catch-up picture after a missed refresh is not "NOT locked".
    CHECK_EQ(MotionLockVerdict(true, 12000, 3, 0, 0), std::wstring(L"proven: one picture per refresh"));
}

TEST(MotionReportHasTheLockCheckLines) {
    MotionReport r;
    r.setting = true; r.game = true; r.choice = L"Black frames, 60 fps · display at 120 Hz"; r.loaded = true;
    r.dllVersion = kMotionLockDll;
    r.state = static_cast<int32_t>(MotionState::Checking);
    r.api = L"DirectX 11"; r.refreshHz = 120; r.ratio = 2;
    r.checkOnly = true; r.ownPace = true; r.pictures = 6000; r.fast = 5990; r.ownWaits = 5990; r.vblankWaits = 5990;
    r.statPresents = 6000; r.statRefreshes = 6000; r.turnMicros = 400; r.presentStatusCount = 3; r.presentStatus = 0x087A0001;
    const auto text = MotionReportText(r);
    CHECK(text.find(L"state: check only") != std::wstring::npos);
    CHECK(text.find(L"Lock check: NOT locked: the display did not hold 5990 of 6000 pictures. Strobing in this game: off (check only") != std::wstring::npos);
    CHECK(text.find(L"the display's own count: 6000 presents on 6000 refreshes") != std::wstring::npos);
    CHECK(text.find(L"waited for the refresh itself 5990 times (5990 by the display's vblank signal) and now does so for every picture") != std::wstring::npos);
    CHECK(text.find(L"A picture's turn takes 0.4 ms of the 8.3 ms refresh") != std::wstring::npos);
    CHECK(text.find(L"present results other than success: 3 (last 0x087A0001)") != std::wstring::npos);
    // An older limiter in the game has no such lines.
    r.dllVersion = kMotionReasonsDll;
    CHECK(MotionReportText(r).find(L"Lock check") == std::wstring::npos);
}

TEST(MotionReportHasTheLandingLines) {
    // 1.68: the numbers of the 1.66 check run on the first real PC, picture by picture.
    MotionReport r;
    r.setting = true; r.game = true; r.choice = L"Black frames, 60 fps · display at 120 Hz"; r.loaded = true;
    r.dllVersion = kMotionLandingDll;
    r.state = static_cast<int32_t>(MotionState::Checking);
    r.refreshHz = 120; r.ratio = 2; r.checkOnly = true; r.pictures = 17510;
    r.landPictures = 17509; r.landOnTime = 17497; r.landShared = 9; r.landRepeats = 6; r.landSlips = 12; r.landLongest = 2400;
    r.periodSamples = 17000; r.periodOff = 0; r.periodMinNanos = 8310000; r.periodMaxNanos = 8360000;
    r.screenSamples = 17000; r.screenMinMicros = 400; r.screenMaxMicros = 8100; r.screenAvgMicros = 7900;
    r.driver = L"NVIDIA settings for this game (read when it started): Vertical sync Off (this game's profile).";
    const auto text = MotionReportText(r);
    CHECK(text.find(L"Landing, by the display's own count: 17497 of 17509 pictures on the refresh right after the one before; 9 shared a refresh with another; "
                    L"6 refreshes showed the picture before again; 12 slips in about 146 s (each would be a blink when strobing); longest clean stretch 2400 pictures (20 s)") != std::wstring::npos);
    CHECK(text.find(L"Refresh period by the display's vblank times: 8.31 to 8.36 ms over 17000 refreshes, 0 more than 2% off (steady: fixed refresh)") != std::wstring::npos);
    CHECK(text.find(L"present call to screen: 0.40 to 8.10 ms, average 7.90 ms (17000 pictures)") != std::wstring::npos);
    CHECK(text.find(L"  NVIDIA settings for this game") != std::wstring::npos);
    r.periodOff = 900;
    CHECK(MotionReportText(r).find(L"900 more than 2% off (varies: G-SYNC or VRR sets the refresh)") != std::wstring::npos);
    // Nothing timed by the display: said so, not zeros.
    r.periodSamples = 0; r.screenSamples = 0;
    CHECK(MotionReportText(r).find(L"vblank times: not reported; present call to screen: not reported") != std::wstring::npos);
    // A 1.64 limiter in the game has no landing lines.
    r.dllVersion = kMotionLockDll;
    CHECK(MotionReportText(r).find(L"Landing") == std::wstring::npos);
}

TEST(DriverSyncTextNamesTheControlPanelSettings) {
    CHECK(DriverSyncText(DriverSync{}).empty());   // No NVIDIA card: no line.
    DriverSync d;
    d.vsync = kNvVsyncOff; d.vsyncFrom = static_cast<int32_t>(DriverSettingFrom::GameProfile);
    d.gsyncApp = 0; d.gsyncAppFrom = static_cast<int32_t>(DriverSettingFrom::DriverDefault);
    d.gsyncGlobal = 2; d.gsyncGlobalFrom = static_cast<int32_t>(DriverSettingFrom::Global);
    const auto text = DriverSyncText(d);
    CHECK(text.find(L"Vertical sync Off (this game's profile); Monitor Technology G-SYNC allowed (driver default); G-SYNC on for full screen and windowed (global settings).") != std::wstring::npos);
    CHECK(text.find(L"lets every present through at once") != std::wstring::npos);
    CHECK(text.find(L"G-SYNC can run in this game's window") != std::wstring::npos);
    d.vsync = kNvVsyncFast; d.vsyncFrom = static_cast<int32_t>(DriverSettingFrom::Global);
    CHECK(DriverSyncText(d).find(L"Vertical sync Fast (global settings)") != std::wstring::npos);
    CHECK(DriverSyncText(d).find(L"shows the newest picture at each refresh") != std::wstring::npos);
    // The default and Fixed Refresh: nothing to explain.
    d.vsync = kNvVsyncApp; d.vsyncFrom = static_cast<int32_t>(DriverSettingFrom::DriverDefault);
    d.gsyncApp = 4; d.gsyncAppFrom = static_cast<int32_t>(DriverSettingFrom::GameProfile);
    const auto plain = DriverSyncText(d);
    CHECK(plain.find(L"Vertical sync Use the 3D application setting (driver default); Monitor Technology Fixed Refresh (this game's profile)") != std::wstring::npos);
    CHECK(plain.find(L"at once") == std::wstring::npos);
    CHECK(plain.find(L"can run in this game's window") == std::wstring::npos);
    d.vsync = kNvVsyncOn; d.vsyncFrom = static_cast<int32_t>(DriverSettingFrom::NvidiaProfile);
    CHECK(DriverSyncText(d).find(L"Vertical sync On (NVIDIA's own value in this game's profile)") != std::wstring::npos);
}

TEST(MotionReportJudgesRefreshesAndCountsWouldBeBlinks) {
    // 1.72: the period line tells noise from real changes; the blink line adds them up.
    MotionReport r;
    r.setting = true; r.game = true; r.choice = L"Black frames, 60 fps · display at 120 Hz"; r.loaded = true;
    r.dllVersion = kMotionPeriodDll;
    r.state = static_cast<int32_t>(MotionState::Checking);
    r.refreshHz = 120; r.ratio = 2; r.checkOnly = true; r.pictures = 51909;
    r.landPictures = 51840; r.landOnTime = 51838; r.landShared = 1; r.landRepeats = 2; r.landSlips = 3; r.landLongest = 28190;
    r.periodSamples = 51870; r.periodOff = 4560; r.periodNoise = 2278; r.periodLong = 4; r.periodShort = 0;
    r.periodMinNanos = 7620000; r.periodMaxNanos = 19900000;
    const auto text = MotionReportText(r);
    CHECK(text.find(L"4560 more than 2% off: 2278 pairs were noise in the time stamps, 4 refreshes really took longer, 0 shorter (steady: fixed refresh)") != std::wstring::npos);
    CHECK(text.find(L"If strobing had run: about 7 blinks in 432 s while Flatline's window was up (one every 61.7 s); slips 3, refreshes really longer or shorter 4") != std::wstring::npos);
    r.periodLong = 900;
    CHECK(MotionReportText(r).find(L"900 refreshes really took longer, 0 shorter (varies: G-SYNC or VRR sets the refresh)") != std::wstring::npos);
    r.landSlips = 0; r.periodLong = 0;
    CHECK(MotionBlinkText(r) == L"If strobing had run: no blinks in 432 s while Flatline's window was up; slips 0, refreshes really longer or shorter 0");
    r.landPictures = 0;
    CHECK(MotionBlinkText(r) == L"If strobing had run: nothing measured yet");
    // A 1.68 limiter: the old period verdict, no blink line.
    r.dllVersion = kMotionLandingDll; r.landPictures = 100; r.periodOff = 10; r.periodSamples = 100;
    const auto old = MotionReportText(r);
    CHECK(old.find(L"10 more than 2% off (varies: G-SYNC or VRR sets the refresh)") != std::wstring::npos);
    CHECK(old.find(L"If strobing had run") == std::wstring::npos);
}

TEST(MotionReportTellsLeftOutRefreshesAndHowWindowsShowsThePictures) {
    // 1.75: whole-refresh gaps are refreshes left out at a fixed rate; the present modes say whether G-SYNC could act.
    MotionReport r;
    r.setting = true; r.game = true; r.choice = L"Black frames, 60 fps · display at 120 Hz"; r.loaded = true;
    r.dllVersion = kMotionWholeDll;
    r.state = static_cast<int32_t>(MotionState::Checking);
    r.refreshHz = 120; r.ratio = 2; r.checkOnly = true; r.pictures = 63146; r.landPictures = 63113;
    r.periodSamples = 62943; r.periodOff = 625; r.periodNoise = 5; r.periodLong = 548; r.periodShort = 68; r.periodWhole = 540;
    r.ownModel = L"Hardware Composed: Independent Flip"; r.gameModel = L"Composed: Flip";
    const auto text = MotionReportText(r);
    CHECK(text.find(L"548 refreshes really took longer (540 of them 2 or more whole refreshes), 68 shorter (fixed, but refreshes were left out: Windows or the display skipped them)") != std::wstring::npos);
    CHECK(text.find(L"How Windows shows the pictures: Flatline's window Hardware Composed: Independent Flip; the game's own Composed: Flip") != std::wstring::npos);
    r.periodWhole = 10;   // 606 in between: G-SYNC or VRR.
    CHECK(MotionReportText(r).find(L"(10 of them 2 or more whole refreshes), 68 shorter (varies: G-SYNC or VRR sets the refresh)") != std::wstring::npos);
    r.periodLong = 20; r.periodShort = 0; r.periodWhole = 20;   // Too few to matter.
    CHECK(MotionReportText(r).find(L"(steady: fixed refresh)") != std::wstring::npos);
    r.ownModel.clear(); r.gameModel.clear();
    CHECK(MotionReportText(r).find(L"How Windows shows") == std::wstring::npos);
    r.ownModel = L"Composed: Flip";
    CHECK(MotionReportText(r).find(L"Flatline's window Composed: Flip; the game's own not seen") != std::wstring::npos);
}

TEST(MotionClarityKeepsGsyncOffByFixedRefreshInTheGamesProfile) {
    // 1.80: EeK's 1.76, 1.77 and 1.78 reports: whatever Flatline's window does, Windows hands
    // Flatline's window or the game to the display by independent flip and G-SYNC sets the refresh.
    // Fixed refresh in the game's driver profile, read when the game starts.
    CHECK(MotionNeedsGameRestart(0, true));     // Started with G-SYNC allowed, fixed refresh set since.
    CHECK(!MotionNeedsGameRestart(4, true));    // Started with Fixed Refresh.
    CHECK(!MotionNeedsGameRestart(-1, true));   // Not read (not NVIDIA): nothing to say.
    CHECK(!MotionNeedsGameRestart(0, false));   // Fixed refresh not set (motion clarity off).
    // 1.83 (EeK's 1.81 report): motion clarity on since before 1.80, never turned on again: set when the game starts.
    CHECK(MotionFixedActionFor(true, false, false, false, false) == MotionFixedAction::Set);
    CHECK(MotionFixedActionFor(true, true, false, false, false) == MotionFixedAction::Set);    // Turned on now.
    CHECK(MotionFixedActionFor(true, false, false, false, true) == MotionFixedAction::None);   // Unchecked in Apps that flicker: stays off...
    CHECK(MotionFixedActionFor(true, true, false, false, true) == MotionFixedAction::Set);     // ...until turned on again.
    CHECK(MotionFixedActionFor(true, false, true, false, false) == MotionFixedAction::None);   // Already set (also by the user).
    CHECK(MotionFixedActionFor(false, false, true, true, false) == MotionFixedAction::Clear);  // Off: Flatline's own setting goes.
    CHECK(MotionFixedActionFor(false, false, true, false, false) == MotionFixedAction::None);  // Off: the user's own stays.
    // 2.05: back to Stable, every game it set goes, whether it runs or not. chrome.exe was checked by the user.
    CHECK(MotionFixedToUndo(L"screamer.exe, Game.exe, gone.exe", {L"chrome.exe", L"game.exe", L"screamer.exe"}) ==
          (std::vector<std::wstring>{L"screamer.exe", L"game.exe"}));
    CHECK(MotionFixedToUndo(L"", {L"chrome.exe"}).empty());
    CHECK(MotionFixedRefreshText(false, false, false, false, -1) == L"Fixed refresh: not set (needs an NVIDIA graphics card and driver)");
    CHECK(MotionFixedRefreshText(true, false, false, false, 0).find(L"not set in this game's NVIDIA profile, so G-SYNC can set the refresh") != std::wstring::npos);
    CHECK(MotionFixedRefreshText(true, true, true, false, 0) ==
          L"Fixed refresh: set in this game's NVIDIA profile for motion clarity; the game started before that, so G-SYNC runs until it is restarted");
    CHECK(MotionFixedRefreshText(true, true, false, false, 4) == L"Fixed refresh: set in this game's NVIDIA profile (from Apps that flicker); on since the game started");
    MotionReport r;
    r.setting = true; r.game = true; r.loaded = true; r.dllVersion = kMotionLatchDll;
    r.state = static_cast<int32_t>(MotionState::Checking); r.refreshHz = 120; r.checkOnly = true;
    r.fixedRefresh = MotionFixedRefreshText(true, true, true, false, 4);
    CHECK(MotionReportText(r).find(L"  Fixed refresh: set in this game's NVIDIA profile for motion clarity; on since the game started\n") != std::wstring::npos);
    CHECK(PresentModeVrrText(L"Hardware Composed: Independent Flip", L"Composed: Flip") == L". G-SYNC can set the refresh of Flatline's window");
    CHECK(PresentModeVrrText(L"Hardware: Independent Flip", L"") == L". G-SYNC can set the refresh of Flatline's window");
    CHECK(PresentModeVrrText(L"Composed: Flip", L"Hardware Composed: Independent Flip") ==
          L". G-SYNC can set the refresh through the game's own picture below Flatline's window");
    CHECK(PresentModeVrrText(L"Composed: Copy with GPU", L"Composed: Flip") ==
          L". Windows composes Flatline's window and the game is hidden, so G-SYNC for full screen only can't set the refresh");
    CHECK(PresentModeVrrText(L"", L"").empty());
}

TEST(GsyncStaysOnWhereMotionClarityCantRun) {
    // 2.23 (issue 95): picking a mode took G-SYNC away in Vulkan games too, where motion clarity can't run.
    for (const auto error : {kMotionErrorApi, kMotionErrorQueue, kMotionErrorFormat, kMotionErrorSharing}) CHECK(MotionCantRunInGame(MotionState::Unsupported, error));
    // The player can change these, or the next run may go better: G-SYNC stays off for it.
    for (const auto error : {kMotionErrorFullscreen, kMotionErrorLateLoad, kMotionErrorNoVsync, kMotionErrorSlow, kMotionErrorUnsteady, kMotionErrorNoTiming, kMotionErrorMisses})
        CHECK(!MotionCantRunInGame(MotionState::Unsupported, error));
    // The last reason stays in the block while it runs.
    CHECK(!MotionCantRunInGame(MotionState::Running, kMotionErrorApi));
    CHECK(!MotionCantRunInGame(MotionState::Off, kMotionErrorApi));
    CHECK(MotionDriverText(true, true, false, false, true, 0) == L"Flatline leaves G-SYNC on in this game.");
    CHECK(MotionDriverText(true, true, false, false, true, 4) == L"Flatline leaves G-SYNC on in this game. Restart the game to get G-SYNC back.");
    CHECK(MotionDriverText(true, true, true, false, true, 4).find(L"Apps that flicker") != std::wstring::npos);   // The user's own choice stays.
    CHECK(MotionFixedRefreshText(true, false, false, true, 4) ==
          L"Fixed refresh: not set in this game's NVIDIA profile. Motion clarity can't run in this game, so G-SYNC stays on");
}

TEST(VulkanGamesGetOnlyTheExtensionsTheyMiss) {
    const std::vector<std::string_view> card{"VK_KHR_swapchain", "VK_KHR_external_memory", "VK_KHR_external_memory_win32", "VK_KHR_external_semaphore",
                                             "VK_KHR_external_semaphore_win32", "VK_KHR_timeline_semaphore", "VK_KHR_dedicated_allocation", "VK_KHR_get_memory_requirements2"};
    const auto has = [](const VulkanSharingPlan& p, std::string_view name) { return std::count(p.add.begin(), p.add.end(), name); };
    auto plan = PlanVulkanSharing({"VK_KHR_swapchain"}, card);
    CHECK(plan.images && plan.fence && plan.add.size() == card.size() - 1);
    for (size_t i = 1; i < card.size(); ++i) CHECK(has(plan, card[i]) == 1);
    // What the game has already isn't asked for twice: the driver may refuse the device.
    plan = PlanVulkanSharing({"VK_KHR_swapchain", "VK_KHR_external_memory_win32", "VK_KHR_timeline_semaphore"}, card);
    CHECK(plan.images && plan.fence && !has(plan, "VK_KHR_external_memory_win32") && !has(plan, "VK_KHR_timeline_semaphore"));
    // A card that no longer names what Vulkan 1.1 took in.
    plan = PlanVulkanSharing({"VK_KHR_swapchain"}, {"VK_KHR_external_memory_win32", "VK_KHR_external_semaphore_win32", "VK_KHR_timeline_semaphore"});
    CHECK(plan.images && plan.fence && plan.add.size() == 3);
    // Without the fence the images alone, and nothing of the fence's half.
    plan = PlanVulkanSharing({"VK_KHR_swapchain"}, {"VK_KHR_external_memory_win32", "VK_KHR_external_semaphore_win32"});
    CHECK(plan.images && !plan.fence && plan.add.size() == 1);
    // A card that can't, and a device that shows nothing: the game's own list stays as it is.
    CHECK(!PlanVulkanSharing({"VK_KHR_swapchain"}, {"VK_KHR_timeline_semaphore"}).images && PlanVulkanSharing({"VK_KHR_swapchain"}, {"VK_KHR_timeline_semaphore"}).add.empty());
    CHECK(PlanVulkanSharing({}, card).add.empty());
}

TEST(MotionTellsAPauseOnlyWhenItLastsAndIsntThePlayers) {
    CHECK(MotionPauseWorthTelling(static_cast<int32_t>(MotionWait::NotDrawing), 3000));
    CHECK(!MotionPauseWorthTelling(static_cast<int32_t>(MotionWait::NotDrawing), 2999));
    CHECK(MotionPauseWorthTelling(static_cast<int32_t>(MotionWait::Hidden), 5000));
    CHECK(!MotionPauseWorthTelling(static_cast<int32_t>(MotionWait::OtherApp), 60000));   // Alt+Tab: the player's own doing.
    CHECK(!MotionPauseWorthTelling(static_cast<int32_t>(MotionWait::Starting), 60000));
}

TEST(MotionTabSaysWhatFlatlineChangedInTheDriver) {
    // 1.84 (EeK): motion clarity must say exactly what it changes, and where.
    const auto set = MotionDriverText(true, true, true, true, false, 0);
    CHECK(set.find(L"G-SYNC is off in this game's NVIDIA profile (Monitor Technology: Fixed Refresh)") != std::wstring::npos);
    CHECK(set.find(L"It comes back when you pick Off.") != std::wstring::npos);
    CHECK(set.find(L"Restart the game once") != std::wstring::npos);
    CHECK(MotionDriverText(true, true, true, true, false, 4).find(L"Restart") == std::wstring::npos);
    CHECK(MotionDriverText(true, true, true, false, false, 4).find(L"from G-SYNC > Apps that flicker") != std::wstring::npos);
    CHECK(MotionDriverText(true, true, false, false, false, 0).find(L"G-SYNC is still on for this game") != std::wstring::npos);
    CHECK(MotionDriverText(true, false, false, false, false, 0).find(L"Turns G-SYNC off in this game's NVIDIA profile, and back on when you pick Off.") != std::wstring::npos);
    CHECK(MotionDriverText(false, true, false, false, false, -1).empty());   // No NVIDIA: nothing to say.
    CHECK(MotionGamesText({}) == L"none");
    CHECK(MotionGamesText({{L"screamer.exe", L"CRT beam"}, {L"game.exe", L"Black frames"}}) == L"game.exe (Black frames), screamer.exe (CRT beam)");
}

TEST(MotionReportTellsWhereTheProofStands) {
    // 1.89: core::StrobeGuard's answer, for the report.
    MotionReport r;
    r.setting = true; r.game = true; r.loaded = true; r.dllVersion = kMotionProofDll;
    r.state = static_cast<int32_t>(MotionState::Checking); r.refreshHz = 120; r.checkOnly = true;
    r.proofClean = 45; r.proofNeeded = 120;
    CHECK(MotionReportText(r).find(L"  Proof that strobing would be safe here: 45 of 120 s without a miss; reached 0 times, then lost 0; no steady picture in waiting\n") != std::wstring::npos);
    r.standby = true;
    r.proofState = static_cast<int32_t>(StrobeProof::Proven); r.proofs = 1; r.proofClean = 400;
    CHECK(MotionProofText(r) == L"Proof that strobing would be safe here: stands, 400 s without a miss; reached 1 time, then lost 0; a steady picture waits behind each one");
    r.proofState = static_cast<int32_t>(StrobeProof::GaveUp); r.proofs = 3; r.proofFailures = 3;
    r.proofLast = static_cast<int32_t>(StrobeFault::Period);
    CHECK(MotionProofText(r) == L"Proof that strobing would be safe here: given up until the game restarts; reached 3 times, then lost 3; last miss: a longer or shorter refresh; a steady picture waits behind each one");
    r.dllVersion = kMotionOsdDll;   // An older DLL: no line.
    CHECK(MotionReportText(r).find(L"Proof that") == std::wstring::npos);
}

TEST(MotionReportTellsTheLatencyMotionClarityAdds) {
    // 1.77: game frame to screen, and how long before the vblank pictures go out.
    MotionReport r;
    r.setting = true; r.game = true; r.loaded = true; r.dllVersion = kMotionLatchDll;
    r.state = static_cast<int32_t>(MotionState::Checking); r.refreshHz = 120; r.checkOnly = true;
    r.ageSamples = 3000; r.ageMinMicros = 8900; r.ageMaxMicros = 18400; r.ageAvgMicros = 10250;
    r.leadMicros = 1300; r.leadLates = 2;
    CHECK(MotionReportText(r).find(L"Latency: game frame to screen 8.90 to 18.40 ms, average 10.25 ms (3000 frames); "
                                   L"Flatline hands each picture over 1.30 ms before the refresh (made earlier 2 times after a late picture)") != std::wstring::npos);
    r.leadLates = 1;
    CHECK(MotionLatencyText(r).find(L"(made earlier 1 time after a late picture)") != std::wstring::npos);
    r.leadMicros = 0; r.ageSamples = 0;
    CHECK(MotionLatencyText(r) == L"Latency: game frame to screen not reported; Flatline hands each picture over right after the refresh");
    r.dllVersion = kMotionWholeDll;   // An older DLL: no line.
    CHECK(MotionReportText(r).find(L"Latency:") == std::wstring::npos);
}
