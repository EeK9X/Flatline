#include "check.h"

#include "core/frame_pacer.h"
#include "core/low_latency.h"

#include <algorithm>
#include <cmath>
#include <deque>
#include <vector>

using namespace spikebuster::core;

namespace {

constexpr int64_t kTps = 10'000'000;   // 10 MHz, QueryPerformanceCounter's usual rate.
constexpr int64_t Ms(double ms) { return static_cast<int64_t>(ms * 10'000.0); }

// A small model of a GPU-bound game: the CPU needs `cpu` per frame, the GPU
// `gpu` (more), and the driver lets at most three frames wait for the GPU (the
// DXGI default), so without help the CPU runs three frames ahead. Returns the
// average time from a frame's start (input read) to the end of its GPU work,
// and the frames per second, over the last half of `frames` frames.
struct SimResult { double latencyMs; double fps; double cuttingShare; double gpuEstimateMs; };

SimResult Simulate(bool cut, double cpuMs, double gpuMs, int frames = 600, double lateMs = 0) {
    uint32_t seed = 12345;
    GpuQueueEstimator gpuCut(kTps);
    LeadEstimator lead(kTps);
    std::deque<int64_t> gpuDone;   // End of GPU work of frames presented, oldest first, not yet finished at "now".
    int64_t now = Ms(1);
    int64_t gpuFree = 0;           // When the GPU finishes everything submitted so far.
    std::vector<int64_t> starts, dones, submits;
    int cutting = 0;
    int64_t prevDoneKnown = 0;
    for (int i = 0; i < frames; ++i) {
        // Release point (after the previous Present).
        if (cut && starts.size() >= 2) {
            // Wait until the frame before the last presented one is done.
            const int64_t previous = dones[dones.size() - 2];
            const bool waited = previous > now;
            const int64_t waitStart = now;
            if (waited) now = previous;
            gpuCut.OnFrame(waited, now, submits[submits.size() - 2], waited ? static_cast<double>(now - waitStart) : -1.0);
            const auto plan = gpuCut.Plan(now);
            if (waited && plan.cutting) {
                ++cutting;
                now = std::max(now, plan.release);
                // A busy PC wakes the game up late now and then (0 to lateMs).
                seed = seed * 1664525u + 1013904223u;
                now += Ms(lateMs * static_cast<double>(seed >> 8) / static_cast<double>(1u << 24));
            }
        }
        (void)prevDoneKnown;
        const int64_t start = now;
        // CPU work, then Present. Present blocks while three frames already wait.
        now += Ms(cpuMs);
        lead.Add(static_cast<double>(now - start));
        while (gpuDone.size() >= 3) {
            if (gpuDone.front() > now) now = gpuDone.front();
            gpuDone.pop_front();
        }
        while (!gpuDone.empty() && gpuDone.front() <= now) gpuDone.pop_front();
        submits.push_back(now);
        const int64_t gpuStart = std::max(now, gpuFree);
        gpuFree = gpuStart + Ms(gpuMs);
        gpuDone.push_back(gpuFree);
        starts.push_back(start);
        dones.push_back(gpuFree);
    }
    const size_t from = starts.size() / 2;
    double sum = 0;
    for (size_t i = from; i < starts.size(); ++i) sum += static_cast<double>(dones[i] - starts[i]);
    const double latency = sum / static_cast<double>(starts.size() - from) / 10'000.0;
    const double seconds = static_cast<double>(dones.back() - dones[from]) / static_cast<double>(kTps);
    const double fps = static_cast<double>(starts.size() - 1 - from) / seconds;
    return {latency, fps, static_cast<double>(cutting) / frames, gpuCut.GpuFrameTicks() / 10'000.0};
}

} // namespace

TEST(LeadIsThe95thPercentilePlusHalfAMillisecond) {
    LeadEstimator lead(kTps);
    const double interval = static_cast<double>(Ms(7.2));
    CHECK_EQ(lead.Lead(interval), interval);   // Nothing measured: the whole interval (as Smooth).
    for (int i = 0; i < 64; ++i) lead.Add(static_cast<double>(i < 60 ? Ms(3) : Ms(6)));   // 4 slow frames in 64.
    // 95th percentile of 64 samples is the 61st smallest: 6 ms. Plus 0.5 ms.
    CHECK(std::abs(lead.Lead(interval) - static_cast<double>(Ms(6.5))) < 1.0);
    for (int i = 0; i < 64; ++i) lead.Add(static_cast<double>(Ms(3)));
    CHECK(std::abs(lead.Lead(interval) - static_cast<double>(Ms(3.5))) < 1.0);
    // Never longer than the interval.
    for (int i = 0; i < 64; ++i) lead.Add(static_cast<double>(Ms(10)));
    CHECK_EQ(lead.Lead(interval), interval);
}

TEST(LeadIgnoresPauses) {
    LeadEstimator lead(kTps);
    for (int i = 0; i < 64; ++i) lead.Add(static_cast<double>(Ms(2)));
    lead.Add(static_cast<double>(Ms(900)));   // Loading screen.
    lead.Add(-5);
    CHECK(std::abs(lead.CpuP95() - static_cast<double>(Ms(2))) < 1.0);
}

TEST(GpuCutEngagesOnlyWhenTheGpuIsTheBottleneck) {
    GpuQueueEstimator gpu(kTps);
    int64_t t = Ms(10);
    for (int i = 0; i < 32; ++i) { gpu.OnFrame(false, 0); }
    CHECK(!gpu.Engaged());   // GPU always done in time: CPU-bound, nothing to cut.
    for (int i = 0; i < 32; ++i) { t += Ms(10); gpu.OnFrame(true, t); }
    CHECK(gpu.Engaged());
    CHECK(std::abs(gpu.GpuFrameTicks() - static_cast<double>(Ms(10))) < 50.0);
    // CPU-bound again: lets go within half of the history.
    for (int i = 0; i < 9; ++i) gpu.OnFrame(false, 0);
    CHECK(!gpu.Engaged());
}

// The delay follows the wait: a long wait for the GPU starts the next frames
// later, a frame that finds the GPU idle starts them sooner.
TEST(GpuCutDelayFollowsTheWait) {
    GpuQueueEstimator gpu(kTps);
    int64_t t = Ms(10);
    for (int i = 0; i < 20; ++i) { t += Ms(10); gpu.OnFrame(true, t, 0, static_cast<double>(Ms(6))); }
    CHECK(gpu.Engaged());
    const double delay = gpu.DelayTicks();
    CHECK(delay > static_cast<double>(Ms(5)));
    CHECK_EQ(gpu.Plan(t).release, t + static_cast<int64_t>(std::llround(delay)));
    gpu.OnFrame(false, 0);
    CHECK(gpu.DelayTicks() < delay * 0.9);
    // Never more than 100 ms.
    for (int i = 0; i < 400; ++i) { t += Ms(10); gpu.OnFrame(true, t, 0, static_cast<double>(Ms(200))); }
    CHECK(gpu.DelayTicks() <= static_cast<double>(Ms(100)));
}

TEST(GpuCutFollowsAHeavierSceneQuickly) {
    GpuQueueEstimator gpu(kTps);
    int64_t t = Ms(10);
    for (int i = 0; i < 20; ++i) { t += Ms(8); gpu.OnFrame(true, t); }
    for (int i = 0; i < 8; ++i) { t += Ms(12); gpu.OnFrame(true, t); }
    CHECK(gpu.GpuFrameTicks() > static_cast<double>(Ms(11)));
}

// While the cut is on, the GPU waits for each frame a little: the time from the
// previous frame's end to the next Present is idle, not GPU work.
TEST(GpuCutCountsOnlyTheGpusOwnTime) {
    GpuQueueEstimator gpu(kTps);
    int64_t done = Ms(10);
    for (int i = 0; i < 40; ++i) {
        const int64_t submitted = done + Ms(2);   // Idle 2 ms, then 8 ms of work.
        done = submitted + Ms(8);
        gpu.OnFrame(true, done, submitted);
    }
    CHECK(std::abs(gpu.GpuFrameTicks() - static_cast<double>(Ms(8))) < 50.0);
}

// A busy CPU wakes the waiting thread late now and then; those delays aren't GPU time.
TEST(GpuCutIgnoresLateWakeUps) {
    GpuQueueEstimator gpu(kTps);
    int64_t done = Ms(10);
    for (int i = 0; i < 40; ++i) {
        const int64_t submitted = done;
        done = submitted + Ms(8) + (i % 3 == 0 ? Ms(6) : (i % 3 == 1 ? Ms(2) : 0));
        gpu.OnFrame(true, done, submitted);
    }
    CHECK(gpu.GpuFrameTicks() < static_cast<double>(Ms(8.5)));
}

TEST(GpuCutIgnoresPauses) {
    GpuQueueEstimator gpu(kTps);
    int64_t t = Ms(10);
    for (int i = 0; i < 20; ++i) { t += Ms(8); gpu.OnFrame(true, t); }
    t += Ms(2000);
    gpu.OnFrame(true, t);
    CHECK(std::abs(gpu.GpuFrameTicks() - static_cast<double>(Ms(8))) < 50.0);
}

// The model of a GPU-bound game: the cut removes the frames waiting for the
// GPU (about three frames of lag) for a small fps cost.
TEST(GpuCutRemovesQueuedFramesInAGpuBoundGame) {
    const auto off = Simulate(false, 4, 10);
    const auto on = Simulate(true, 4, 10);
    // Without the cut: start to GPU done is about 3 GPU frames plus.
    CHECK(off.latencyMs > 30);
    // With it: about one GPU frame plus the CPU time.
    CHECK(on.latencyMs < 16);
    CHECK(on.cuttingShare > 0.9);
    // The cut's own idle time between GPU frames doesn't count as GPU time.
    CHECK(std::abs(on.gpuEstimateMs - 10) < 0.5);
    // Frame rate stays within 5%.
    CHECK(on.fps > off.fps * 0.95);
    CHECK(off.fps > 99 && off.fps < 101);
}

// Late wake-ups (a busy CPU) would leave the GPU idle every frame; the margin
// grows until the frame rate holds, and the lag is still far below no cut.
TEST(GpuCutHoldsTheFrameRateOnABusyPc) {
    const auto off = Simulate(false, 4, 10, 1200);
    const auto on = Simulate(true, 4, 10, 1200, 3.0);
    CHECK(on.fps > off.fps * 0.95);
    CHECK(on.latencyMs < off.latencyMs * 0.6);
}

// Wake-ups that come late make every wait look longer than it was; the frame
// rate still holds and the lag is still far below no cut.
TEST(GpuCutHoldsTheFrameRateWithLateWakeUpsAfterTheWait) {
    const auto off = Simulate(false, 2, 8, 1200);
    const auto on = Simulate(true, 2, 8, 1200, 2.0);
    CHECK(on.fps > off.fps * 0.95);
    CHECK(on.latencyMs < off.latencyMs * 0.6);
}

TEST(GpuCutDoesNothingInACpuBoundGame) {
    const auto off = Simulate(false, 10, 4);
    const auto on = Simulate(true, 10, 4);
    CHECK(on.cuttingShare < 0.05);
    CHECK(std::abs(on.latencyMs - off.latencyMs) < 0.5);
    CHECK(std::abs(on.fps - off.fps) < 0.5);
}

// Early start, short hold: with the frame clock (FramePacer) at the cap, the
// game starts one lead before its slot and the frame waits at Present until the
// slot. Frames reach the screen on an exact clock and input is read about one
// lead (not one whole interval) before.
TEST(EarlyStartKeepsTheClockAndCutsInputAge) {
    FramePacer pacer(kTps);
    pacer.SetTarget(100, false);   // 10 ms slots.
    LeadEstimator lead(kTps);
    int64_t now = Ms(5);
    std::vector<int64_t> shown;
    double ageSum = 0;
    int ages = 0;
    for (int i = 0; i < 200; ++i) {
        // Release point: let the game go one lead before the next slot.
        if (i > 0) {
            const int64_t slot = pacer.Deadline(now);
            const int64_t release = slot - static_cast<int64_t>(lead.Lead(pacer.IntervalTicks()));
            if (release > now) now = release;
        }
        const int64_t start = now;
        now += Ms(i % 7 == 0 ? 3.0 : 2.0);   // CPU work, a little uneven.
        lead.Add(static_cast<double>(now - start));
        // Present: hold until the slot.
        const int64_t slot = pacer.Deadline(now);
        if (slot > now) now = slot;
        pacer.Release(now);
        shown.push_back(now);
        if (i > 100) { ageSum += static_cast<double>(now - start); ++ages; }
    }
    for (size_t i = 120; i < shown.size(); ++i) CHECK_EQ(shown[i] - shown[i - 1], Ms(10));
    // Input age: the lead (3 ms + 0.5), far less than the 10 ms Smooth pacing gives.
    CHECK(ageSum / ages < static_cast<double>(Ms(4)));
    CHECK(pacer.LateFrames() <= 1);
}
