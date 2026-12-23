// 1.57: NVIDIA driver low latency (core/driver_pacing.h).
#include "check.h"

#include "core/driver_pacing.h"
#include "core/frame_pacer.h"

using namespace spikebuster::core;

TEST(DriverPacingOnlyInLowLatencyWithACap) {
    CHECK(DriverPacingFor(true, true, 120, ReflexSupport::No) == DriverPacingRequest::On);
    CHECK(DriverPacingFor(true, true, 120, ReflexSupport::Unknown) == DriverPacingRequest::On);
    CHECK(DriverPacingFor(false, true, 120, ReflexSupport::No) == DriverPacingRequest::Off);   // Setting off (default).
    CHECK(DriverPacingFor(true, false, 120, ReflexSupport::No) == DriverPacingRequest::Off);   // Smooth pacing.
    CHECK(DriverPacingFor(true, true, 0, ReflexSupport::No) == DriverPacingRequest::Off);      // No cap.
}

TEST(DriverPacingLeavesGamesWithTheirOwnReflexAlone) {
    CHECK(DriverPacingFor(true, true, 120, ReflexSupport::Yes) == DriverPacingRequest::LeaveAlone);
    // Off still wins: the setting off never touches the driver for any game.
    CHECK(DriverPacingFor(false, true, 120, ReflexSupport::Yes) == DriverPacingRequest::Off);
}

// 1.91: the check box on the Overview.
TEST(DriverPacingIsOfferedOnlyWhereItWorks) {
    const DriverPacingSituation works{false, true, true, true, true, 11, ReflexSupport::No};
    const auto offered = [&](auto&& change) { auto s = works; change(s); return DriverPacingOffered(s); };
    CHECK(DriverPacingOffered(works));
    CHECK(offered([](auto& s) { s.presentApi = 12; }));
    CHECK(offered([](auto& s) { s.reflex = ReflexSupport::Unknown; }));   // As in DriverPacingFor.
    CHECK(!DriverPacingOffered({}));
    CHECK(!offered([](auto& s) { s.flatlinePaces = false; }));   // Limiter off, or the Driver or Game method.
    CHECK(!offered([](auto& s) { s.lowLatency = false; }));
    CHECK(!offered([](auto& s) { s.nvidia = false; }));
    CHECK(!offered([](auto& s) { s.game64 = false; }));
    CHECK(!offered([](auto& s) { s.reflex = ReflexSupport::Yes; }));
    for (uint32_t api : {0u, 9u, 10u, 20u, 30u}) CHECK(!offered([api](auto& s) { s.presentApi = api; }));
}

// A game that misbehaves with it is closed by then: the box must still be there to uncheck.
TEST(DriverPacingThatIsOnCanBeTurnedOffWithoutAGame) {
    DriverPacingSituation s;
    s.settingOn = s.lowLatency = s.nvidia = true;
    CHECK(DriverPacingOffered(s));
    s.reflex = ReflexSupport::Yes;
    CHECK(DriverPacingOffered(s));
    s.lowLatency = false;
    CHECK(!DriverPacingOffered(s));
    s.lowLatency = true; s.nvidia = false;
    CHECK(!DriverPacingOffered(s));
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

TEST(DriverPacingTextSaysWhyFlatlinePaces) {
    CHECK(DriverPacingText(DriverPacingState::Off) == nullptr);
    for (auto s : {DriverPacingState::Active, DriverPacingState::NotNvidia, DriverPacingState::NotSupported,
                   DriverPacingState::GameReflex, DriverPacingState::Failed})
        CHECK(DriverPacingText(s) != nullptr);
}
