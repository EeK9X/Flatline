// 1.57: NVIDIA driver low latency (core/driver_pacing.h).
#include "check.h"

#include "core/driver_pacing.h"
#include "core/frame_pacer.h"

using namespace spikebuster::core;

TEST(TheDriverPacesOnlyWithNvidiaPickedAndACap) {
    CHECK(DriverPacingFor(kPacingNvidia, 120, ReflexSupport::No) == DriverPacingRequest::On);
    CHECK(DriverPacingFor(kPacingNvidia, 120, ReflexSupport::Unknown) == DriverPacingRequest::On);
    CHECK(DriverPacingFor(kPacingLowLatency, 120, ReflexSupport::No) == DriverPacingRequest::Off);
    CHECK(DriverPacingFor(kPacingSmooth, 120, ReflexSupport::No) == DriverPacingRequest::Off);
    CHECK(DriverPacingFor(kPacingNvidia, 0, ReflexSupport::No) == DriverPacingRequest::Off);      // No cap.
}

TEST(DriverPacingLeavesGamesWithTheirOwnReflexAlone) {
    CHECK(DriverPacingFor(kPacingNvidia, 120, ReflexSupport::Yes) == DriverPacingRequest::LeaveAlone);
    // Not picked still wins: the driver is never touched for any other game.
    CHECK(DriverPacingFor(kPacingLowLatency, 120, ReflexSupport::Yes) == DriverPacingRequest::Off);
}

// NVIDIA is Flatline's Low latency with the driver on top, so a game the driver can't pace still gets Low latency.
TEST(NvidiaPacingIsLowLatencyForTheGame) {
    CHECK(PointOf(kPacingSmooth) == PacingPoint::Smooth);
    CHECK(PointOf(kPacingLowLatency) == PacingPoint::LowLatency);
    CHECK(PointOf(kPacingNvidia) == PacingPoint::LowLatency);
}

// 2.11: NVIDIA in the Pacing row is gray only where the driver is known not to work.
TEST(NvidiaCanBePickedUnlessTheGameRulesItOut) {
    CHECK(DriverPacingPossible({}));   // Nothing known yet.
    for (uint32_t api : {9u, 10u, 11u, 12u}) CHECK(DriverPacingPossible({api, ReflexSupport::No}));
    for (uint32_t api : {20u, 30u}) CHECK(!DriverPacingPossible({api, ReflexSupport::No}));
    CHECK(!DriverPacingPossible({11, ReflexSupport::Yes}));
}

TEST(ThePacingShortcutSkipsNvidiaWhereItCantWork) {
    CHECK_EQ(NextPacing(kPacingAuto, true), kPacingSmooth);
    CHECK_EQ(NextPacing(kPacingSmooth, true), kPacingLowLatency);
    CHECK_EQ(NextPacing(kPacingLowLatency, true), kPacingNvidia);
    CHECK_EQ(NextPacing(kPacingNvidia, true), kPacingAuto);
    CHECK_EQ(NextPacing(kPacingLowLatency, false), kPacingAuto);
    CHECK_EQ(NextPacing(kPacingNvidia, false), kPacingAuto);
}

TEST(DriverIntervalIsTheCapInMicroseconds) {
    CHECK_EQ(DriverIntervalUs(0), 0u);
    CHECK_EQ(DriverIntervalUs(-5), 0u);
    CHECK_EQ(DriverIntervalUs(120000), 8333u);
    CHECK_EQ(DriverIntervalUs(141000), 7092u);
    CHECK_EQ(DriverIntervalUs(60000), 16667u);
}

TEST(DriverIntervalRampMovesOnePercentPerFrame) {
    DriverIntervalRamp ramp;
    CHECK_EQ(ramp.Step(10000, true), 10000u);   // First frame: straight to the target.
    // 100 fps to 50 fps: 10 ms to 20 ms, at most 1% of the current interval per frame.
    uint32_t previous = ramp.Current();
    int frames = 0;
    while (ramp.Current() != 20000 && frames < 1000) {
        const uint32_t now = ramp.Step(20000, true);
        CHECK(now > previous);
        CHECK(now - previous <= static_cast<uint32_t>(previous * FramePacer::RampStep() + 1));
        previous = now;
        ++frames;
    }
    CHECK_EQ(ramp.Current(), 20000u);
    CHECK(frames > 50);   // A drift, not a jump.
    // Without Flicker Guard it jumps.
    CHECK_EQ(ramp.Step(8000, false), 8000u);
    // Cap off resets at once, and the next cap starts fresh.
    CHECK_EQ(ramp.Step(0, true), 0u);
    CHECK_EQ(ramp.Step(16667, true), 16667u);
}

// A driver that accepts the cap and then doesn't hold it: Flatline has to take over.
TEST(ADriverThatDoesNotHoldTheCapIsNoticed) {
    DriverCapCheck check;
    auto run = [&check](double frameUs, int frames) {
        for (int i = 0; i < frames; ++i) if (!check.OnFrame(frameUs, 8333)) return false;
        return true;
    };
    CHECK(run(8333, 5000));
    CHECK(run(8000, 5000));    // A little above the cap is the driver's own rounding.
    CHECK(run(16000, 5000));   // A game that can't reach the cap.
    CHECK(run(3000, 60) && run(12000, 60));   // A short burst.
    CHECK(!run(3000, DriverCapCheck::kFrames));
    CHECK(check.OnFrame(3000, 0));   // No cap.
}

TEST(DriverPacingTextSaysWhyFlatlinePaces) {
    CHECK(DriverPacingText(DriverPacingState::Off) == nullptr);
    for (auto s : {DriverPacingState::Active, DriverPacingState::NotNvidia, DriverPacingState::NotSupported,
                   DriverPacingState::GameReflex, DriverPacingState::Failed})
        CHECK(DriverPacingText(s) != nullptr);
}
