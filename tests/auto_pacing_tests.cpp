// The Pacing row's Auto choice (core/auto_pacing.h).
#include "check.h"

#include <string>

#include "core/auto_pacing.h"
#include "core/driver_pacing.h"
#include "core/moved_settings.h"

using namespace spikebuster::core;

namespace {
AutoPacingFacts Facts(uint32_t api = 12, ReflexSupport reflex = ReflexSupport::No) { return {api, reflex, false, true}; }
void Play(AutoPacing& a, int seconds, double fps, bool gpuBound, const AutoPacingFacts& facts = Facts()) {
    // The cut only runs under Low latency, so it can only report then.
    for (int i = 0; i < seconds; ++i) a.Tick(facts, {fps, 120, gpuBound && a.Pacing() == kPacingLowLatency});
}
}

TEST(AutoKeepsSmoothWhileTheGameHoldsItsCap) {
    AutoPacing a;
    a.Start(false);
    Play(a, 3600, 119.8, false);
    CHECK_EQ(a.Pacing(), kPacingSmooth);
    CHECK(!a.GpuMaxed() && a.Reason() == AutoPacingReason::GpuKeepsUp);
}

TEST(AutoGoesToLowLatencyWhenTheGpuIsMaxedOut) {
    AutoPacing a;
    a.Start(false);
    Play(a, 10, 80, true);
    Play(a, 5, 120, false);   // A short dip isn't enough.
    CHECK_EQ(a.Pacing(), kPacingSmooth);
    Play(a, 60, 80, true);
    CHECK_EQ(a.Pacing(), kPacingLowLatency);
    CHECK(a.GpuMaxed() && a.Reason() == AutoPacingReason::GpuMaxedOut);
    // It stays for this run, whatever comes, and the next start remembers.
    Play(a, 300, 120, false);
    CHECK_EQ(a.Pacing(), kPacingLowLatency);
    CHECK(a.GpuMaxed());
    AutoPacing next;
    next.Start(a.GpuMaxed());
    Play(next, 1, 120, false);
    CHECK_EQ(next.Pacing(), kPacingLowLatency);
}

TEST(AutoGoesBackToSmoothWhenSomethingElseHoldsTheGameBack) {
    AutoPacing a;
    a.Start(false);
    Play(a, 20, 80, false);
    CHECK_EQ(a.Pacing(), kPacingLowLatency);   // The trial.
    Play(a, 15, 80, false);
    CHECK_EQ(a.Pacing(), kPacingSmooth);
    CHECK(!a.GpuMaxed());
    Play(a, 250, 80, false);                   // No new trial yet.
    CHECK_EQ(a.Pacing(), kPacingSmooth);
    Play(a, 120, 80, true);                    // Later the GPU is the limit after all.
    CHECK_EQ(a.Pacing(), kPacingLowLatency);
    CHECK(a.GpuMaxed());
}

// An old slow scene must not start a trial while the game holds its cap.
TEST(AutoStartsNoTrialInAGameThatHoldsItsCapAgain) {
    AutoPacing a;
    a.Start(false);
    Play(a, 35, 80, false);                    // A trial that found nothing to cut.
    Play(a, 200, 80, false);
    for (int i = 0; i < 100; ++i) {
        Play(a, 1, 120, false);
        CHECK_EQ(a.Pacing(), kPacingSmooth);
    }
}

TEST(AutoForgetsAGameThatNowHoldsItsCapButOnlyForTheNextStart) {
    AutoPacing a;
    a.Start(true);
    Play(a, AutoPacing::kForgetSeconds, 120, false);
    CHECK(!a.GpuMaxed());
    CHECK_EQ(a.Pacing(), kPacingLowLatency);
    Play(a, 30, 80, true);   // And learns it again.
    CHECK(a.GpuMaxed());
}

TEST(AutoStaysOnSmoothWhereLowLatencyHasNothingToAdd) {
    struct { AutoPacingFacts facts; AutoPacingReason reason; } cases[]{
        {Facts(12, ReflexSupport::Yes), AutoPacingReason::GameReflex},
        {{11, ReflexSupport::No, true, true}, AutoPacingReason::FrameGeneration},
        {{11, ReflexSupport::No, false, false}, AutoPacingReason::CutOff},
    };
    for (const auto& c : cases) {
        AutoPacing a;
        a.Start(true);   // Even with an older finding.
        Play(a, 120, 80, true, c.facts);
        CHECK_EQ(a.Pacing(), kPacingSmooth);
        CHECK(a.Reason() == c.reason);
    }
}

TEST(AutoWorksInEveryApi) {
    for (uint32_t api : {9u, 10u, 11u, 12u, 20u, 30u}) {
        AutoPacing a;
        a.Start(false);
        Play(a, 60, 80, true, Facts(api));
        CHECK_EQ(a.Pacing(), kPacingLowLatency);
        CHECK(a.GpuMaxed());
    }
}

TEST(AutoWaitsUntilItKnowsTheGameAndIgnoresMissingReadings) {
    AutoPacing a;
    a.Start(true);
    CHECK_EQ(a.Pacing(), kPacingSmooth);
    Play(a, 5, 80, true, Facts(0));
    Play(a, 5, 80, true, Facts(12, ReflexSupport::Unknown));
    CHECK_EQ(a.Pacing(), kPacingSmooth);
    a.Start(false);
    Play(a, 100, 0, true);   // Not in front.
    for (int i = 0; i < 100; ++i) a.Tick(Facts(), {80, 0, false});   // No cap.
    CHECK_EQ(a.Pacing(), kPacingSmooth);
}

TEST(TheOverlayNamesWhatReallyPaces) {
    CHECK(PacingNowText(kPacingSmooth, false, true) == L"Smooth (auto)");
    CHECK(PacingNowText(kPacingLowLatency, false, false) == L"Low latency");
    CHECK(PacingNowText(kPacingNvidia, true, false) == L"NVIDIA");
    CHECK(PacingNowText(kPacingNvidia, false, false) == L"Low latency");   // The driver doesn't: Flatline paces.
}

TEST(AutoTextsFitATooltip) {
    for (int r = 0; r <= static_cast<int>(AutoPacingReason::CutOff); ++r)
        for (bool running : {false, true}) {
            const std::wstring text = AutoPacingText(static_cast<AutoPacingReason>(r), running);
            int words = 1;
            for (wchar_t c : text) words += c == L' ';
            CHECK(!text.empty() && words <= 20);
        }
}

// Games the user already set up keep the app-wide pacing they ran with; a game's own pick always wins.
TEST(TheAppWidePacingMovesToTheGamesFlatlineKnows) {
    GameRules rules;
    GameRule rule;
    rules.Set(L"none.exe", rule);
    rule.pacing = kPacingSmooth;
    rules.Set(L"smooth.exe", rule);
    int pacing = kPacingNvidia;
    CHECK(MoveAppPacing(rules, pacing));
    CHECK_EQ(pacing, kPacingSmooth);
    CHECK_EQ(rules.Get(L"none.exe").pacing, kPacingNvidia);
    CHECK_EQ(rules.Get(L"smooth.exe").pacing, kPacingSmooth);
    CHECK_EQ(rules.Get(L"new.exe").pacing, kPacingAuto);
    CHECK(!MoveAppPacing(rules, pacing));   // Once.
}
