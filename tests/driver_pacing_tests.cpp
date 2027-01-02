// 1.57: NVIDIA driver low latency (core/driver_pacing.h).
#include "check.h"

#include "core/driver_pacing.h"
#include "core/frame_pacer.h"

using namespace spikebuster::core;

TEST(TheDriverPacesOnlyWithNvidiaPicked) {
    CHECK(DriverPacingFor(kPacingNvidia, ReflexSupport::No) == DriverPacingRequest::On);
    CHECK(DriverPacingFor(kPacingNvidia, ReflexSupport::Unknown) == DriverPacingRequest::On);
    CHECK(DriverPacingFor(kPacingLowLatency, ReflexSupport::No) == DriverPacingRequest::Off);
    CHECK(DriverPacingFor(kPacingSmooth, ReflexSupport::No) == DriverPacingRequest::Off);
}

TEST(DriverPacingLeavesGamesWithTheirOwnReflexAlone) {
    CHECK(DriverPacingFor(kPacingNvidia, ReflexSupport::Yes) == DriverPacingRequest::LeaveAlone);
    // Not picked still wins: the driver is never touched for any other game.
    CHECK(DriverPacingFor(kPacingLowLatency, ReflexSupport::Yes) == DriverPacingRequest::Off);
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
    for (uint32_t api : {9u, 10u, 11u, 12u, 20u}) CHECK(DriverPacingPossible({api, ReflexSupport::No}));
    CHECK(!DriverPacingPossible({kMotionApiOpenGl, ReflexSupport::No}));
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
                   DriverPacingState::GameReflex, DriverPacingState::Failed, DriverPacingState::LateLoad})
        CHECK(DriverPacingText(s) != nullptr);
}

namespace {
struct StandInDriver final : DriverMode::Driver {
    bool SetMode(bool on, uint32_t intervalUs) override { ++calls; if (refuses) return false; isOn = on; interval = intervalUs; return true; }
    bool GameSleeps() override { return gameSleeps; }
    bool refuses = false, gameSleeps = false, isOn = false;
    uint32_t interval = 0;
    int calls = 0;
};
} // namespace

TEST(TheDriverModeIsSentOnceAndTurnedOffWithTheCap) {
    StandInDriver driver;
    DriverMode mode;
    DriverPacingState state{};
    for (int i = 0; i < 500; ++i) CHECK(mode.OnFrame(driver, DriverPacingRequest::On, 8333, 8333, state));
    CHECK(state == DriverPacingState::Active && mode.Active() && driver.isOn && driver.interval == 8333u);
    CHECK_EQ(driver.calls, 1);
    CHECK(mode.OnFrame(driver, DriverPacingRequest::On, 10000, 8333, state));
    CHECK_EQ(driver.interval, 10000u);
    CHECK(!mode.OnFrame(driver, DriverPacingRequest::On, 0, 8333, state));   // No cap.
    CHECK(state == DriverPacingState::Off && !mode.Active() && !driver.isOn);
    CHECK(mode.OnFrame(driver, DriverPacingRequest::On, 8333, 8333, state));
    CHECK(!mode.OnFrame(driver, DriverPacingRequest::LeaveAlone, 8333, 8333, state));
    CHECK(state == DriverPacingState::GameReflex && !driver.isOn);
}

TEST(ADriverThatRefusesOrLetsGoIsNotAskedAgain) {
    StandInDriver driver;
    DriverMode mode;
    DriverPacingState state{};
    driver.refuses = true;
    for (int i = 0; i < 10; ++i) CHECK(!mode.OnFrame(driver, DriverPacingRequest::On, 8333, 8333, state));
    CHECK(state == DriverPacingState::Failed);
    CHECK_EQ(driver.calls, 1);
    // A new device or swap chain gets its own try; one that doesn't hold the cap goes back to Flatline.
    mode.Forget(nullptr);
    driver.refuses = false;
    int held = 0;
    while (held < 1000 && mode.OnFrame(driver, DriverPacingRequest::On, 8333, 2000, state)) ++held;
    CHECK_EQ(held, DriverCapCheck::kFrames - 1);
    CHECK(state == DriverPacingState::Failed && !driver.isOn);
    CHECK(!mode.OnFrame(driver, DriverPacingRequest::On, 8333, 8333, state));
    mode.Forget(&driver);
    CHECK(mode.OnFrame(driver, DriverPacingRequest::On, 8333, 8333, state));
    // One slow frame is no reason to give up, several in a row are, and so is a refusal.
    for (int i = 0; i < 20; ++i) { mode.Held(driver, DriverMode::Hold::Late); mode.Held(driver, DriverMode::Hold::Late); mode.Held(driver, DriverMode::Hold::LetGo); }
    CHECK(driver.isOn);
    for (int i = 0; i < DriverMode::kLateInARow; ++i) mode.Held(driver, DriverMode::Hold::Late);
    CHECK(!driver.isOn && !mode.OnFrame(driver, DriverPacingRequest::On, 8333, 8333, state));
    mode.Forget(&driver);
    CHECK(mode.OnFrame(driver, DriverPacingRequest::On, 8333, 8333, state));
    mode.Held(driver, DriverMode::Hold::Refused);
    CHECK(!driver.isOn && !mode.OnFrame(driver, DriverPacingRequest::On, 8333, 8333, state));
}

TEST(AGameThatDrivesTheDriverItselfIsLeftAlone) {
    StandInDriver driver;
    DriverMode mode;
    DriverPacingState state{};
    driver.gameSleeps = true;
    CHECK(!mode.OnFrame(driver, DriverPacingRequest::On, 8333, 8333, state));
    CHECK(state == DriverPacingState::GameReflex);
    CHECK_EQ(driver.calls, 0);
}

// 2.22: what a Vulkan game's device gets, and when it is left as it is.
TEST(AVulkanDeviceGetsOnlyTheExtensionsItLacks) {
    const std::vector<std::string_view> card{"VK_KHR_swapchain", "VK_KHR_present_id", "VK_KHR_timeline_semaphore", "VK_NV_low_latency2"};
    auto plan = PlanVulkanPacing({"VK_KHR_swapchain"}, card, true);
    CHECK(plan.state == DriverPacingState::Active);
    CHECK_EQ(plan.add.size(), size_t{3});
    plan = PlanVulkanPacing({"VK_KHR_swapchain", "VK_KHR_timeline_semaphore", "VK_KHR_present_id2"}, card, true);
    CHECK(plan.state == DriverPacingState::Active);
    CHECK_EQ(plan.add.size(), size_t{1});
    CHECK(std::string_view(plan.add[0]) == "VK_NV_low_latency2");
    // An older driver, another card, and games with their own Reflex: nothing is added.
    plan = PlanVulkanPacing({"VK_KHR_swapchain"}, {"VK_KHR_swapchain", "VK_KHR_present_id", "VK_KHR_timeline_semaphore"}, true);
    CHECK(plan.state == DriverPacingState::Failed && plan.add.empty());
    plan = PlanVulkanPacing({"VK_KHR_swapchain"}, {"VK_KHR_present_id", "VK_NV_low_latency2"}, true);
    CHECK(plan.state == DriverPacingState::Failed && plan.add.empty());
    plan = PlanVulkanPacing({"VK_KHR_swapchain"}, card, false);
    CHECK(plan.state == DriverPacingState::NotNvidia && plan.add.empty());
    CHECK(PlanVulkanPacing({"VK_KHR_timeline_semaphore"}, card, true).add.empty());   // A device that shows nothing.
    for (std::string_view own : {"VK_NV_low_latency", "VK_NV_low_latency2"}) {
        plan = PlanVulkanPacing({"VK_KHR_swapchain", own}, card, true);
        CHECK(plan.state == DriverPacingState::GameReflex && plan.add.empty());
    }
}
