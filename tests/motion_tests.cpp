#include "check.h"

#include "core/limiter_store.h"
#include "core/motion.h"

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

TEST(MotionRatesAt144Hz) {
    const auto bfi = MotionRates(MotionMode::BlackFrames, 144.0);
    CHECK_EQ(bfi.size(), size_t{1});   // 72 fps; 48 fps flickers too hard.
    CHECK_EQ(bfi[0].contentMilliHz, 72000);
    CHECK(Near(bfi[0].ratio, 2.0));
    const auto crt = MotionRates(MotionMode::CrtBeam, 144.0);
    CHECK_EQ(crt.size(), size_t{1});   // 72 fps. 1.58: no 60 fps at 2.4 refreshes (its light swings at 36 Hz).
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
    // 1.58: 60 fps saved for the 2.4-refresh rate (no longer offered) runs at 120 Hz, or at 72 fps without that mode.
    CHECK_EQ(PickMotionRate(MotionMode::CrtBeam, 144.0, 60, 0, true).displayHz, 120);
    CHECK_EQ(PickMotionRate(MotionMode::CrtBeam, 144.0, 60, 0, true).contentMilliHz, 60000);
    CHECK_EQ(PickMotionRate(MotionMode::CrtBeam, 144.0, 60, 0, false).contentMilliHz, 72000);
    CHECK(!PickMotionRate(MotionMode::CrtBeam, 144.0, 60, 0, false).fractional);
    // Without a 120 Hz mode a saved 120 Hz choice falls back to the first offered.
    CHECK_EQ(PickMotionRate(MotionMode::BlackFrames, 144.0, 0, 120, false).contentMilliHz, 72000);
    CHECK(MotionAutoFits60(58.0));
    CHECK(MotionAutoFits60(60.0));
    CHECK(!MotionAutoFits60(70.0));
    CHECK(!MotionAutoFits60(45.0));
}

namespace {
// Feeds `frames` frames `interval` apart, with an optional slow frame every `every`.
MotionPauseGuard::Change Feed(MotionPauseGuard& g, double& now, int frames, double interval, double lateLimit, double keepLimit, bool sustained,
                              int every = 0, double slow = 0) {
    MotionPauseGuard::Change last = MotionPauseGuard::Change::None;
    for (int i = 0; i < frames; ++i) {
        const double step = every && i % every == every - 1 ? slow : interval;
        now += step;
        const auto c = g.Update(now, step, lateLimit, keepLimit, sustained);
        if (c != MotionPauseGuard::Change::None) last = c;
    }
    return last;
}
} // namespace

TEST(MotionPauseGuardFixedRate) {
    MotionPauseGuard g;
    g.Reset(1000.0);   // Milliseconds.
    double now = 0;
    const double period = 1000.0 / 60.0;
    // 58-60 fps on a 60 fps plan: never a frame half a period late.
    CHECK(Feed(g, now, 600, 1000.0 / 58.0, period * 1.5, period * 1.1, false) == MotionPauseGuard::Change::None);
    // A loading stall (one 400 ms frame) doesn't count.
    CHECK(Feed(g, now, 3, 400.0, period * 1.5, period * 1.1, false) == MotionPauseGuard::Change::None);
    CHECK_EQ(g.late, uint64_t{0});
    // Three late frames within 2 s pause.
    CHECK(Feed(g, now, 30, period, period * 1.5, period * 1.1, false, 10, 30.0) == MotionPauseGuard::Change::Paused);
    CHECK(g.paused);
    // Resumes after 3 s at full rate.
    CHECK(Feed(g, now, 170, period, period * 1.5, period * 1.1, false) == MotionPauseGuard::Change::None);
    CHECK(Feed(g, now, 20, period, period * 1.5, period * 1.1, false) == MotionPauseGuard::Change::Resumed);
    // Falling behind again soon: the next resume waits 10 s.
    CHECK(Feed(g, now, 30, period, period * 1.5, period * 1.1, false, 10, 30.0) == MotionPauseGuard::Change::Paused);
    CHECK(Near(g.ResumeAfter(), 10000.0));
    CHECK(Feed(g, now, 300, period, period * 1.5, period * 1.1, false) == MotionPauseGuard::Change::None);
    CHECK(g.paused);
    CHECK(Feed(g, now, 320, period, period * 1.5, period * 1.1, false) == MotionPauseGuard::Change::Resumed);
    // A minute without pausing: back to 3 s.
    Feed(g, now, 3700, period, period * 1.5, period * 1.1, false);
    CHECK(Feed(g, now, 30, period, period * 1.5, period * 1.1, false, 10, 30.0) == MotionPauseGuard::Change::Paused);
    CHECK(Near(g.ResumeAfter(), 3000.0));
}

TEST(MotionPauseGuardPulsarIgnoresSingleSlowFrames) {
    MotionPauseGuard g;
    g.Reset(1000.0);
    double now = 0;
    const double lateLimit = 20.0, keepLimit = 1000.0 / 55.0;
    // A 60 fps game with a 30 ms hitch every 10 frames (menus, loading areas): runs on.
    CHECK(Feed(g, now, 600, 1000.0 / 60.0, lateLimit, keepLimit, true, 10, 30.0) == MotionPauseGuard::Change::None);
    CHECK(!g.paused);
    CHECK(g.late > 0);
    // Below 50 fps for a while: pauses.
    CHECK(Feed(g, now, 60, 25.0, lateLimit, keepLimit, true) == MotionPauseGuard::Change::Paused);
}

TEST(PulsarBoostKeepsBrightnessSteady) {
    CHECK(Near(PulsarBoost(1000.0 / 72.0, 144.0, 2.0), 1.0));
    CHECK(Near(PulsarBoost(1000.0 / 48.0, 144.0, 2.0), 1.5));
    CHECK(Near(PulsarBoost(1000.0 / 30.0, 144.0, 2.0), 2.0));
    CHECK(Near(PulsarBoost(5.0, 144.0, 2.0), 1.0));
}

// SDR Pulsar: at 50 fps on 144 Hz the hold refresh carries enough light that the
// average stays at half; at 70 fps it is black.
TEST(PulsarHoldKeepsAverage) {
    const double period = 1000.0 / 144.0;
    CHECK(Near(PulsarHold(1000.0 / 72.0, 144.0, 0.5), 0.0));
    for (double fps : {40.0, 50.0, 60.0}) {
        const double t = 1000.0 / fps;
        const double hold = PulsarHold(t, 144.0, 0.5);
        CHECK(hold > 0.0 && hold < 0.5);
        CHECK(Near((period * 1.0 + (t - period) * hold) / t, 0.5, 1e-9));
    }
}

// Pulsar-style's frame clock (1.27): steady at two refreshes while V-SYNC sets
// the pace, up at once when the game falls behind, down slowly with room to spare.
TEST(PulsarCadenceHoldsFullRate) {
    const double two = 1000.0 / 72.0;   // ms
    PulsarCadence c;
    c.Reset(two, 1000.0);
    CHECK(Near(c.period, two * 0.997));
    CHECK(Near(c.maxPeriod, 20.0));
    // V-SYNC holds each frame in the present: frames come at two refreshes, a little "late" by the clock.
    for (int i = 0; i < 500; ++i) CHECK(!c.Update(two, 0.05, 0.0, 0.0, 3.0));
    CHECK(Near(c.period, two * 0.997));
}

TEST(PulsarCadenceSlowsForSlowGame) {
    const double two = 1000.0 / 72.0;
    PulsarCadence c;
    c.Reset(two, 1000.0);
    // The game needs 16 ms a frame: the period rises above it within a few frames, then stays.
    double interval = 16.0;
    int raises = 0;
    for (int i = 0; i < 40; ++i) {
        const double late = interval - c.period;
        if (c.Update(interval, late, 0.0, 0.0, 15.5)) ++raises;
        interval = std::max(16.0, c.period);
    }
    CHECK(raises >= 1 && raises <= 4);
    CHECK(c.period >= 16.0 && c.period < 16.0 * 1.2);
    // One very late frame raises it at most 15 %.
    const double before = c.period;
    c.Update(60.0, 60.0 - c.period, 0.0, 0.0, 15.5);
    CHECK(c.period <= before * 1.15 + 1e-9);
    // Never past 50 fps.
    for (int i = 0; i < 100; ++i) c.Update(40.0, 40.0 - c.period, 0.0, 0.0, 39.0);
    CHECK(Near(c.period, 20.0));
}

TEST(PulsarCadenceIgnoresItsOwnLateRelease) {
    const double two = 1000.0 / 72.0;
    PulsarCadence c;
    c.Reset(two, 1000.0);
    c.period = 16.0;
    // 1 ms late, but Flatline held the game back 5 ms before letting it go.
    CHECK(!c.Update(17.0, 1.0, 6.0, 5.0, 8.0));
    CHECK(Near(c.period, 16.0));
    CHECK(c.workPeak >= 8.0);
    CHECK(c.Lead() > 8.0 && c.Lead() <= 16.0);
}

TEST(PulsarCadenceSpeedsUpSlowlyWithRoom) {
    const double two = 1000.0 / 72.0;
    PulsarCadence c;
    c.Reset(two, 1000.0);
    c.period = 18.0;
    // The game now needs 6 ms: nothing changes for 2 seconds, then the period comes down gently.
    double elapsed = 0;
    double last = c.period;
    while (elapsed < 1900.0) { c.Update(c.period, -1.0, c.period - 6.0, 2.0, 6.0); elapsed += c.period; }
    CHECK(Near(c.period, 18.0));
    for (int i = 0; i < 2000; ++i) {
        c.Update(c.period, -1.0, c.period - 6.0, 2.0, 6.0);
        CHECK(c.period >= last * 0.998 - 1e-9);
        last = c.period;
    }
    CHECK(Near(c.period, two * 0.997));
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
    CHECK(Near(AblTargetScale(bins, 1000, 250, 2.0), 1.0));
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
    const double s = AblTargetScale(bins, 1000, 250, 2.0);
    CHECK(Near(s, 0.25 / 0.3, 1e-3));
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

TEST(MotionQueueDepthKeepsOneFrame) {
    const double second = 1e7;   // QPC ticks.
    const double refresh = second / 144.0;
    MotionQueueDepth q;
    double now = second;
    // A light game (4 ms per frame): keep only this frame's two refreshes.
    for (int i = 0; i < 100; ++i) { q.Update(0.004 * second, false, now, second); now += 2 * refresh; }
    CHECK_EQ(q.Keep(2, refresh, second), 2);
    // Four queued behind the shown one: wait until two more have shown.
    const double shown = now - 0.001 * second;
    const double at = q.ReleaseAt(shown, 4, 2, refresh, now, 2 * refresh, second);
    CHECK(Near(at, shown + 2 * refresh + 0.0002 * second, 1.0));
    CHECK(Near(q.ReleaseAt(shown, 2, 2, refresh, now, 2 * refresh, second), 0));
    // Stale or odd statistics: don't wait.
    CHECK(Near(q.ReleaseAt(now - 0.5 * second, 4, 2, refresh, now, 2 * refresh, second), 0));
    CHECK(Near(q.ReleaseAt(now + 1, 4, 2, refresh, now, 2 * refresh, second), 0));
    // A heavy game (12 ms at 144 Hz, 6.9 ms refreshes) needs two refreshes plus margin: 3.
    MotionQueueDepth heavy;
    heavy.Update(0.012 * second, false, now, second);
    CHECK_EQ(heavy.Keep(2, refresh, second), 3);
}

TEST(MotionQueueDepthBacksOffAfterLateFrames) {
    const double second = 1e7;
    const double refresh = second / 144.0;
    MotionQueueDepth q;
    double now = second;
    q.Update(0.003 * second, true, now, second);
    q.Update(0.003 * second, true, now, second);
    CHECK_EQ(q.Keep(2, refresh, second), 4);
    for (int i = 0; i < 5; ++i) q.Update(0.003 * second, true, now, second);
    CHECK_EQ(q.extra, MotionQueueDepth::kMaxExtra);
    // 20 s clean narrows one step.
    now += 21 * second;
    q.Update(0.003 * second, false, now, second);
    CHECK_EQ(q.extra, MotionQueueDepth::kMaxExtra - 1);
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

// 1.58: Auto moves a game to 60 fps at 120 Hz when it keeps missing the full rate.
TEST(MotionGameBehindNeedsASteadyShareOfLateCycles) {
    CHECK(MotionGameBehind(12, 60));     // 60 fps on a 72 fps scan: 1 cycle in 6 repeats.
    CHECK(!MotionGameBehind(0, 72));     // Holds the rate.
    CHECK(!MotionGameBehind(3, 69));     // A hitch.
    CHECK(!MotionGameBehind(5, 5));      // Too few frames to tell (loading, paused).
    CHECK(MotionGameBehind(36, 36));     // Half the rate.
}

TEST(MotionHealthTextSaysOnlyWhatHappened) {
    CHECK(MotionHealthText(false, 0, 0, false).empty());
    CHECK(MotionHealthText(false, 1, 0, false) == L" \u00B7 held steady 1 time");
    CHECK(MotionHealthText(false, 2, 7, false) == L" \u00B7 held steady 2 times \u00B7 display skipped 7 refreshes");
    CHECK(MotionHealthText(true, 2, 1, true).find(L"no strobing") != std::wstring::npos);
    CHECK(MotionHealthText(true, 2, 1, true).find(L"show twice") == std::wstring::npos);   // Not while held: nothing strobes.
    CHECK(MotionHealthText(false, 0, 0, true) == L" \u00B7 the game runs below this rate, so some frames show twice");
}
