// Flatline core (1.39): the planning behind Low latency pacing.
//
// Low latency pacing has two parts, both inside FlatlinePacer.dll:
//
//   1. Early start, short hold. The game's next frame is let go a learned "lead"
//      before its slot on the frame clock (FramePacer), and the finished frame is
//      held at Present until the slot. Input is read only about one lead before
//      the frame is shown (low lag), and frames still reach the screen on an
//      even clock (flat frame times). The lead is how long recent frames took
//      from their start to Present (95th percentile) plus a small margin, so
//      nearly every frame is ready in time. Idea from ReLimiter (MIT).
//
//   2. GPU lag cut ("Cut GPU lag"). When the game
//      runs below the cap because the GPU is the bottleneck, finished frames
//      would pile up waiting for the GPU, and each one adds a frame of input lag.
//      The DLL marks the end of each frame's GPU work with a fence (Direct3D 11
//      and 12) or a marker it keeps asking (the other APIs, pacer/gpu_fence.h). Before letting the game start a new frame it waits until the GPU
//      has finished the frame before the one it is drawing, then a bit longer:
//      the GPU's time per frame minus the game's CPU time, so the new frame's
//      work arrives just as the GPU becomes free (just in time, as NVIDIA Reflex
//      does). Nothing waits in line, at the cost of a few percent fps.
//
// No Windows headers: unit tested on any platform. Times are ticks
// (QueryPerformanceCounter in the DLL).
#pragma once

#include <array>
#include <cstdint>

namespace spikebuster::core {

// Rolling 95th percentile of the game's CPU time per frame (start to Present).
class LeadEstimator {
public:
    explicit LeadEstimator(int64_t ticksPerSecond);

    void Add(double cpuTicks);
    void Reset();
    int Count() const { return m_count; }
    // 95th percentile of the last kWindow samples (0 with none).
    double CpuP95() const;
    // The lead: CpuP95() plus the margin, at most `intervalTicks` (then the game
    // starts right after the previous Present, as Smooth pacing does).
    double Lead(double intervalTicks) const;
    double MarginTicks() const { return m_margin; }

    static constexpr int kWindow = 64;

private:
    double m_tps;
    double m_margin;   // 0.5 ms.
    std::array<double, kWindow> m_samples{};
    int m_count = 0;
    int m_next = 0;
};

// What the GPU lag cut decides for one frame.
struct GpuCutPlan {
    bool cutting = false;     // The GPU is the bottleneck now; `release` is in force.
    int64_t release = 0;      // Let the game start its next frame no earlier than this.
};

// Learns the GPU's time per frame from fence completions the DLL waited for.
class GpuQueueEstimator {
public:
    explicit GpuQueueEstimator(int64_t ticksPerSecond);

    // One call per frame at the release point. `waited`: the previous frame's
    // GPU work was still running and the DLL waited for it; `doneAt` is when it
    // finished (the wait's end), and `submittedAt` when the game presented that
    // frame; `waitTicks` how long the DLL waited. Not waited: the GPU was
    // already done (it keeps up, or the game is CPU-bound, or the cut started
    // the game too late) and the others are unused.
    //
    // The GPU's time for the frame is counted from when it could start it (the
    // later of the previous frame's end and the frame's Present), not from the
    // previous frame's end alone: while the cut is on the GPU idles a little
    // between frames, and counting that idle time would make the cut wait
    // longer, and so the GPU idle longer, every frame.
    void OnFrame(bool waited, int64_t doneAt, int64_t submittedAt = 0, double waitTicks = -1);
    void Reset();

    // The GPU is the bottleneck: the DLL had to wait in at least half of the
    // last 16 frames.
    bool Engaged() const;
    // How long after the GPU finished a frame the game starts its next (ticks).
    double DelayTicks() const { return m_delay; }
    // GPU time per frame (second shortest of the last 8 measured); 0 until two such completions in a row were seen.
    double GpuFrameTicks() const { return m_gpuFrame; }

    // The release time for the next frame: `doneAt` plus the learned delay, so
    // the game's next frame reaches the GPU just as it finishes the one it is
    // drawing. The delay follows the DLL's wait (see OnFrame) and drops quickly
    // when the GPU runs out of work, so the frame rate holds on any PC.
    GpuCutPlan Plan(int64_t doneAt) const;

    static constexpr int kHistory = 16;

private:
    double m_tps;
    double m_gpuFrame = 0;
    static constexpr int kSpacings = 8;
    std::array<double, kSpacings> m_spacings{};
    int m_spacingCount = 0;
    int m_spacingNext = 0;
    double m_delay = 0;           // Learned delay after the GPU finished a frame.
    double Target() const;        // The wait the delay aims for.
    int64_t m_lastDone = 0;       // Last completion it waited for, 0 if the last frame didn't wait.
    uint32_t m_waitBits = 0;      // Last kHistory frames, bit set = waited.
    int m_frames = 0;
};

} // namespace spikebuster::core
