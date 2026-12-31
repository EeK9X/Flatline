// Flatline core: the Auto pacing switch.
//
// Auto uses Smooth, and Low latency in games that max out the graphics card. Smooth is the most
// even while a game holds its cap. Below the cap it never waits, so finished frames pile up in
// front of the GPU and each one adds input lag; Low latency's GPU lag cut (core/low_latency.h)
// removes that queue. NVIDIA pacing is never picked by itself: it is unproven in real games here,
// and published tests show less even frame times with it.
//
// Whether the GPU is what holds a game back is asked of the GPU lag cut itself: a game that stays
// below its cap gets Low latency for a short trial, and keeps it only if the cut had work to do.
// Fed about once a second while the game runs. Within one run Auto only goes from Smooth to Low
// latency, never back, so a game's feel doesn't keep changing; the next start uses what was learned.
//
// No Windows headers: unit tested on any platform.
#pragma once

#include <cstdint>
#include <string>

#include "core/reflex.h"

namespace spikebuster::core {

// Why Auto uses what it uses.
enum class AutoPacingReason {
    GpuKeepsUp,        // Smooth: nothing learned that speaks for Low latency.
    GpuMaxedOut,       // Low latency (or its trial).
    GameReflex,        // Smooth: the game's own Reflex deals with the queue.
    FrameGeneration,   // Smooth: the GPU lag cut isn't made for generated frames.
    CutOff,            // Smooth: "Cut GPU lag" is off in Settings.
};

struct AutoPacingFacts {
    uint32_t presentApi = 0;   // PacerBlock::presentApi (0: not known yet).
    ReflexSupport reflex = ReflexSupport::Unknown;
    bool frameGeneration = false;
    bool gpuCut = true;        // Settings > Limiter > Cut GPU lag.
};

// What rules Low latency out for this game, or GpuKeepsUp when nothing does.
AutoPacingReason AutoPacingRuledOut(const AutoPacingFacts& facts);

struct AutoPacingSample {
    double fps = 0;         // Measured; 0 or less: no reading (the game isn't in front).
    double capFps = 0;      // 0: no cap.
    bool cutting = false;   // The GPU lag cut has work to do (GpuCutState::Cutting).
};

class AutoPacing {
public:
    // A game started. `gpuMaxed`: what an earlier run found.
    void Start(bool gpuMaxed);
    void Tick(const AutoPacingFacts& facts, const AutoPacingSample& sample);

    int Pacing() const;   // kPacingSmooth or kPacingLowLatency.
    AutoPacingReason Reason() const { return m_ruledOut != AutoPacingReason::GpuKeepsUp ? m_ruledOut : Pacing() == 0 ? AutoPacingReason::GpuKeepsUp : AutoPacingReason::GpuMaxedOut; }
    bool GpuMaxed() const { return m_gpuMaxed; }   // To save for the next start.

    static constexpr int kBelowSeconds = 20;      // This long below the cap starts a trial.
    static constexpr int kTrialSeconds = 15;
    static constexpr int kRetrySeconds = 300;     // After a trial that found nothing to cut.
    static constexpr int kForgetSeconds = 600;    // This long at the cap: the next start uses Smooth.

private:
    enum class Phase { Watching, Trial, LowLatency };
    Phase m_phase = Phase::Watching;
    AutoPacingReason m_ruledOut = AutoPacingReason::GpuKeepsUp;
    bool m_known = false;      // The game's API and Reflex are known.
    bool m_gpuMaxed = false;
    int m_below = 0;           // Seconds below the cap, less those at it.
    int m_trial = 0, m_trialCuts = 0;
    int m_retryIn = 0;
    int m_atCap = 0;           // Seconds without the cut having work, in a row but for short bursts.
};

// The switch's tooltip: what it does, what it uses now and why. `running`: the game runs with Flatline's limiter.
const wchar_t* AutoPacingText(AutoPacingReason reason, bool running);

// The overlay's PACING value: `pacing` as in GameRule, `driverPaces`: the NVIDIA driver really does (else NVIDIA is Low latency).
std::wstring PacingNowText(int pacing, bool driverPaces, bool autoPicked);

} // namespace spikebuster::core
