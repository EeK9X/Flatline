// Plain C functions around the frame trace, for rust/app/src/trace.rs, which holds the same layouts.
// Nothing may throw into the caller. What a call hands out stays valid until the next call; one thread calls.
#include "app/presentation_etw.h"

#include <cstring>
#include <cwchar>

using namespace spikebuster;

namespace spikebuster { bool PresentationEtwEnded(); }   // Added by CMakeLists.txt.

extern "C" {

struct FlatlinePath {
    uint32_t state, error;
    int32_t width, height;
    uint32_t measured, mpo, mpoKnown, fresh;
    wchar_t runtime[32], model[64];
};

struct FlatlineFrame { uint64_t qpc, chain; float presentMs, displayMs, untilDisplayedMs, unused; };
struct FlatlineLatency { uint64_t qpc; float frameMs, ms[core::kLatencyMetricCount]; };
struct FlatlineGen { uint64_t qpc, value; uint32_t kind, unused; };
struct FlatlineSystem { uint32_t type, pid; wchar_t name[120]; };

struct FlatlineBatch {
    uint64_t frequency;
    const FlatlineFrame* frames;
    const FlatlineLatency* latency;
    const FlatlineGen* gen;
    const FlatlineSystem* system;
    uint64_t frameCount, latencyCount, genCount, systemCount;
    uint64_t lostEvents, lostBuffers;
    uint32_t lossRead, reflex;
};

#define API __declspec(dllexport)

API int flatline_trace_start() noexcept { try { return StartPresentationEtw(); } catch (...) { return 0; } }
API void flatline_trace_stop() noexcept { try { StopPresentationEtw(); } catch (...) {} }
API void flatline_trace_target(uint32_t pid) noexcept { try { SetPresentationEtwTarget(pid); } catch (...) {} }
API void flatline_trace_companion(uint32_t pid) noexcept { try { SetPresentationEtwCompanion(pid); } catch (...) {} }
API void flatline_trace_input(int on) noexcept { try { SetPresentationEtwInputTracking(on != 0); } catch (...) {} }
// The trace should be running, but another program ended it.
API int flatline_trace_ended() noexcept { try { return PresentationEtwEnded() && ReadPresentationEtw().state == EtwCollectorState::Running; } catch (...) { return 0; } }
API uint64_t flatline_trace_cpu() noexcept { try { return PresentationEtwCpuTime(); } catch (...) { return 0; } }

API void flatline_trace_path(FlatlinePath* out) noexcept {
    *out = {};
    try {
        const auto v = ReadPresentationEtw();
        *out = {static_cast<uint32_t>(v.state), v.errorCode, v.presentWidth, v.presentHeight, v.presentMeasured, v.mpoActive, v.mpoReported, v.fresh, {}, {}};
        wcsncpy_s(out->runtime, v.runtime.c_str(), _TRUNCATE);
        wcsncpy_s(out->model, v.presentationModel.c_str(), _TRUNCATE);
    } catch (...) {}
}

API void flatline_trace_take(FlatlineBatch* out) noexcept {
    *out = {};
    try {
        static std::vector<FlatlineFrame> frames;
        static std::vector<FlatlineLatency> latency;
        static std::vector<FlatlineGen> gen;
        static std::vector<FlatlineSystem> system;
        frames.clear(); latency.clear(); gen.clear(); system.clear();
        for (const auto& e : TakePresentationSystemEvents()) {
            auto& s = system.emplace_back(FlatlineSystem{static_cast<uint32_t>(e.type), e.processId, {}});
            wcsncpy_s(s.name, e.imageName.c_str(), _TRUNCATE);
        }
        const auto batch = TakePresentationFrames();
        for (const auto& f : batch.frames) frames.push_back({f.presentQpc, f.swapChain, f.msBetweenPresents, f.msBetweenDisplayChange, f.msUntilDisplayed, 0});
        for (const auto& s : batch.latency) {
            auto& l = latency.emplace_back(FlatlineLatency{s.qpc, s.frameMs, {}});
            memcpy(l.ms, s.ms.data(), sizeof(l.ms));
        }
        for (const auto& e : batch.frameGen) gen.push_back({e.qpc, e.value, static_cast<uint32_t>(e.kind), 0});
        *out = {batch.qpcFrequency, frames.data(), latency.data(), gen.data(), system.data(), frames.size(), latency.size(), gen.size(), system.size(),
                batch.loss.events, batch.loss.buffers, batch.loss.read, batch.reflexMarkers};
    } catch (...) {}
}

} // extern "C"
