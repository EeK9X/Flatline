// FlatlinePacer.dll: motion clarity's shared frame loop (see motion_loop.h).
//
// Per game frame (all modes but Pulsar):
//   1. The game's finished frame is copied into a ring of three images (frames
//      c, c-1, c-2), unless the mode is plain black frames, which leaves the
//      game's frame untouched and only clears the added refreshes.
//   2. For each refresh the schedule gives the frame (core::SubframeSchedule),
//      the Target draws that refresh into the swap chain image and presents it
//      with V-SYNC. The first refresh is the game's own present call.
//   3. The game is let go at an even rate just above refresh / ratio, so its
//      clock advances evenly; the V-SYNC queue does the exact timing.
// Pulsar mode presents the game's frame, then one black refresh, and holds the
// black until the next lit refresh, which comes after a steady period (two
// refreshes while the game keeps up; with G-SYNC longer when it can't, see
// core::PulsarCadence): on an OLED, uneven frame times would flicker.
//
// If the game can't keep up (a refresh would repeat, which flickers), motion
// clarity pauses (core::MotionPauseGuard: loading stalls don't count, Pulsar
// only on a sustained drop below 50 fps) until the game holds the rate again
// for 3 seconds, longer when it keeps falling behind. While paused, an SDR
// game is shown at the same average brightness as with motion clarity, so only
// the sharpness changes, not the brightness (1.31). State is touched only from
// the presenting thread.

#include "pacer/motion_loop.h"

#include <dxgi1_6.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cwchar>
#include <iterator>

#include "core/hdr_fix.h"
#include "core/motion.h"

namespace flatline::motion {
namespace {

namespace core = spikebuster::core;

Host g_host;

template <class T> void SafeRelease(T*& p) { if (p) { p->Release(); p = nullptr; } }

// ---------------------------------------------------------------------------
// Self-test captures (Flatline.exe --motion-selftest only): the environment
// variable FLATLINE_MOTION_CAPTURE=<folder>|<frames> makes the DLL save each
// refresh of the first frames as a small BMP. Never set in games.
// ---------------------------------------------------------------------------

struct CaptureConfig {
    wchar_t folder[MAX_PATH]{};
    int frames = 0;
    int skip = 30;         // Let the pipeline settle first.
    int taken = 0;
};

CaptureConfig* Capture() {
    static CaptureConfig config;
    static bool read = false;
    if (!read) {
        read = true;
        wchar_t value[MAX_PATH + 16]{};
        if (GetEnvironmentVariableW(L"FLATLINE_MOTION_CAPTURE", value, static_cast<DWORD>(std::size(value)))) {
            if (wchar_t* bar = wcschr(value, L'|')) {
                *bar = 0;
                config.frames = _wtoi(bar + 1);
                wcsncpy_s(config.folder, value, _TRUNCATE);
            }
        }
    }
    return config.frames > 0 ? &config : nullptr;
}

void CapturePath(wchar_t* path, size_t size, const CaptureConfig& c, int frame, int refresh) {
    swprintf(path, size, L"%ls\\frame%02d-refresh%d.bmp", c.folder, frame, refresh);
}

// ---------------------------------------------------------------------------
// Frame loop state
// ---------------------------------------------------------------------------

struct Run {
    void* key = nullptr;
    bool failed = false;           // The Target couldn't draw: pass frames through
    uint32_t failedSequence = 0;   // until the settings change (then try again).
    HMONITOR monitor = nullptr;
    double refreshHz = 0;
    uint32_t sequence = 0;
    bool replan = true;            // Settings or the display changed: plan the schedule again.
    core::MotionMode mode = core::MotionMode::Off;
    double ratio = 2.0;
    core::SubframeSchedule schedule;
    int64_t frames = 0;            // Game frames since the last reset.
    int slotOfFrame[3]{0, 1, 2};   // Ring slot of frames c, c-1, c-2.
    int64_t lastArrival = 0;
    int64_t lastRelease = 0;
    core::PulsarCadence pulsar;    // Pulsar: the steady time between lit refreshes.
    int64_t pulsarDue = 0;         // Pulsar: when the last lit refresh was presented.
    int64_t waitTicks = 0;         // Pulsar: Flatline's own waits in the last frame,
    int64_t releaseWaitTicks = 0;  // and the part before letting the game go.
    core::MotionPauseGuard guard;  // When to pause because the game fell behind.
    double pausedGain = 1.0;       // While paused: brightness to show the game at (SDR),
    bool pausedHdr = false;        // from the last frame shown with motion clarity.
    bool pausedCanDraw = false;
    int64_t monitorCheckAt = 0;
    int captureGrace = 0;
    core::AblSmoother abl;         // 1.33 bright-scene guard (HDR): ceiling or Pulsar dimming,
    double ablTarget = 1.0;        // and the latest measured target for it.
    bool ablHave = false;
    core::MotionQueueDepth queue;  // 1.33: how short the present queue can be.
};

Run g_run;

void WriteState(core::MotionState state, int32_t error = 0) {
    auto* b = g_host.block;
    if (!b) return;
    b->motionState = static_cast<int32_t>(state);
    if (state == core::MotionState::Failed || (state == core::MotionState::Unsupported && error)) b->motionError = error;
}

// 1.42 fixes for HDR games: their part of the shader's parameters (the app's
// values from the block; light as a fraction of the display's peak).
void FillHdrFix(Params& params, const Target& t) {
    auto* b = g_host.block;
    if (!b || !b->hdrFixOn || t.encoding == 0) return;
    const double peak = t.peakNits > 0 ? t.peakNits : 800.0;
    params.hdrFix = 1.0f;
    params.fixBlack = b->hdrFixBlack ? 1.0f : 0.0f;
    params.fixWhite = static_cast<float>(std::clamp(b->hdrFixWhiteNits, 80, 1000) / peak);
    const double gain = std::clamp(b->hdrFixBrightnessPct, 50, 200) / 100.0;
    params.fixGain = static_cast<float>(gain);
    // -1: fit under the display's own peak; 0: no fitting.
    const double target = b->hdrFixTargetNits < 0 ? peak : b->hdrFixTargetNits >= 100 ? std::min(b->hdrFixTargetNits, 10000) : 0.0;
    // 1.50: the curve starts at the game's own peak (times the brightness); a game
    // that already fits the target is left as it is (no curve at all).
    const double source = core::HdrFixSourceNits(b->hdrFixGamePeakNits, gain);
    params.fixTarget = core::HdrFixNeedsFit(source, target) ? static_cast<float>(target / peak) : 0.0f;
    params.peakNits = static_cast<float>(peak);
    if (params.fixTarget > 0) {
        const double sourcePq = core::PqFromNits(source);
        const double maxLum = core::PqFromNits(target) / sourcePq;
        params.fixSourcePq = static_cast<float>(sourcePq);
        params.fixMaxLum = static_cast<float>(maxLum);
        params.fixKnee = static_cast<float>(std::max(0.0, 1.5 * maxLum - 0.5));
    }
}

void WriteStart(int64_t qpc) {
    auto* b = g_host.block;
    if (!b) return;
    const uint32_t n = b->motionStartCount;
    b->motionStartQpc[n % core::kMotionStartRing] = qpc;
    MemoryBarrier();
    b->motionStartCount = n + 1;
}

// The display can change (window moved, refresh changed): check now and then, cheaply.
void CheckDisplay(HWND window) {
    const int64_t now = Qpc();
    if (now < g_run.monitorCheckAt) return;
    g_run.monitorCheckAt = now + g_host.qpcFrequency;
    HMONITOR monitor = MonitorFromWindow(window, MONITOR_DEFAULTTONEAREST);
    if (monitor != g_run.monitor || g_run.refreshHz <= 0) {
        g_run.monitor = monitor;
        const double refresh = RefreshForWindow(window);
        if (std::fabs(refresh - g_run.refreshHz) > 0.01) { g_run.refreshHz = refresh; g_run.replan = true; }
    }
}

} // namespace

void Init(const Host& host) { g_host = host; }
const Host& HostInfo() { return g_host; }

int64_t Qpc() {
    LARGE_INTEGER value{};
    QueryPerformanceCounter(&value);
    return value.QuadPart;
}

bool Enabled() {
    auto* b = g_host.block;
    return b && b->motionMode != static_cast<int32_t>(core::MotionMode::Off);
}

bool HdrFixWanted() {
    auto* b = g_host.block;
    return b && b->hdrFixOn != 0;
}

void WriteHdrFixState(int32_t state) {
    if (g_host.block && g_host.block->hdrFixState != state) g_host.block->hdrFixState = state;
}

GradeResult GradeFrame(Target& t) {
    if (!HdrFixWanted()) return GradeResult::None;
    t.ringSlots = 1;   // One copy of the game's frame is all the fixes read.
    if (!t.Begin(0)) {
        t.EndFrame();
        WriteHdrFixState(t.errorUnsupported ? spikebuster::core::kHdrFixUnsupported : spikebuster::core::kHdrFixFailed);
        return GradeResult::None;
    }
    if (t.encoding == 0) {   // The game sends SDR: nothing to fix.
        t.EndFrame();
        WriteHdrFixState(spikebuster::core::kHdrFixWaitingForHdr);
        return GradeResult::None;
    }
    if (!t.CanDraw()) {
        t.EndFrame();
        WriteHdrFixState(spikebuster::core::kHdrFixUnsupported);
        return GradeResult::None;
    }
    t.CopyFrame(0);
    Params params{};
    params.ratio = 1.0f;
    params.gain = 1.0f;
    params.gamma = 2.2f;
    params.encoding = static_cast<float>(t.encoding);
    const double peak = t.peakNits > 0 ? t.peakNits : 800.0;
    params.peakScale = static_cast<float>(t.encoding == 1 ? 80.0 / peak : 10000.0 / peak);
    params.splitX = g_host.block->hdrFixCompare ? static_cast<float>(t.width / 2) : -1e9f;
    params.srgbView = t.srgbView ? 1.0f : 0.0f;
    params.boost = 1.0f;
    params.gradeOnly = 1.0f;
    FillHdrFix(params, t);
    const int slots[3]{0, 0, 0};
    t.Draw(params, slots);
    WriteHdrFixState(spikebuster::core::kHdrFixRunning);
    if (t.GradePresentsItself()) {
        // Vulkan: the drawing is submitted with the present that shows it.
        t.Present(0);
        t.EndFrame();
        return GradeResult::Presented;
    }
    t.EndFrame();
    return GradeResult::Drawn;
}

bool GamePacing() {
    auto* b = g_host.block;
    if (!b || b->motionMode == static_cast<int32_t>(core::MotionMode::Off)) return true;
    return b->motionState != static_cast<int32_t>(core::MotionState::Running);
}

void NoteUnsupported(uint32_t api, int32_t error) {
    if (!Enabled() || (g_run.key && !g_run.failed)) return;
    WriteState(core::MotionState::Unsupported, error);
    if (g_host.block) g_host.block->motionApi = api;
}

bool Failed(void* key) {
    if (g_run.key != key || !g_run.failed) return false;
    if (g_host.block && g_host.block->motionSequence != g_run.failedSequence) { g_run.failed = false; return false; }
    return true;
}

void Fail(void* key, uint32_t api, int32_t error, bool unsupported) {
    if (g_run.key != key) { g_run = Run{}; g_run.key = key; }
    g_run.failed = true;
    g_run.failedSequence = g_host.block ? g_host.block->motionSequence : 0;
    if (g_host.block) g_host.block->motionApi = api;
    WriteState(unsupported ? core::MotionState::Unsupported : core::MotionState::Failed, error);
}

void Reset() {
    const bool had = g_run.key != nullptr;
    g_run = Run{};
    if (had) WriteState(core::MotionState::Off);
}

void* ActiveKey() { return g_run.failed ? nullptr : g_run.key; }

// 1.33: the refreshes Flatline presents and its waits run at a higher thread
// priority than the game's own work, then the game's priority comes back. A
// late refresh flickers, a late game frame only stutters (Blur Busters' advice
// to BFI Presenter: the strobe first, then the driver, then the game).
class PriorityBoost {
public:
    PriorityBoost() : m_thread(GetCurrentThread()), m_old(GetThreadPriority(m_thread)) {
        if (m_old != THREAD_PRIORITY_ERROR_RETURN && m_old < THREAD_PRIORITY_HIGHEST) m_raised = SetThreadPriority(m_thread, THREAD_PRIORITY_HIGHEST) != FALSE;
    }
    ~PriorityBoost() { if (m_raised) SetThreadPriority(m_thread, m_old); }
    PriorityBoost(const PriorityBoost&) = delete;
    PriorityBoost& operator=(const PriorityBoost&) = delete;
private:
    HANDLE m_thread;
    int m_old;
    bool m_raised = false;
};

bool RunFrame(void* key, Target& t) {
    auto* b = g_host.block;
    if (!b) return false;
    const auto mode = static_cast<core::MotionMode>(b->motionMode);
    if (mode == core::MotionMode::Off) return false;
    const PriorityBoost priority;
    if (g_run.key != key) { g_run = Run{}; g_run.key = key; }
    if (Failed(key)) return false;
    const int64_t arrival = Qpc();
    b->motionApi = t.api;
    if (t.window) CheckDisplay(t.window);

    // Settings and the schedule.
    const uint32_t sequence = b->motionSequence;
    const double refresh = g_run.refreshHz > 0 ? g_run.refreshHz : 144.0;
    if (g_run.replan || sequence != g_run.sequence || mode != g_run.mode) {
        g_run.replan = false;
        g_run.sequence = sequence;
        g_run.mode = mode;
        const double content = b->motionContentMilliHz > 0 ? b->motionContentMilliHz / 1000.0 : refresh / 2.0;
        g_run.ratio = mode == core::MotionMode::Pulsar ? 2.0 : core::MotionRatio(refresh, content, mode == core::MotionMode::BlackFrames);
        g_run.schedule.Reset(g_run.ratio);
        g_run.frames = 0;
        g_run.guard.Reset(static_cast<double>(g_host.qpcFrequency));
        g_run.lastRelease = 0;
        g_run.pulsarDue = 0;
        g_run.abl.Reset();
        g_run.ablTarget = 1.0;
        g_run.ablHave = false;
        g_run.queue.Reset();
        b->motionRatioMilli = static_cast<int32_t>(std::lround(g_run.ratio * 1000.0));
        b->motionRefreshMilliHz = static_cast<int32_t>(std::lround(refresh * 1000.0));
    }
    const double ratio = g_run.ratio;
    const int64_t freq = g_host.qpcFrequency;
    const double periodTicks = static_cast<double>(freq) * ratio / refresh;   // One game frame at the planned rate.
    const bool pulsar = mode == core::MotionMode::Pulsar;
    if (pulsar && (g_run.pulsar.twoRefreshes != periodTicks || g_run.frames == 0)) {
        g_run.pulsar.Reset(periodTicks, static_cast<double>(freq));
        g_run.pulsarDue = 0;
    }

    // Late frames and the pause: in fixed-rate modes a frame that arrives half a
    // period late made the TV repeat a refresh (a flash); Pulsar flickers at the
    // game's rate, so it pauses only when the game stays below 50 fps.
    const double interval = g_run.lastArrival ? static_cast<double>(arrival - g_run.lastArrival) : 0;
    g_run.lastArrival = arrival;
    const bool fixedRate = !pulsar;
    const double lateTicks = fixedRate ? periodTicks * 1.5 : static_cast<double>(freq) / 50.0;
    const double keepTicks = fixedRate ? periodTicks * 1.1 : static_cast<double>(freq) / 55.0;
    // Self-test captures read back from the GPU and stall a few frames: not the game's fault.
    if (const CaptureConfig* cap = Capture(); cap && cap->taken < cap->frames) g_run.captureGrace = 3;
    else if (g_run.captureGrace > 0) --g_run.captureGrace;
    bool lateNow = false;
    if (g_run.guard.paused || (g_run.frames > 30 && g_run.captureGrace == 0)) {
        const uint64_t lateBefore = g_run.guard.late;
        const auto change = g_run.guard.Update(static_cast<double>(arrival), interval, lateTicks, keepTicks, pulsar);
        lateNow = g_run.guard.late != lateBefore;
        if (lateNow) b->motionLate = b->motionLate + 1;
        if (change == core::MotionPauseGuard::Change::Paused) b->motionPauses = b->motionPauses + 1;
        if (change == core::MotionPauseGuard::Change::Resumed) {
            g_run.schedule.Reset(ratio);
            g_run.frames = 0;
            g_run.lastRelease = 0;
            g_run.pulsarDue = 0;
        }
    }
    // The shorter queue learns how long the game takes and backs off after late frames.
    if (fixedRate && g_run.frames > 2 && g_run.captureGrace == 0) {
        const double work = g_run.lastRelease && arrival > g_run.lastRelease ? static_cast<double>(arrival - g_run.lastRelease) : 0;
        g_run.queue.Update(work, lateNow, static_cast<double>(arrival), static_cast<double>(freq));
    }
    if (g_run.guard.paused) {
        b->motionAblBudgetNits = 0;
        b->motionAblLimitNits = 0;
        g_run.waitTicks = 0;
        g_run.releaseWaitTicks = 0;
        WriteState(core::MotionState::Paused);
        // SDR: the game at the brightness it had with motion clarity (one refresh
        // per frame, dimmed), so pausing doesn't make the picture jump brighter.
        // The format and shader support are known from the frames before the pause.
        const bool dim = !g_run.pausedHdr && g_run.pausedCanDraw && g_run.pausedGain < 0.995 && !b->motionCompare;
        if (dim) {
            t.ringSlots = 3;
            if (!t.Begin(0)) { t.EndFrame(); WriteStart(Qpc()); return false; }   // The game presents its frame as usual.
            const int slot = g_run.slotOfFrame[0];
            t.CopyFrame(slot);
            const int slots[3]{slot, slot, slot};
            Params params{};
            params.ratio = 1.0f;
            params.gain = static_cast<float>(g_run.pausedGain);
            params.gamma = static_cast<float>(b->motionGammaMilli >= 1500 && b->motionGammaMilli <= 3000 ? b->motionGammaMilli / 1000.0 : 2.2);
            params.peakScale = 1.0f;
            params.splitX = 1e9f;   // Every pixel takes the shader's "game as it is, same average brightness" path.
            params.srgbView = t.srgbView ? 1.0f : 0.0f;
            params.boost = 1.0f;
            t.Draw(params, slots);
            WriteStart(Qpc());
            t.Present(0);
            t.EndFrame();
            return true;
        }
        // HDR: the fixes for HDR games stay on while motion clarity waits.
        const auto graded = g_run.pausedHdr && b->hdrFixOn ? GradeFrame(t) : GradeResult::None;
        WriteStart(Qpc());
        if (graded != GradeResult::Presented) t.PassThrough();
        return true;
    }

    // Pulsar: the frame clock follows the game (a frame that came late in a
    // capture's readback stall is not the game's fault).
    if (pulsar && g_run.frames > 2 && g_run.captureGrace == 0) {
        const double work = g_run.lastRelease && arrival > g_run.lastRelease ? static_cast<double>(arrival - g_run.lastRelease) : 0;
        const double lateBy = g_run.pulsarDue ? static_cast<double>(arrival - g_run.pulsarDue) - g_run.pulsar.period : 0;
        g_run.pulsar.Update(interval, lateBy, static_cast<double>(g_run.waitTicks), static_cast<double>(g_run.releaseWaitTicks), work);
        // Refreshes per game frame now (Flatline shows the frame rate it gives).
        b->motionRatioMilli = static_cast<int32_t>(std::lround(std::max(2.0, g_run.pulsar.period * refresh / static_cast<double>(freq)) * 1000.0));
    }
    g_run.waitTicks = 0;
    g_run.releaseWaitTicks = 0;

    t.ringSlots = 3;
    if (!t.Begin(0)) {
        t.EndFrame();
        g_run.failed = true;
        g_run.failedSequence = b->motionSequence;
        WriteState(t.errorUnsupported ? core::MotionState::Unsupported : core::MotionState::Failed, t.error);
        return false;
    }
    b->motionFormat = t.format;
    b->motionHdr = t.encoding ? 1 : 0;
    b->motionPeakNits = static_cast<int32_t>(t.peakNits);
    // 1.42: the fixes for HDR games join the motion shader (written below when it can't run).
    WriteHdrFixState(!b->hdrFixOn ? core::kHdrFixOff : t.encoding ? core::kHdrFixRunning : core::kHdrFixWaitingForHdr);

    // Refreshes for this frame.
    double windowStart = 0;
    const int count = fixedRate ? g_run.schedule.NextFrame(windowStart) : 2;
    const bool hdr = t.encoding != 0;
    // HDR: always full brightness (the lit refresh uses the display's headroom,
    // see core::MotionDefaultGain); the Brightness setting is for SDR.
    double gain = !hdr && b->motionGainMilli > 0 ? b->motionGainMilli / 1000.0 : core::MotionDefaultGain(mode, ratio, hdr);
    gain = std::clamp(gain, core::MotionMinGain(mode, ratio), core::kMotionMaxGain);
    const double gamma = b->motionGammaMilli >= 1500 && b->motionGammaMilli <= 3000 ? b->motionGammaMilli / 1000.0 : 2.2;
    const bool compare = b->motionCompare != 0;
    double boost = 1.0;
    double hold = 0.0;
    if (pulsar && g_run.pulsar.period > 0) {
        // The game runs below refresh / 2: keep the average brightness steady,
        // brighter lit refresh in HDR (headroom), a dim held refresh in SDR. The
        // period changes smoothly, so the brightness does too.
        const double frameMs = g_run.pulsar.period * 1000.0 / static_cast<double>(freq);
        if (hdr) boost = core::PulsarBoost(frameMs, refresh, 2.5);
        else hold = core::PulsarHold(frameMs, refresh, gain * ratio / 2.0);
    }
    // LCD image-retention guard (1.34): on an LCD, an even number of refreshes
    // per frame puts every lit refresh on the same drive voltage; the light moves
    // to the neighboring refresh now and then (core::LcdSaverPhase).
    double phase = 0;
    if (b->motionLcd && fixedRate && g_run.captureGrace == 0)
        phase = core::LcdSaverPhase(core::LcdSaverFor(ratio), static_cast<double>(arrival), static_cast<double>(freq));
    // Plain black frames leave the game's own frame as it is: no copy, no shader.
    const bool scan = mode == core::MotionMode::CrtBeam;
    // 1.42: an HDR frame with the fixes on needs the shader too.
    bool plain = !scan && !compare && gain <= 1.0 / ratio + 1e-4 && boost <= 1.0001 && hold <= 0.0 && phase < 1e-4 && !(hdr && b->hdrFixOn);
    // Black frames or Pulsar where the shader can't run: plain black frames still can.
    if (!plain && !scan && !compare && !t.CanDraw()) {
        gain = 1.0 / ratio;
        boost = 1.0;
        hold = 0.0;
        phase = 0.0;   // The guard needs the shader too.
        plain = true;
    }
    b->motionLcdPhaseMilli = static_cast<int32_t>(std::lround(phase * 1000.0));
    g_run.pausedGain = gain;
    g_run.pausedHdr = hdr;
    g_run.pausedCanDraw = t.CanDraw();
    if (!plain && !g_run.pausedCanDraw) {
        t.EndFrame();
        g_run.failed = true;
        g_run.failedSequence = b->motionSequence;
        WriteState(core::MotionState::Unsupported, t.error);
        return false;
    }

    // Ring: this frame takes the oldest slot.
    if (!plain) {
        const int slot = g_run.slotOfFrame[2];
        g_run.slotOfFrame[2] = g_run.slotOfFrame[1];
        g_run.slotOfFrame[1] = g_run.slotOfFrame[0];
        g_run.slotOfFrame[0] = slot;
        t.CopyFrame(slot);
        if (g_run.frames == 0) { t.CopyFrame(g_run.slotOfFrame[1]); t.CopyFrame(g_run.slotOfFrame[2]); }
    }
    Params params{};
    params.ratio = static_cast<float>(ratio);
    params.gain = static_cast<float>(gain);
    params.gamma = static_cast<float>(gamma);
    params.encoding = static_cast<float>(t.encoding);
    const double peak = t.peakNits > 0 ? t.peakNits : 800.0;
    params.peakScale = static_cast<float>(t.encoding == 1 ? 80.0 / peak : t.encoding == 2 ? 10000.0 / peak : 1.0);
    params.splitX = compare ? static_cast<float>(t.width / 2) : -1e9f;   // Split screen: the left half shows the game as it is.
    // 1.49: CRT beam's scan (rolling or global refresh) and colors kept together.
    const int shaderScan = core::MotionShaderScan(mode, scan ? core::CrtScanFromInt(b->motionCrtScan) : core::CrtScan::Rolling);
    params.scan = static_cast<float>(shaderScan);
    b->motionShaderScan = shaderScan;
    params.srgbView = t.srgbView ? 1.0f : 0.0f;
    params.boost = static_cast<float>(boost);
    params.hold = static_cast<float>(hold);
    params.ceiling = 1.0f;
    params.phase = static_cast<float>(phase);
    FillHdrFix(params, t);

    // Bright-scene guard (1.33, HDR black frames and Pulsar-style): keeps the lit
    // refresh within the display's full-screen brightness, so an OLED's ABL
    // doesn't dim it. The measurement of this frame is read a few frames later;
    // the smoother moves the limit gently either way.
    int32_t ablBudget = 0, ablLimit = 0;
    // 1.49: CRT beam's global refresh lights the whole screen at once, as black
    // frames do, so it gets the same guard (a rolling scan spreads its light).
    const bool globalScan = scan && !(shaderScan & core::kShaderScanRolling);
    if (hdr && !plain && ((!scan && (mode == core::MotionMode::BlackFrames || pulsar)) || globalScan)) {
        const double budget = core::AblBudgetNits(t.fullFrameNits, peak);
        float bins[2 * core::kAblBins]{};
        if (t.Measure(params, g_run.slotOfFrame[0], bins)) {
            const double light = ratio * gain * boost;
            g_run.ablTarget = pulsar ? core::AblTargetScale(bins, peak, budget, light) : core::AblTargetCeiling(bins, peak, budget, light);
            g_run.ablHave = true;
            b->motionAblReads = b->motionAblReads + 1;
        }
        if (g_run.ablHave) {
            ablBudget = static_cast<int32_t>(std::lround(budget));
            const double v = g_run.abl.Update(g_run.ablTarget);
            if (pulsar) params.boost = static_cast<float>(boost * v);   // Dimmed: Pulsar's held refresh must stay dark.
            else params.ceiling = static_cast<float>(v);               // Spilled into the next refresh: brightness kept.
            if (v < 0.999) ablLimit = static_cast<int32_t>(std::lround(v * peak));
        }
    } else {
        g_run.abl.Reset();
        g_run.ablHave = false;
    }
    b->motionAblBudgetNits = ablBudget;
    b->motionAblLimitNits = ablLimit;

    CaptureConfig* capture = Capture();
    int presented = 0;
    for (int i = 0; i < count; ++i) {
        if (i > 0 && !t.Begin(i)) break;
        params.windowStart = static_cast<float>(windowStart + i);
        if (plain) { if (i > 0) t.Clear(); }
        else t.Draw(params, g_run.slotOfFrame);
        // The path stays valid until Present (some Targets save the image there).
        wchar_t path[MAX_PATH + 64]{};
        if (capture && capture->skip <= 0 && capture->taken < capture->frames) {
            CapturePath(path, std::size(path), *capture, capture->taken, i);
            t.CaptureRefresh(path);
        }
        if (i == 0 && pulsar) {
            // The lit refresh comes one period after the last (late: now, and the clock starts from here).
            const int64_t now = Qpc();
            const auto step = static_cast<int64_t>(g_run.pulsar.period);
            int64_t due = g_run.pulsarDue ? g_run.pulsarDue + step : now;
            if (due <= now || due > now + 2 * step) due = now;
            else if (g_host.waitUntil) { g_host.waitUntil(due); g_run.waitTicks += due - now; }
            g_run.pulsarDue = due;
        }
        if (i == 0) WriteStart(Qpc());
        const bool more = t.Present(i);
        ++presented;
        if (!more) break;
    }
    t.EndFrame();
    if (capture) { if (capture->skip > 0) --capture->skip; else if (capture->taken < capture->frames) ++capture->taken; }
    ++g_run.frames;
    b->motionFrames = b->motionFrames + 1;
    b->motionSubframes = b->motionSubframes + static_cast<uint64_t>(presented);
    WriteState(core::MotionState::Running);

    // Pulsar: let the game go in time for its next lit refresh, with room for
    // its longest recent frame (its frame then waits for the refresh above).
    if (pulsar) {
        const int64_t now = Qpc();
        const auto step = static_cast<int64_t>(g_run.pulsar.period);
        const int64_t release = g_run.pulsarDue + step - static_cast<int64_t>(g_run.pulsar.Lead());
        g_run.lastRelease = now;
        if (g_host.waitUntil && release > now && release < now + 2 * step) {
            g_host.waitUntil(release);
            g_run.waitTicks += release - now;
            g_run.releaseWaitTicks = release - now;
            g_run.lastRelease = release;
        }
        return true;
    }
    // Let the game go at an even pace just above the planned rate; V-SYNC sets the exact time.
    if (g_host.waitUntil) {
        const int64_t step = static_cast<int64_t>(periodTicks * 0.997);
        int64_t deadline = g_run.lastRelease ? g_run.lastRelease + step : 0;
        const int64_t now = Qpc();
        if (deadline < now || deadline > now + 2 * step) deadline = now;
        // 1.33: hold the game until the queue is down to this frame's refreshes
        // (plus room for its frame time), so its next frame is drawn later and
        // shown sooner. Swap chains that give no timing keep the old pacing.
        int64_t shown = 0;
        int queued = 0;
        int32_t keep = 0;
        if (g_run.captureGrace == 0 && t.QueueTiming(shown, queued)) {
            const double refreshTicks = static_cast<double>(freq) / refresh;
            keep = g_run.queue.Keep(presented, refreshTicks, static_cast<double>(freq));
            const double at = g_run.queue.ReleaseAt(static_cast<double>(shown), queued, presented, refreshTicks,
                                                    static_cast<double>(now), periodTicks, static_cast<double>(freq));
            if (at > static_cast<double>(deadline)) deadline = static_cast<int64_t>(at);
        }
        b->motionQueueKeep = keep;
        if (deadline > now) g_host.waitUntil(deadline);
        g_run.lastRelease = deadline;
    }
    return true;
}

// Exact refresh rate of the display a window is on (QueryDisplayConfig gives
// the rational rate, 143.856 rather than 144). 0 when unknown.
double RefreshForWindow(HWND window) {
    HMONITOR monitor = MonitorFromWindow(window, MONITOR_DEFAULTTONEAREST);
    MONITORINFOEXW info{};
    info.cbSize = sizeof(info);
    if (!monitor || !GetMonitorInfoW(monitor, &info)) return 0;
    UINT32 pathCount = 0, modeCount = 0;
    if (GetDisplayConfigBufferSizes(QDC_ONLY_ACTIVE_PATHS, &pathCount, &modeCount) != ERROR_SUCCESS || !pathCount) return 0;
    DISPLAYCONFIG_PATH_INFO paths[16]{};
    DISPLAYCONFIG_MODE_INFO modes[32]{};
    pathCount = std::min<UINT32>(pathCount, 16);
    modeCount = std::min<UINT32>(modeCount, 32);
    if (QueryDisplayConfig(QDC_ONLY_ACTIVE_PATHS, &pathCount, paths, &modeCount, modes, nullptr) != ERROR_SUCCESS) return 0;
    for (UINT32 i = 0; i < pathCount; ++i) {
        DISPLAYCONFIG_SOURCE_DEVICE_NAME source{};
        source.header.type = DISPLAYCONFIG_DEVICE_INFO_GET_SOURCE_NAME;
        source.header.size = sizeof(source);
        source.header.adapterId = paths[i].sourceInfo.adapterId;
        source.header.id = paths[i].sourceInfo.id;
        if (DisplayConfigGetDeviceInfo(&source.header) != ERROR_SUCCESS) continue;
        if (_wcsicmp(source.viewGdiDeviceName, info.szDevice) != 0) continue;
        const auto rate = paths[i].targetInfo.refreshRate;
        if (rate.Denominator && rate.Numerator) return static_cast<double>(rate.Numerator) / static_cast<double>(rate.Denominator);
    }
    return 0;
}

IDXGIFactory1* NewDxgiFactory() {
    HMODULE dxgi = LoadLibraryW(L"dxgi.dll");
    if (!dxgi) return nullptr;
    using CreateFactoryFn = HRESULT(WINAPI*)(REFIID, void**);
    auto create = reinterpret_cast<CreateFactoryFn>(GetProcAddress(dxgi, "CreateDXGIFactory1"));
    IDXGIFactory1* factory = nullptr;
    if (!create || FAILED(create(__uuidof(IDXGIFactory1), reinterpret_cast<void**>(&factory)))) return nullptr;
    return factory;
}

// DXGI's description of the output that shows the window (dxgi.dll is loaded
// for this only when a game uses an HDR swap chain outside DXGI).
double PeakNitsForWindow(HWND window, bool* hdrOutput, double* fullFrameNits, IDXGIFactory1* given) {
    if (hdrOutput) *hdrOutput = false;
    if (fullFrameNits) *fullFrameNits = 0;
    HMONITOR monitor = MonitorFromWindow(window, MONITOR_DEFAULTTONEAREST);
    if (!monitor) return 0;
    IDXGIFactory1* factory = given ? given : NewDxgiFactory();
    if (!factory) return 0;
    double peak = 0;
    IDXGIAdapter1* adapter = nullptr;
    for (UINT a = 0; peak <= 0 && factory->EnumAdapters1(a, &adapter) != DXGI_ERROR_NOT_FOUND; ++a) {
        IDXGIOutput* output = nullptr;
        for (UINT o = 0; adapter->EnumOutputs(o, &output) != DXGI_ERROR_NOT_FOUND; ++o) {
            DXGI_OUTPUT_DESC desc{};
            IDXGIOutput6* output6 = nullptr;
            if (SUCCEEDED(output->GetDesc(&desc)) && desc.Monitor == monitor &&
                SUCCEEDED(output->QueryInterface(__uuidof(IDXGIOutput6), reinterpret_cast<void**>(&output6))) && output6) {
                DXGI_OUTPUT_DESC1 desc1{};
                if (SUCCEEDED(output6->GetDesc1(&desc1))) {
                    if (hdrOutput) *hdrOutput = desc1.ColorSpace == DXGI_COLOR_SPACE_RGB_FULL_G2084_NONE_P2020;
                    peak = desc1.MaxLuminance >= 200.0f ? desc1.MaxLuminance : 800.0;
                    if (fullFrameNits) *fullFrameNits = desc1.MaxFullFrameLuminance;
                }
            }
            SafeRelease(output6);
            SafeRelease(output);
            if (peak > 0) break;
        }
        SafeRelease(adapter);
    }
    if (!given) SafeRelease(factory);
    return peak;
}

// Writes rows of 8-bit BGRA or RGBA as a 24-bit BMP, every `step`-th pixel.
void WriteBmp(const wchar_t* path, const uint8_t* data, uint32_t pitch, uint32_t width, uint32_t height, bool bgra, bool bottomUp) {
    const UINT step = std::max<UINT>(1, (width + 479) / 480);
    const UINT w = width / step, h = height / step;
    const UINT rowBytes = (w * 3 + 3) & ~3u;
    BITMAPFILEHEADER file{};
    BITMAPINFOHEADER info{};
    file.bfType = 0x4D42;
    file.bfOffBits = sizeof(file) + sizeof(info);
    file.bfSize = file.bfOffBits + rowBytes * h;
    info.biSize = sizeof(info);
    info.biWidth = static_cast<LONG>(w);
    info.biHeight = static_cast<LONG>(h);
    info.biPlanes = 1;
    info.biBitCount = 24;
    HANDLE out = CreateFileW(path, GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (out == INVALID_HANDLE_VALUE) return;
    DWORD written = 0;
    WriteFile(out, &file, sizeof(file), &written, nullptr);
    WriteFile(out, &info, sizeof(info), &written, nullptr);
    uint8_t row[480 * 3 + 8]{};
    for (UINT y = 0; y < h; ++y) {
        // BMP rows go bottom to top; OpenGL's read-back already is.
        const UINT sourceRow = bottomUp ? y * step : (h - 1 - y) * step;
        const uint8_t* src = data + static_cast<size_t>(sourceRow) * pitch;
        for (UINT x = 0; x < w && x < 480; ++x) {
            const uint8_t* px = src + static_cast<size_t>(x) * step * 4;
            row[x * 3 + 0] = bgra ? px[0] : px[2];
            row[x * 3 + 1] = px[1];
            row[x * 3 + 2] = bgra ? px[2] : px[0];
        }
        WriteFile(out, row, rowBytes, &written, nullptr);
    }
    CloseHandle(out);
}

} // namespace flatline::motion
