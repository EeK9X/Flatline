#include "presentation_etw.h"

#include <PresentData/PresentMonTraceConsumer.hpp>
#include <PresentData/PresentMonTraceSession.hpp>
#include <IntelPresentMon/CommonUtilities/Qpc.h>
#include <IntelPresentMon/CommonUtilities/mc/MetricsCalculator.h>
#include <IntelPresentMon/CommonUtilities/mc/MetricsTypes.h>
#include <IntelPresentMon/CommonUtilities/mc/UnifiedSwapChain.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <map>
#include <memory>
#include <mutex>
#include <thread>
#include <unordered_map>
#include <vector>

namespace spikebuster {
namespace {

constexpr wchar_t kSessionName[] = L"SpikeBuster.Presentation.v1";

std::mutex g_mutex;
std::unique_ptr<PMTraceConsumer> g_consumer;
std::unique_ptr<PMTraceSession> g_session;
std::thread g_traceThread;
std::atomic<uint64_t> g_finishedTraceCpu{0};

uint64_t ThreadCpu(HANDLE thread) {
    FILETIME created{}, exited{}, kernel{}, user{};
    if (!GetThreadTimes(thread, &created, &exited, &kernel, &user)) return 0;
    return ((static_cast<uint64_t>(kernel.dwHighDateTime) << 32) | kernel.dwLowDateTime) +
           ((static_cast<uint64_t>(user.dwHighDateTime) << 32) | user.dwLowDateTime);
}
DWORD g_targetPid{};
DWORD g_companionPid{};   // 2.02: SetPresentationEtwCompanion.
EtwPresentationValues g_latest;
std::atomic<uint64_t> g_ownChain{0};   // 1.75: Flatline's motion clarity swap chain in the target.
std::chrono::steady_clock::time_point g_lastFrame{};

// Frame metrics, computed exactly as PresentMon 2.6.1's console tool does
// (PresentMon/OutputThread.cpp, default metrics): one UnifiedSwapChain per swap
// chain, the first present only seeds it, lost and failed presents are skipped,
// and swap chains idle for 4 seconds are dropped.
namespace mc = pmon::util::metrics;
std::unordered_map<uint64_t, mc::UnifiedSwapChain> g_chains;
std::vector<core::FrameRecord> g_pendingFrames;
std::vector<core::LatencySample> g_pendingLatency;
std::vector<core::FrameGenEvent> g_pendingFrameGen;
constexpr size_t kMaxPendingFrames = 200000;
bool g_reflexMarkers = false;   // 1.38: the target sent NVIDIA Reflex (PCL) markers since it became the target.
bool g_trackInput = false;   // Opt-in: input and PC latency (SetPresentationEtwInputTracking).
std::vector<EtwSystemEvent> g_systemEvents;
constexpr size_t kMaxSystemEvents = 4096;
// 1.87: events Windows dropped, asked for once a second while frames are taken.
core::TraceLossCounter g_lossCounter;
std::chrono::steady_clock::time_point g_lossRead{};

core::TraceLoss ReadLossLocked() {
    g_lossRead = std::chrono::steady_clock::now();
    EtwStatus status{};
    if (!g_session || !g_session->QueryEtwStatus(&status)) return {};
    return g_lossCounter.Update(status.mEtwEventsLost, status.mEtwBuffersLost);
}

void ResetFrameStateLocked() {
    g_chains.clear();
    g_pendingFrames.clear();
    g_pendingLatency.clear();
    g_pendingFrameGen.clear();
    g_systemEvents.clear();
}

void ConsumeFramesLocked(const std::vector<std::shared_ptr<PresentEvent>>& events) {
    if (!g_session) return;
    const auto frequency = static_cast<uint64_t>(g_session->mTimestampFrequency.QuadPart);
    const auto start = static_cast<uint64_t>(g_session->mStartTimestamp.QuadPart);
    if (!frequency) return;
    pmon::util::QpcConverter qpc(frequency, start);
    uint64_t latest = 0;
    for (const auto& event : events) {
        if (!event || event->ProcessId != g_targetPid) continue;
        if (event->IsLost || event->PresentFailed) continue;
        if (event->PclSimStartTime || event->PclPresentStartTime || event->PclRenderSubmitStartTime || event->PclInputPingTime) g_reflexMarkers = true;
        auto& chain = g_chains[event->SwapChainAddress];
        latest = std::max(latest, event->PresentStartTime);
        if (!chain.swapChain.lastPresent.has_value()) {
            chain.SeedFromFirstPresent(mc::FrameData::CopyFrameData(event));
            continue;
        }
        auto ready = chain.Enqueue(mc::FrameData::CopyFrameData(event), mc::MetricsVersion::V2);
        for (auto& item : ready) {
            mc::FrameData& frame = item.presentPtr != nullptr ? *item.presentPtr : item.present;
            auto computed = mc::ComputeMetricsForPresent(qpc, frame, item.nextDisplayedPtr, chain.swapChain, mc::MetricsVersion::V2);
            for (const auto& result : computed) {
                const auto& m = result.metrics;
                core::FrameRecord record;
                record.presentQpc = m.presentStartQpc;
                record.swapChain = frame.swapChainAddress;
                record.msBetweenPresents = static_cast<float>(m.msBetweenPresents);
                record.msBetweenDisplayChange = static_cast<float>(m.msBetweenDisplayChange);
                record.msUntilDisplayed = static_cast<float>(m.msUntilDisplayed);
                record.msGpuBusy = static_cast<float>(m.msGPUBusy);
                if (g_pendingFrames.size() < kMaxPendingFrames) g_pendingFrames.push_back(record);
                // Latency, per displayed frame. PresentMon leaves a metric NaN when it
                // has no data (no input on this frame, no Reflex markers); Set keeps those at 0.
                if (m.msUntilDisplayed > 0 && g_pendingLatency.size() < kMaxPendingFrames) {
                    core::LatencySample sample;
                    sample.qpc = m.presentStartQpc;
                    sample.frameMs = static_cast<float>(m.msBetweenPresents);
                    sample.Set(core::LatencyMetric::Render, m.msDisplayLatency);
                    sample.Set(core::LatencyMetric::Present, m.msUntilDisplayed);
                    if (g_trackInput) {
                        sample.Set(core::LatencyMetric::Input, m.msAllInputPhotonLatency);
                        sample.Set(core::LatencyMetric::Click, m.msClickToPhotonLatency);
                        sample.Set(core::LatencyMetric::Pc, m.msPcLatency);
                    }
                    g_pendingLatency.push_back(sample);
                }
            }
        }
    }
    if (latest) {
        const uint64_t idle = frequency * 4;
        const uint64_t minTimestamp = latest > idle ? latest - idle : 0;
        for (auto it = g_chains.begin(); it != g_chains.end();) {
            if (it->second.IsPrunableBefore(minTimestamp)) it = g_chains.erase(it);
            else ++it;
        }
    }
}

// 2.02: the game's markers, the frame types its library or the driver names, and the companion's presents.
void ConsumeFrameGenLocked(const std::vector<std::shared_ptr<PresentEvent>>& events) {
    auto add = [](uint64_t qpc, uint64_t value, core::FrameGenEventKind kind) {
        if (g_pendingFrameGen.size() < kMaxPendingFrames) g_pendingFrameGen.push_back({qpc, value, kind});
    };
    std::vector<AppFrameEvent> appFrames;
    g_consumer->DequeueAppFrameEvents(appFrames);
    for (const auto& e : appFrames) {
        using Kind = AppFrameEvent::Kind;
        using Out = core::FrameGenEventKind;
        if (e.Type != Kind::FlipFrameType && e.ProcessId != g_targetPid) continue;
        add(e.QpcTime, e.Value, e.Type == Kind::PclSimulationStart ? Out::MarkerSimulation : e.Type == Kind::PclRenderSubmitStart ? Out::MarkerRender
                              : e.Type == Kind::PclPresentStart ? Out::MarkerPresent : e.Type == Kind::PresentFrameType ? Out::TypedPresent : Out::DriverFrame);
    }
    if (!g_companionPid) return;
    for (const auto& event : events)
        if (event && event->ProcessId == g_companionPid && !event->IsLost && !event->PresentFailed)
            add(event->PresentStartTime, event->SwapChainAddress, core::FrameGenEventKind::OtherPresent);
}

std::wstring RuntimeName(Runtime runtime) {
    switch (runtime) {
    case Runtime::DXGI: return L"DXGI";
    case Runtime::D3D9: return L"Direct3D 9";
    default: return L"Other / Vulkan / OpenGL";
    }
}

std::wstring ModeName(PresentMode mode) {
    switch (mode) {
    case PresentMode::Hardware_Legacy_Flip: return L"Hardware: Legacy Flip";
    case PresentMode::Hardware_Legacy_Copy_To_Front_Buffer: return L"Hardware: Legacy Copy to front buffer";
    case PresentMode::Hardware_Independent_Flip: return L"Hardware: Independent Flip";
    case PresentMode::Composed_Flip: return L"Composed: Flip";
    case PresentMode::Composed_Copy_GPU_GDI: return L"Composed: Copy with GPU GDI";
    case PresentMode::Composed_Copy_CPU_GDI: return L"Composed: Copy with CPU GDI";
    case PresentMode::Hardware_Composed_Independent_Flip: return L"Hardware Composed: Independent Flip";
    default: return {};
    }
}

void ConsumeLatestLocked() {
    if (!g_consumer || !g_targetPid) return;
    // Process starts/stops and the game's DLL loads, kept for the overlay check.
    std::vector<ProcessEvent> processEvents;
    g_consumer->DequeueProcessEvents(processEvents);
    for (const auto& e : processEvents) {
        if (g_systemEvents.size() >= kMaxSystemEvents) g_systemEvents.erase(g_systemEvents.begin(), g_systemEvents.begin() + kMaxSystemEvents / 2);
        using Type = EtwSystemEvent::Type;
        g_systemEvents.push_back({e.IsImageLoad ? Type::ImageLoad : e.IsStartEvent ? Type::ProcessStart : Type::ProcessStop,
                                  e.ProcessId, e.ImageFileName});
    }
    std::vector<std::shared_ptr<PresentEvent>> events;
    g_consumer->DequeuePresentEvents(events);
    ConsumeFramesLocked(events);
    ConsumeFrameGenLocked(events);
    std::map<PresentMode, size_t> modes, ownModes;
    std::map<Runtime, size_t> runtimes;
    const uint64_t ownChain = g_ownChain.load(std::memory_order_relaxed);
    std::shared_ptr<PresentEvent> newest;
    bool allowsTearing = false;
    for (const auto& event : events) {
        if (!event || event->ProcessId != g_targetPid || event->PresentMode == PresentMode::Unknown) continue;
        if (ownChain && event->SwapChainAddress == ownChain) { ++ownModes[event->PresentMode]; continue; }
        ++modes[event->PresentMode];
        ++runtimes[event->Runtime];
        allowsTearing = allowsTearing || event->SupportsTearing;
        if (!newest || event->PresentStartTime > newest->PresentStartTime) newest = event;
    }
    if (!ownModes.empty())
        g_latest.ownModel = ModeName(std::max_element(ownModes.begin(), ownModes.end(), [](const auto& a, const auto& b) { return a.second < b.second; })->first);
    else if (!ownChain) g_latest.ownModel.clear();
    if (!newest || modes.empty()) return;
    const auto mode = std::max_element(modes.begin(), modes.end(), [](const auto& a, const auto& b) { return a.second < b.second; })->first;
    const auto runtime = std::max_element(runtimes.begin(), runtimes.end(), [](const auto& a, const auto& b) { return a.second < b.second; })->first;
    g_latest.presentationModel = ModeName(mode);
    g_latest.runtime = RuntimeName(runtime);
    g_latest.mpoActive = mode == PresentMode::Hardware_Composed_Independent_Flip;
    g_latest.mpoReported = true;
    g_latest.allowsTearing = allowsTearing;
    if (newest->DestWidth > 0 && newest->DestHeight > 0) {
        g_latest.presentWidth = static_cast<int>(newest->DestWidth);
        g_latest.presentHeight = static_cast<int>(newest->DestHeight);
        g_latest.presentMeasured = true;
    }
    g_lastFrame = std::chrono::steady_clock::now();
}

// The session runs only while there is a game to watch: no game, no ETW events
// to process. StartPresentationEtw only allows it; a target starts it.
bool g_enabled = false;

bool StartSessionLocked() {
    if (g_session) return true;
    g_latest = {};
    ResetFrameStateLocked();
    g_lossCounter.Restart();
    g_latest.state = EtwCollectorState::Starting;
    g_consumer = std::make_unique<PMTraceConsumer>();
    g_consumer->mFilteredProcessIds = true;
    g_consumer->mTrackDisplay = true;
    // No GPU work tracking: nothing uses it, and its events (every GPU packet of
    // every process) were most of the session's cost.
    g_consumer->mTrackGPU = false;
    g_consumer->mTrackGPUVideo = false;
    // Input latency (opt-in): Windows' raw input reads and the game's input
    // retrieval (input and click to photon). Off, these providers aren't enabled at all.
    g_consumer->mTrackInput = g_trackInput;
    // 1.38: the PCL markers are always on, so Flatline sees whether a game has
    // Reflex. Only Reflex games send them, and only a few per frame; the PC
    // latency reading itself still waits for input measuring (below).
    g_consumer->mTrackPcLatency = true;
    // 2.02: the numbers in those markers and the frame types some frame generation names, so real
    // and generated frames can be told apart. Nothing is sent in games without either.
    g_consumer->mCountAppFrames = true;
    // DLL loads in the game: overlays that load late (Discord, OBS, frame generation)
    // arrive as events, so nothing has to re-read the game's modules on a timer.
    g_consumer->mTrackImageLoads = true;
    if (g_targetPid) g_consumer->AddTrackedProcessForFiltering(g_targetPid);
    if (g_companionPid && g_companionPid != g_targetPid) g_consumer->AddTrackedProcessForFiltering(g_companionPid);
    g_session = std::make_unique<PMTraceSession>();
    g_session->mPMConsumer = g_consumer.get();
    ULONG status = g_session->Start(nullptr, kSessionName);
    if (status == ERROR_ALREADY_EXISTS) {
        StopNamedTraceSession(kSessionName);
        status = g_session->Start(nullptr, kSessionName);
    }
    if (status != ERROR_SUCCESS) {
        g_latest.errorCode = status;
        g_latest.state = status == ERROR_ACCESS_DENIED ? EtwCollectorState::AccessDenied : EtwCollectorState::Failed;
        g_session.reset();
        g_consumer.reset();
        return false;
    }
    const TRACEHANDLE handle = g_session->mTraceHandle;
    g_traceThread = std::thread([handle] {
        TRACEHANDLE handles[] = {handle};
        ProcessTrace(handles, 1, nullptr, nullptr);
        g_finishedTraceCpu += ThreadCpu(GetCurrentThread());
    });
    g_latest.state = EtwCollectorState::Running;
    return true;
}

// Stops the session; called without the lock held (it waits for the trace thread).
void StopSession() {
    {
        std::lock_guard lock(g_mutex);
        if (g_session) g_session->Stop();
    }
    if (g_traceThread.joinable()) g_traceThread.join();
    std::lock_guard lock(g_mutex);
    g_session.reset();
    g_consumer.reset();
    const auto state = g_latest.state;
    const auto error = g_latest.errorCode;
    g_latest = {};
    if (state == EtwCollectorState::AccessDenied || state == EtwCollectorState::Failed) { g_latest.state = state; g_latest.errorCode = error; }
    ResetFrameStateLocked();
}

} // namespace

bool StartPresentationEtw() {
    std::lock_guard lock(g_mutex);
    g_enabled = true;
    if (g_targetPid) return StartSessionLocked();
    return true;
}

void StopPresentationEtw() {
    {
        std::lock_guard lock(g_mutex);
        g_enabled = false;
    }
    StopSession();
    std::lock_guard lock(g_mutex);
    g_targetPid = 0;
}

// The target and the companion share PresentMon's one list of processes, so what the other still needs stays on it.
void ReplaceTrackedLocked(DWORD& tracked, DWORD processId, DWORD other) {
    if (g_consumer && tracked && tracked != other) g_consumer->RemoveTrackedProcessForFiltering(tracked);
    tracked = processId;
    if (g_consumer && tracked && tracked != other) g_consumer->AddTrackedProcessForFiltering(tracked);
}

void SetPresentationEtwTarget(DWORD processId) {
    bool stop = false;
    {
        std::lock_guard lock(g_mutex);
        if (processId == g_targetPid) return;
        ReplaceTrackedLocked(g_targetPid, processId, g_companionPid);
        const auto state = g_latest.state;
        const auto error = g_latest.errorCode;
        g_latest = {};
        g_latest.state = state;
        g_latest.errorCode = error;
        g_lastFrame = {};
        g_reflexMarkers = false;
        ResetFrameStateLocked();
        ReadLossLocked();   // Not returned: what was dropped until now belongs to the last game.
        if (g_targetPid && g_enabled && !g_session) StartSessionLocked();
        stop = !g_targetPid && g_session;
    }
    if (stop) StopSession();
}

EtwPresentationValues ReadPresentationEtw() {
    std::lock_guard lock(g_mutex);
    ConsumeLatestLocked();
    auto result = g_latest;
    result.fresh = result.state == EtwCollectorState::Running && g_lastFrame != std::chrono::steady_clock::time_point{} &&
        std::chrono::steady_clock::now() - g_lastFrame <= std::chrono::seconds(3);
    if (!result.fresh) {
        result.runtime.clear();
        result.presentationModel.clear();
        result.presentMeasured = false;
        result.mpoReported = false;
        result.ownModel.clear();
    }
    return result;
}

void SetPresentationEtwOwnChain(uint64_t swapChain) {
    g_ownChain.store(swapChain, std::memory_order_relaxed);
}

void SetPresentationEtwCompanion(DWORD processId) {
    std::lock_guard lock(g_mutex);
    if (processId == g_companionPid) return;
    ReplaceTrackedLocked(g_companionPid, processId, g_targetPid);
}

// ETW hands events to the consumer when a buffer fills or once a second. Asking
// for a flush on every analyzer tick delivers each frame within one tick instead.
void FlushSessionLocked() {
    if (!g_session || !g_session->mSessionHandle) return;
    struct Properties : EVENT_TRACE_PROPERTIES { wchar_t name[MAX_PATH]; } properties{};
    properties.Wnode.BufferSize = sizeof(properties);
    properties.LoggerNameOffset = offsetof(Properties, name);
    ControlTraceW(g_session->mSessionHandle, nullptr, &properties, EVENT_TRACE_CONTROL_FLUSH);
}

uint64_t PresentationEtwCpuTime() {
    std::lock_guard lock(g_mutex);
    return g_finishedTraceCpu + (g_traceThread.joinable() ? ThreadCpu(g_traceThread.native_handle()) : 0);
}

EtwFrameBatch TakePresentationFrames() {
    std::lock_guard lock(g_mutex);
    ConsumeLatestLocked();
    FlushSessionLocked();
    EtwFrameBatch batch;
    batch.processId = g_targetPid;
    if (g_session) batch.qpcFrequency = static_cast<uint64_t>(g_session->mTimestampFrequency.QuadPart);
    batch.frames.swap(g_pendingFrames);
    batch.latency.swap(g_pendingLatency);
    batch.frameGen.swap(g_pendingFrameGen);
    batch.reflexMarkers = g_reflexMarkers;
    if (std::chrono::steady_clock::now() - g_lossRead >= std::chrono::seconds(1)) batch.loss = ReadLossLocked();
    return batch;
}

void SetPresentationEtwInputTracking(bool on) {
    bool restart = false;
    {
        std::lock_guard lock(g_mutex);
        if (g_trackInput == on) return;
        g_trackInput = on;
        restart = g_session != nullptr;
    }
    if (!restart) return;
    // The providers are chosen when the session starts: stop it and start it again.
    StopSession();
    std::lock_guard lock(g_mutex);
    if (g_enabled && g_targetPid && !g_session) StartSessionLocked();
}

bool PresentationEtwInputTracking() {
    std::lock_guard lock(g_mutex);
    return g_trackInput;
}

std::vector<EtwSystemEvent> TakePresentationSystemEvents() {
    std::lock_guard lock(g_mutex);
    ConsumeLatestLocked();
    std::vector<EtwSystemEvent> events;
    events.swap(g_systemEvents);
    return events;
}

} // namespace spikebuster
