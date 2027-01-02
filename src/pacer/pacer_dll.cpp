// FlatlinePacer.dll: Flatline's live frame limiter.
//
// Flatline.exe loads this DLL into a single-player game when the user picks the
// live limiter (never in games with anti-cheat; see core/anticheat.h). It hooks
// the game's Present calls and holds each frame until its slot:
//
//   - a high-resolution waitable timer for most of the wait, then a short spin
//     whose length adapts to how late the timer wakes, so a frame is let go
//     within a few microseconds of its slot without burning a CPU core;
//   - one fixed interval, no catch-up frames after a stall, and rate ramping
//     when the cap changes (core/frame_pacer.h);
//   - the wait sits either before Present (Smooth: the flattest frame times on
//     screen) or right after it, before the game starts the next frame (Low
//     latency: input is sampled closer to the frame's display).
//
// The cap comes from a shared-memory block that Flatline.exe writes, so a new
// cap applies on the next frame without restarting the game. Cap 0 passes
// frames straight through. The DLL pins itself and is never unloaded while the
// game runs: unloading code that other threads may be executing is unsafe.
//
// Supported: Direct3D 9 (Present, PresentEx, swap chain Present), Direct3D 10,
// 11 and 12 (DXGI Present / Present1), OpenGL (wglSwapBuffers) and Vulkan
// (vkQueuePresentKHR). Built as FlatlinePacer.dll (64-bit games) and
// FlatlinePacer32.dll (32-bit games).

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <d3d11.h>
#include <intrin.h>
#include <d3d12.h>
#include <dxgi1_6.h>
#include <d3d9.h>
#define VK_NO_PROTOTYPES
#include <vulkan/vulkan_core.h>

#include <MinHook.h>

#include "core/frame_pacer.h"
#include "core/driver_pacing.h"
#include "core/load_cap.h"
#include "core/low_latency.h"
#include "core/pacer_protocol.h"
#include "core/tear_hide.h"
#include "core/hdr.h"
#include "pacer/color_space.h"
#include "pacer/d3d_device.h"
#include "pacer/display_clock.h"
#include "pacer/sdr_hdr.h"
#include "pacer/sdr_hdr_vulkan.h"
#include "pacer/gpu_fence.h"
#include "pacer/nv_sleep.h"
#include "pacer/motion_dxgi.h"
#include "pacer/motion_presenter.h"
#include "pacer/motion_d3d9.h"
#include "pacer/sdr_hdr_screen.h"
#include "pacer/motion_vulkan.h"
#include "pacer/dxgi_join.h"
#include "pacer/whole_frames.h"

#include <algorithm>
#include <array>
#include <utility>
#include <cmath>
#include <cwchar>
#include <atomic>
#include <cstdio>
#include <iterator>

namespace {

namespace core = spikebuster::core;

#ifndef FLATLINE_VERSION_MAJOR
#define FLATLINE_VERSION_MAJOR 0
#endif
#ifndef FLATLINE_VERSION_MINOR
#define FLATLINE_VERSION_MINOR 0
#endif

HMODULE g_module{};
HANDLE g_mapping{};
core::PacerBlock* g_block{};
int64_t g_qpcFrequency = 10'000'000;

int64_t Qpc() {
    LARGE_INTEGER value{};
    QueryPerformanceCounter(&value);
    return value.QuadPart;
}

int64_t TicksToUs(double ticks) { return static_cast<int64_t>(ticks * 1'000'000.0 / static_cast<double>(g_qpcFrequency)); }

// ---------------------------------------------------------------------------
// Precise wait: waitable timer, then spin.
// ---------------------------------------------------------------------------

struct Waiter {
    HANDLE timer{};
    bool highResolution = false;
    double spinTicks = 0;       // Spin this long before the deadline.
    double overshoot = 0;       // Smoothed timer lateness.

    void Init() {
        if (timer) return;
        // CREATE_WAITABLE_TIMER_HIGH_RESOLUTION (Windows 10 1803+): ~0.5 ms accuracy without timeBeginPeriod.
        timer = CreateWaitableTimerExW(nullptr, nullptr, 0x00000002, TIMER_ALL_ACCESS);
        highResolution = timer != nullptr;
        if (!timer) timer = CreateWaitableTimerExW(nullptr, nullptr, 0, TIMER_ALL_ACCESS);
        spinTicks = static_cast<double>(g_qpcFrequency) * (highResolution ? 0.0008 : 0.002);
    }

    void WaitUntil(int64_t deadline) {
        Init();
        const double minSpin = static_cast<double>(g_qpcFrequency) * 0.0002;
        const double maxSpin = static_cast<double>(g_qpcFrequency) * 0.002;
        for (;;) {
            const int64_t now = Qpc();
            const double remaining = static_cast<double>(deadline - now);
            if (remaining <= 0) return;
            if (timer && remaining > spinTicks) {
                const double sleepTicks = remaining - spinTicks;
                LARGE_INTEGER due{};
                due.QuadPart = -std::max<LONGLONG>(1, static_cast<LONGLONG>(sleepTicks * 10'000'000.0 / static_cast<double>(g_qpcFrequency)));
                if (SetWaitableTimerEx(timer, &due, 0, nullptr, nullptr, nullptr, 0)) {
                    WaitForSingleObject(timer, 100);
                    // Learn how late the timer wakes and spin a little longer than that.
                    const double late = static_cast<double>(Qpc() - now) - sleepTicks;
                    overshoot = overshoot * 0.95 + std::max(0.0, late) * 0.05;
                    spinTicks = std::clamp(std::max(overshoot * 1.5, late > spinTicks ? late * 1.1 : 0.0) + minSpin, minSpin, maxSpin);
                    continue;
                }
            }
            while (Qpc() < deadline) YieldProcessor();
            return;
        }
    }

    // 1.90: sleeps until `event` is set or `until` (coarse: no spin). True when the event came.
    bool WaitEventUntil(HANDLE event, int64_t until) {
        Init();
        const int64_t left = until - Qpc();
        if (left <= 0 || !timer) return WaitForSingleObject(event, 0) == WAIT_OBJECT_0;
        LARGE_INTEGER due{};
        due.QuadPart = -std::max<LONGLONG>(1, static_cast<LONGLONG>(static_cast<double>(left) * 10'000'000.0 / static_cast<double>(g_qpcFrequency)));
        if (!SetWaitableTimerEx(timer, &due, 0, nullptr, nullptr, nullptr, 0)) return false;
        const HANDLE handles[2]{event, timer};
        return WaitForMultipleObjects(2, handles, FALSE, 100) == WAIT_OBJECT_0;
    }

    // 1.95: sleeps for about this long (no spin).
    void Nap(int64_t ticks) {
        Init();
        LARGE_INTEGER due{};
        due.QuadPart = -std::max<LONGLONG>(1, static_cast<LONGLONG>(static_cast<double>(ticks) * 10'000'000.0 / static_cast<double>(g_qpcFrequency)));
        if (timer && SetWaitableTimerEx(timer, &due, 0, nullptr, nullptr, nullptr, 0)) WaitForSingleObject(timer, 100);
        else Sleep(1);
    }
};

// ---------------------------------------------------------------------------
// Pacing state, shared by every hook.
// ---------------------------------------------------------------------------

SRWLOCK g_lock = SRWLOCK_INIT;
core::FramePacer* g_pacer{};
Waiter g_waiter;
int32_t g_appliedMilliFps = -1;
int32_t g_appliedRamp = -1;
int64_t g_lastRelease = 0;
double g_avgWaitTicks = 0;
thread_local int t_depth = 0;

void WriteHookName(const wchar_t* name) {
    if (!g_block) return;
    size_t i = 0;
    for (; name[i] && i + 1 < std::size(g_block->lastHook); ++i) g_block->lastHook[i] = name[i];
    g_block->lastHook[i] = 0;
}

// Low latency pacing (1.39, core/low_latency.h): the lead and the GPU lag cut.
core::LeadEstimator* g_lead{};
core::GpuQueueEstimator* g_gpuCut{};
core::DriverIntervalRamp g_driverRamp;   // 1.57: Flicker Guard for the NVIDIA driver's cap.
int64_t g_gameStart = 0;          // When the game was let go for the frame it is making (0: unknown).
double g_avgCutWaitTicks = 0;
double g_avgQueued = -1;          // Frames waiting for the GPU at the start of a frame, smoothed (-1: no fence).
bool g_markLate = false;          // It couldn't be: Vulkan, joined after the game set up its graphics.
bool g_fenceFrame = false;        // The frame just presented was marked with a GPU fence.
int64_t g_markQpc = 0;           // When the frame just presented was marked.
int64_t g_prevMarkQpc = 0;       // When the frame before it was marked.

// The load-based cap (1.90, Experimental; core/load_cap.h). Off unless the app asks.
core::LoadCap* g_loadCap{};
bool g_loadOn = false;            // This frame is watched (asked for, and the GPU can be asked).
int64_t g_loadStart = 0;          // When the game was let go for the frame it is making (0: unknown).
double g_loadCpuTicks = 0;        // That frame's start to its Present.
bool g_loadLate = false;          // The GPU was still at work on it when it was presented.
int64_t g_loadDone = 0;           // When the GPU finished it (0: not seen, or not timed).
uint32_t g_loadCount = 0;

// What presents the frame: one of these is set.
struct FrameSource {
    IDXGISwapChain* dxgi = nullptr;
    IDirect3DDevice9* d3d9 = nullptr;
    IDirect3DSwapChain9* d3d9Chain = nullptr;
    VkQueue vulkan = VK_NULL_HANDLE;
    VkSwapchainKHR vulkanChain = VK_NULL_HANDLE;
    bool openGl = false;
};

// Marks the end of the frame's GPU work: Running, or why the GPU can't be asked. `submit`: gpufence::MarkFrame.
core::LoadCapState MarkGameFrame(const FrameSource& source, bool submit) {
    bool marked = false;
    if (source.dxgi) marked = flatline::gpufence::MarkFrame(source.dxgi, submit);
    else if (source.d3d9) marked = flatline::gpufence::MarkFrameD3D9(source.d3d9);
    else if (source.d3d9Chain) {
        IDirect3DDevice9* device = nullptr;
        if (SUCCEEDED(source.d3d9Chain->GetDevice(&device)) && device) {
            marked = flatline::gpufence::MarkFrameD3D9(device);
            device->Release();
        }
    } else if (source.openGl) marked = flatline::gpufence::MarkFrameGl();
    else if (source.vulkan) {
        const auto mark = flatline::gpufence::MarkFrameVulkan(source.vulkan);
        if (mark == flatline::gpufence::VulkanMark::LateLoad) return core::LoadCapState::LateLoad;
        marked = mark == flatline::gpufence::VulkanMark::Marked;
    }
    return marked ? core::LoadCapState::Running : core::LoadCapState::NoSignal;
}

// The same, and notes it for what follows the frame.
core::LoadCapState MarkAndNote(const FrameSource& source, bool submit) {
    const core::LoadCapState state = MarkGameFrame(source, submit);
    g_fenceFrame = state == core::LoadCapState::Running;
    g_markLate = state == core::LoadCapState::LateLoad;
    g_prevMarkQpc = g_markQpc;
    g_markQpc = g_fenceFrame ? Qpc() : 0;
    return state;
}

// Before Present: marks the end of the frame's GPU work, and hands it over before the
// limiter holds the frame. Every 8th frame is timed: the wait for the frame's slot then
// also wakes when the GPU is done (in Smooth; Low latency times it in its wait after Present).
void LoadCapBeforeWait(core::PacerBlock* block, const FrameSource& source, int64_t arrived) {
    g_loadOn = false;
    if (block->loadCapLowMilliFps <= 0 || block->targetMilliFps <= 0) {
        if (block->loadCapState != static_cast<int32_t>(core::LoadCapState::Off)) {
            block->loadCapState = static_cast<int32_t>(core::LoadCapState::Off);
            block->loadCapNowMilliFps = 0;
            g_loadCap->Reset();   // Turned on again: from the user's cap.
            if (block->pacingPoint != static_cast<int32_t>(core::PacingPoint::LowLatency)) flatline::gpufence::Forget();
        }
        g_loadStart = 0;
        return;
    }
    const core::LoadCapState state = MarkAndNote(source, true);
    if (state != core::LoadCapState::Running) {
        block->loadCapState = static_cast<int32_t>(state);
        block->loadCapNowMilliFps = 0;
        g_loadStart = 0;
        return;
    }
    g_loadOn = true;
    g_loadCpuTicks = g_loadStart > 0 ? static_cast<double>(arrived - g_loadStart) : 0;
    g_loadDone = 0;
}

bool LoadCapTimesThisFrame() { return g_loadOn && g_loadStart > 0 && g_loadCount % core::LoadCap::kSampleEvery == 0; }

// Sleeps until the GPU has finished the frame or `stop` (coarse). True when it has.
bool WaitNewestDone(int64_t stop) {
    if (const HANDLE event = flatline::gpufence::NewestDoneEvent()) return g_waiter.WaitEventUntil(event, stop) && flatline::gpufence::NewestDone();
    // 1.95: APIs that can only be asked. Often enough for LoadCap::kRoom (a tenth of the frame).
    const int64_t step = std::max(g_qpcFrequency / 2000, static_cast<int64_t>(g_pacer->IntervalTicks() / 32));
    for (;;) {
        if (flatline::gpufence::NewestDone()) return true;
        const int64_t left = stop - Qpc();
        if (left <= 0) return false;
        g_waiter.Nap(std::min(step, left));
    }
}

// Notes when the GPU finishes the frame, if that is before `until`. Returns well before it:
// the limiter's own exact wait does the rest.
void LoadCapTimeFrame(int64_t until) {
    if (g_loadDone || !LoadCapTimesThisFrame()) return;
    if (!flatline::gpufence::NewestDone()) {
        // 1.5 ms before, or a fifth of the frame at high frame rates: a higher step needs no more
        // than about four fifths (LoadCap::kRoom), so its frames must be seen to finish by then.
        const int64_t stop = until - std::min(g_qpcFrequency / 667, static_cast<int64_t>(g_pacer->IntervalTicks() / 5));
        if (stop <= Qpc()) return;
        if (!WaitNewestDone(stop)) {
            // At a lowered cap, one more look at the latest finish that makes the next step worth a try.
            const double most = g_loadCap->TryTicks();
            const int64_t look = g_loadStart + static_cast<int64_t>(most);
            if (most <= 0 || look <= Qpc() || look > until - g_qpcFrequency / 10000) return;
            g_waiter.WaitUntil(look);
            if (flatline::gpufence::NewestDone()) g_loadDone = look;
            return;
        }
    }
    g_loadDone = Qpc();
}

// The game is let go for its next frame: judge the one it just handed over.
void LoadCapFrameEnd(core::PacerBlock* block) {
    if (!g_loadOn) return;
    const int64_t now = Qpc();
    if (g_loadStart > 0 && g_pacer->Active()) {
        core::LoadCapFrame frame;
        frame.now = now;
        frame.intervalTicks = g_pacer->IntervalTicks();
        frame.cpuTicks = g_loadCpuTicks;
        // 1.95: some drivers (OpenGL, Vulkan) wait for the GPU inside the present. The frame is
        // done after it, but the game was held longer than a frame.
        frame.gpuPending = !flatline::gpufence::NewestDone() ||
                           (g_loadLate && static_cast<double>(now - g_loadStart) > frame.intervalTicks * 1.05);
        // Not done by the limiter's last look: it took (about) all the time there was.
        if (LoadCapTimesThisFrame()) frame.workTicks = static_cast<double>((g_loadDone ? g_loadDone : now) - g_loadStart);
        g_loadCap->OnFrame(frame);
        block->loadCapFrames = block->loadCapFrames + 1;
        block->loadCapMissed = g_loadCap->Missed();
        block->loadCapDrops = g_loadCap->Drops();
        block->loadCapRaises = g_loadCap->Raises();
        block->loadCapWorkUs = static_cast<int32_t>(TicksToUs(g_loadCap->WorkTicks()));
        block->loadCapNowMilliFps = static_cast<int32_t>(g_loadCap->TargetFps() * 1000.0 + 0.5);
        block->loadCapState = static_cast<int32_t>(core::LoadCapState::Running);
    }
    ++g_loadCount;
    g_loadStart = now;
}

// Hide tearing (2.24, Experimental; core/tear_hide.h). Off unless the app asks. All of it runs on the thread that presents.
core::TearHider* g_hider{};
bool g_hideOn = false;            // This frame waits for its refresh instead of the cap's slot.
bool g_hideWhole = false;         // ... and goes up whole: the API is told to wait for the refresh.
bool g_hideOnce = false;          // ... and could, from the game's next start on (whole_frames.h).
int64_t g_hideReleased = 0;
int g_hideShare = 1;
bool g_hideLate = false;          // No word from DXGI: a frame was seen to miss its refresh, and one waits since.

// Which frame was for which refresh, by DXGI's own number for it.
struct HideFrame { UINT id = 0; double target = 0; };
HideFrame g_hideFrames[16];
unsigned g_hideNext = 0;
UINT g_hideShown = 0;
ULONGLONG g_hideToldMs = 0;       // When DXGI last told about a frame on the screen.

// OpenGL's own way to wait for the refresh. The game's value comes back when Hide tearing stops. A game that sets 1 itself
// meanwhile (V-Sync turned on in its menu) can't be told from Flatline's 1, and gets the value from before.
struct GlSwap {
    using SetFn = BOOL(WINAPI*)(int);
    using GetFn = int(WINAPI*)();
    SetFn set{};
    GetFn get{};
    void* context{};
    int games = 0;
    bool held = false;

    bool Ready() {
        const HMODULE gl = GetModuleHandleW(L"opengl32.dll");
        const auto current = gl ? reinterpret_cast<HGLRC(WINAPI*)()>(reinterpret_cast<void*>(GetProcAddress(gl, "wglGetCurrentContext"))) : nullptr;
        const auto find = gl ? reinterpret_cast<PROC(WINAPI*)(LPCSTR)>(reinterpret_cast<void*>(GetProcAddress(gl, "wglGetProcAddress"))) : nullptr;
        void* const now = current ? current() : nullptr;
        if (!now || !find) return false;
        if (now != context) {
            context = now;
            held = false;
            set = reinterpret_cast<SetFn>(reinterpret_cast<void*>(find("wglSwapIntervalEXT")));
            get = reinterpret_cast<GetFn>(reinterpret_cast<void*>(find("wglGetSwapIntervalEXT")));
        }
        return set && get;
    }
    void Hold() {
        const int now = get();
        if (now == 1) { if (!held) { games = 1; held = true; } return; }
        games = now;   // Also when the game changed it since (some set it with every frame).
        held = set(1) != FALSE;
    }
    void LetGo() {
        if (!held) return;
        if (Ready() && held && games != 1) set(games);
        held = false;
    }
} g_glSwap;

void HideOff(core::PacerBlock* block, core::TearHideState state) {
    g_hideOn = g_hideWhole = g_hideOnce = false;
    if (block->tearState != static_cast<int32_t>(state)) block->tearState = static_cast<int32_t>(state);
    if (block->tearRateMilliFps) block->tearRateMilliFps = 0;
    if (block->tearWaiting) block->tearWaiting = 0;
}

// Can this frame go up whole?
flatline::whole::Can CanBeWhole(const FrameSource& source) {
    using flatline::whole::Can;
    if (source.dxgi) return Can::Yes;
    if (source.openGl) return g_glSwap.Ready() ? Can::Yes : Can::No;
    return source.vulkan ? flatline::whole::VulkanChains().Whole(source.vulkanChain) : flatline::whole::D3D9(source.d3d9, source.d3d9Chain);
}

// Before Present: may this frame wait for its refresh? Returns the rate the cap has to hold meanwhile (the user's own, or a
// little less while the display is watched).
int32_t HideBegin(core::PacerBlock* block, const FrameSource& source, int32_t milliFps, flatline::display::Reading& reading) {
    using flatline::whole::Now, flatline::whole::Say;
    const auto way = static_cast<core::TearHideWay>(std::clamp(block->tearHide, 0, 2));
    if (way == core::TearHideWay::Off || milliFps <= 0 || flatline::nvsleep::Active() || block->loadCapLowMilliFps > 0 || flatline::motion::Enabled()) {
        Say(way == core::TearHideWay::Off || milliFps <= 0 ? Now::Undecided : Now::LeftAlone);   // No cap yet: the game is starting.
        if (g_hideOn || block->tearState) { HideOff(block, core::TearHideState::Off); flatline::display::Stop(); }
        return milliFps;
    }
    const bool checking = block->tearState == static_cast<int32_t>(core::TearHideState::Checking);
    reading = flatline::display::Ask(!checking || (g_pacer->Active() && g_pacer->IntervalTicks() == g_pacer->TargetTicks()), block->testScreenMilliHz);
    block->tearScreenMilliHz = static_cast<int32_t>(reading.hz * 1000 + 0.5);
    using Verdict = core::RefreshPhase::Verdict;
    if (!reading.known || reading.verdict != Verdict::Steady) {
        HideOff(block, !reading.known ? core::TearHideState::NoDisplay : reading.verdict == Verdict::Varies ? core::TearHideState::Varies : core::TearHideState::Checking);
        const bool alone = !reading.known || reading.verdict == Verdict::Varies || reading.hz <= 0;
        Say(alone ? Now::LeftAlone : Now::Undecided);
        if (alone) return milliFps;
        // With G-SYNC or FreeSync the refresh follows the game, which shows once the game runs a bit off the display's own rate.
        const int share = core::RefreshShare(reading.hz, block->tearCapMilliFps / 1000.0);
        return static_cast<int32_t>(0.93 * reading.hz * 1000 / share);
    }
    if (!g_hideOn) {
        g_hider->Reset();
        g_hideLate = false;
        g_hideShown = 0;
        g_hideToldMs = 0;
        for (auto& frame : g_hideFrames) frame = {};
    }
    g_hideOn = true;
    Say(Now::InUse);
    const auto can = way == core::TearHideWay::WholeFrames ? CanBeWhole(source) : flatline::whole::Can::No;
    g_hideWhole = can == flatline::whole::Can::Yes;
    g_hideOnce = can == flatline::whole::Can::FromTheStart;
    g_hideShare = core::RefreshShare(reading.hz, block->tearCapMilliFps / 1000.0);
    return milliFps;
}

// What DXGI says about the last frame that went up: how many refreshes after the one it was for. False: nothing new.
bool HideShown(IDXGISwapChain* swapChain, double period, int& behind) {
    DXGI_FRAME_STATISTICS stats{};
    if (FAILED(swapChain->GetFrameStatistics(&stats)) || stats.SyncQPCTime.QuadPart <= 0 || stats.PresentCount == g_hideShown) return false;
    const double up = static_cast<double>(stats.SyncQPCTime.QuadPart) - static_cast<double>(static_cast<int32_t>(stats.SyncRefreshCount - stats.PresentRefreshCount)) * period;
    for (const auto& frame : g_hideFrames) {
        if (!frame.target || frame.id != stats.PresentCount) continue;
        g_hideShown = stats.PresentCount;
        g_hideToldMs = GetTickCount64();
        behind = static_cast<int>(std::lround((up - frame.target) / period));
        return true;
    }
    return false;
}

// Before Present, with the frame ready: its slot. Also hands its GPU work over, so the GPU doesn't wait out the hold.
int64_t HideSlot(core::PacerBlock* block, const FrameSource& source, int64_t arrived, const flatline::display::Reading& reading) {
    if (g_hideWhole) {
        int behind = 0;
        const bool told = source.dxgi && !block->testScreenMilliHz && HideShown(source.dxgi, reading.grid.period, behind);
        if (told) g_hider->Shown(behind, arrived);
        else if (GetTickCount64() - g_hideToldMs > 500 && g_hider->Target() > 0 && static_cast<double>(arrived) > g_hider->Target()) {
            // Nobody says, so ask the GPU: a frame it hadn't finished when its refresh came missed it, and from then on one waits.
            const uint64_t drains = g_hider->Drains();
            if (g_fenceFrame && !flatline::gpufence::NewestDone()) g_hideLate = true;
            g_hider->Shown(g_hideLate ? 1 : 0, arrived);
            if (g_hider->Drains() != drains) g_hideLate = false;
        }
    }
    // A Vulkan frame is with the GPU already, and only Low latency and whole frames need to know when it is done. On a queue
    // without graphics nobody can say (gpufence): a frame that waits in line then isn't noticed.
    if (!source.vulkan || g_hideWhole || block->pacingPoint == static_cast<int32_t>(core::PacingPoint::LowLatency)) MarkAndNote(source, true);
    else g_fenceFrame = false;
    const int64_t slot = g_hider->Slot(Qpc(), reading.grid, g_hideShare, g_hideWhole ? core::TearHideWay::WholeFrames : core::TearHideWay::TearLine,
                                       std::clamp(block->tearMoveMilli, -250, 250) / 1000.0, reading.blank);
    block->tearState = static_cast<int32_t>(g_hideWhole ? core::TearHideState::WholeFrames : g_hideOnce ? core::TearHideState::TearLineOnce : core::TearHideState::TearLine);
    return slot;
}

void HideReleased(core::PacerBlock* block, int64_t released) {
    g_hideReleased = released;
    g_hider->Handed(released, !g_fenceFrame || flatline::gpufence::NewestDone());
    block->tearRateMilliFps = static_cast<int32_t>(static_cast<double>(g_qpcFrequency) * 1000.0 / g_hider->IntervalTicks() + 0.5);
    block->tearBeforeUs = static_cast<int32_t>(TicksToUs(g_hider->BeforeTicks()));
    block->tearFrames = block->tearFrames + 1;
    block->tearRepeats = static_cast<uint32_t>(g_hider->Repeats());
    block->tearDrains = static_cast<uint32_t>(g_hider->Drains());
    block->tearWaiting = static_cast<uint32_t>(g_hider->Behind());
}

// The game's DXGI present, told to show whole frames only.
static_assert(core::kDxgiDoNotWait == DXGI_PRESENT_DO_NOT_WAIT && core::kDxgiAllowTearing == DXGI_PRESENT_ALLOW_TEARING);
void HideArguments(UINT& syncInterval, UINT& flags) {
    const auto whole = core::WholeFrameArguments(syncInterval, flags);
    syncInterval = whole.syncInterval;
    flags = whole.flags;
}

// After it: DXGI's number for this frame.
void HideNote(IDXGISwapChain* swapChain) {
    UINT id = 0;
    if (SUCCEEDED(swapChain->GetLastPresentCount(&id))) g_hideFrames[g_hideNext++ % std::size(g_hideFrames)] = {id, g_hider->Target()};
}

double PacedInterval() { return g_hideOn ? g_hider->IntervalTicks() : g_pacer->IntervalTicks(); }

void UpdateLowLatencyStatsLocked(core::PacerBlock* block, bool lowLatency, bool cutOn, bool fence, bool cutting) {
    if (!lowLatency) {
        block->gpuCutState = static_cast<int32_t>(core::GpuCutState::Off);
        block->leadUs = 0;
        return;
    }
    core::GpuCutState state = core::GpuCutState::Off;
    if (cutOn) state = !fence ? (g_markLate ? core::GpuCutState::LateLoad : core::GpuCutState::NoFence) : cutting ? core::GpuCutState::Cutting : core::GpuCutState::Ready;
    block->gpuCutState = static_cast<int32_t>(state);
    block->leadUs = g_pacer->Active() ? static_cast<int32_t>(TicksToUs(g_lead->Lead(PacedInterval()))) : 0;
    block->gpuFrameUs = g_gpuCut->Engaged() ? static_cast<int32_t>(TicksToUs(g_gpuCut->GpuFrameTicks())) : 0;
    block->gpuQueuedMilli = g_avgQueued < 0 ? -1 : static_cast<int32_t>(g_avgQueued * 1000.0 + 0.5);
    block->gpuCutWaitUs = static_cast<int32_t>(TicksToUs(g_avgCutWaitTicks));
}

// Called twice per frame: before the game's Present and after it returns.
//   Smooth: the wait is before Present (the frame waits for its slot; the game
//   then starts the next frame at once).
//   Low latency (1.39): after Present the game is held until one lead before the
//   next slot (and, with the GPU lag cut, until its work can reach the GPU just
//   in time); before Present the frame waits for its slot if it came early.
// `source`: what presents, for the GPU's fence or marker (only before Present).
void Pace(const wchar_t* api, bool beforePresent, const FrameSource& source = {}) {
    IDXGISwapChain* const swapChain = source.dxgi;
    core::PacerBlock* block = g_block;
    if (!block || !g_pacer) return;
    const bool lowLatency = block->pacingPoint == static_cast<int32_t>(core::PacingPoint::LowLatency);
    if (!beforePresent && g_hideOn) g_hider->CallTook(static_cast<double>(Qpc() - g_hideReleased));
    if (!lowLatency && !beforePresent) {
        LoadCapFrameEnd(block);   // 1.90: Smooth lets the game go right after Present.
        // 1.57: left Low latency while the NVIDIA driver paced: turn its mode off.
        if (flatline::nvsleep::Active()) {
            core::DriverPacingState state{};
            flatline::nvsleep::AfterPresent(core::DriverPacingRequest::Off, 0, 0, state);
            block->driverPacingState = static_cast<int32_t>(state);
            block->driverIntervalUs = 0;
        }
        return;
    }
    const bool cutOn = lowLatency && block->dllVersion >= 13900 && block->gpuCut != 0;

    AcquireSRWLockExclusive(&g_lock);
    int32_t milliFps = block->targetMilliFps;
    const int32_t ramp = block->ramp;
    if (g_loadOn && block->loadCapLowMilliFps > 0) {
        // 1.90: the load-based cap picks the step; the user's cap is the highest.
        g_loadCap->Configure(milliFps / 1000.0, block->loadCapLowMilliFps / 1000.0);
        milliFps = static_cast<int32_t>(g_loadCap->TargetFps() * 1000.0 + 0.5);
    }
    flatline::display::Reading reading;
    if (beforePresent) milliFps = HideBegin(block, source, milliFps, reading);   // 2.24: does nothing unless the app asked.
    else if (block->tearState == static_cast<int32_t>(core::TearHideState::Checking)) milliFps = g_appliedMilliFps;
    if (milliFps != g_appliedMilliFps || ramp != g_appliedRamp) {
        g_pacer->SetTarget(milliFps > 0 ? milliFps / 1000.0 : 0.0, ramp != 0);
        g_appliedMilliFps = milliFps;
        g_appliedRamp = ramp;
    }
    const int64_t arrived = Qpc();

    if (!beforePresent) {
        // Low latency, after Present: when may the game start its next frame?
        ReleaseSRWLockExclusive(&g_lock);
        // 1.57: the NVIDIA driver paces instead (core/driver_pacing.h).
        // It holds the game inside AfterPresent, so Flatline's own waits stand aside.
        {
            const auto request = static_cast<core::DriverPacingRequest>(block->driverPacing);
            const uint32_t intervalUs = g_driverRamp.Step(core::DriverIntervalUs(milliFps), ramp != 0);
            core::DriverPacingState state{};
            const bool driver = flatline::nvsleep::AfterPresent(request, intervalUs, static_cast<double>(block->lastIntervalUs), state);
            block->driverPacingState = static_cast<int32_t>(state);
            block->driverIntervalUs = driver ? static_cast<int32_t>(intervalUs) : 0;
            if (driver) {
                AcquireSRWLockExclusive(&g_lock);
                g_gameStart = Qpc();
                g_avgWaitTicks = g_avgWaitTicks * 0.95 + static_cast<double>(g_gameStart - arrived) * 0.05;
                block->avgWaitUs = TicksToUs(g_avgWaitTicks);
                block->appliedIntervalUs = intervalUs;
                block->pacedFrames = block->pacedFrames + 1;
                UpdateLowLatencyStatsLocked(block, false, false, false, false);
                ReleaseSRWLockExclusive(&g_lock);
                return;
            }
        }
        int64_t release = arrived;
        bool cutting = false;
        const bool fence = g_fenceFrame;
        if (fence) {
            const int pending = flatline::gpufence::Pending();
            if (pending >= 0) {
                // Frames still waiting for the GPU besides the one just given to it.
                const double queued = std::max(0, pending - 1);
                g_avgQueued = g_avgQueued < 0 ? queued : g_avgQueued * 0.9 + queued * 0.1;
            }
            if (cutOn) {
                int64_t doneAt = 0;
                // At most two of the GPU's frames, or 100 ms: a stuck GPU never stalls the game for long.
                const double gpuFrameMs = g_gpuCut->GpuFrameTicks() * 1000.0 / static_cast<double>(g_qpcFrequency);
                const DWORD timeoutMs = static_cast<DWORD>(std::clamp(gpuFrameMs * 2.0 + 5.0, 20.0, 100.0));
                const int64_t waitStart = Qpc();
                const bool waited = flatline::gpufence::WaitAllButNewest(timeoutMs, doneAt, [] { g_waiter.Nap(g_qpcFrequency / 4000); });
                AcquireSRWLockExclusive(&g_lock);
                g_gpuCut->OnFrame(waited, doneAt, g_prevMarkQpc, waited ? static_cast<double>(doneAt - waitStart) : -1.0);
                if (waited) {
                    const auto plan = g_gpuCut->Plan(doneAt);
                    if (plan.cutting) {
                        cutting = true;
                        release = std::max(release, plan.release);
                        g_avgCutWaitTicks = g_avgCutWaitTicks * 0.95 + static_cast<double>(release - arrived) * 0.05;
                        block->gpuCutFrames = block->gpuCutFrames + 1;
                    }
                }
                ReleaseSRWLockExclusive(&g_lock);
            }
        }
        AcquireSRWLockExclusive(&g_lock);
        if (!cutting) g_avgCutWaitTicks *= 0.95;
        // Early start: one lead before the next slot on the frame clock.
        if (const int64_t slot = g_hideOn ? g_hider->NextSlot() : g_pacer->NextSlot(); slot > 0) {
            const int64_t start = slot - static_cast<int64_t>(g_lead->Lead(PacedInterval()));
            release = std::max(release, start);
        }
        UpdateLowLatencyStatsLocked(block, true, cutOn, fence && flatline::gpufence::Supported(), cutting);
        ReleaseSRWLockExclusive(&g_lock);
        LoadCapTimeFrame(release);   // 1.90: when does the GPU finish this frame?
        const int64_t now = Qpc();
        if (release > now) g_waiter.WaitUntil(release);
        LoadCapFrameEnd(block);
        AcquireSRWLockExclusive(&g_lock);
        g_gameStart = Qpc();
        if (g_pacer->Active()) g_avgWaitTicks = g_avgWaitTicks * 0.95 + static_cast<double>(g_gameStart - arrived) * 0.05;
        block->avgWaitUs = TicksToUs(g_avgWaitTicks);
        ReleaseSRWLockExclusive(&g_lock);
        return;
    }

    // 1.57: the device for NVIDIA driver pacing. Also while its mode is still on, to turn it off on the right one.
    if ((lowLatency && block->driverPacing == static_cast<int32_t>(core::DriverPacingRequest::On)) || flatline::nvsleep::Active()) {
        if (swapChain) flatline::nvsleep::NoteSwapChain(swapChain);
        else if (source.vulkanChain) flatline::nvsleep::NoteVulkan(source.vulkanChain);
        else if (source.d3d9) flatline::nvsleep::NoteDeviceD3D9(source.d3d9);
        else if (IDirect3DDevice9* device = nullptr; source.d3d9Chain && SUCCEEDED(source.d3d9Chain->GetDevice(&device)) && device) {
            flatline::nvsleep::NoteDeviceD3D9(device);
            device->Release();
        }
        else flatline::nvsleep::Forget();
    }
    if (lowLatency && flatline::nvsleep::Active()) {
        // The driver caps the rate (it waited at the frame's start): no wait here.
        const int64_t now = Qpc();
        if (g_lastRelease > 0) block->lastIntervalUs = TicksToUs(static_cast<double>(now - g_lastRelease));
        g_lastRelease = now;
        WriteHookName(api);
        ReleaseSRWLockExclusive(&g_lock);
        if (g_fenceFrame) flatline::gpufence::Forget();   // Not needed while the driver paces.
        g_fenceFrame = false;
        g_loadOn = false;
        return;
    }

    // Before Present (both modes): the frame waits for its slot.
    if (lowLatency && g_gameStart > 0) g_lead->Add(static_cast<double>(arrived - g_gameStart));
    int64_t deadline = g_hideOn ? arrived : g_pacer->Deadline(arrived);
    ReleaseSRWLockExclusive(&g_lock);

    LoadCapBeforeWait(block, source, arrived);   // 1.90: does nothing unless the app asked.
    if (g_hideOn) deadline = HideSlot(block, source, arrived, reading);
    if (deadline > arrived) {
        LoadCapTimeFrame(deadline);
        g_waiter.WaitUntil(deadline);
    }
    if (g_loadOn) g_loadLate = !flatline::gpufence::NewestDone();

    AcquireSRWLockExclusive(&g_lock);
    const int64_t released = Qpc();
    if (block->testScreenMilliHz) flatline::display::NoteFrame(released);
    if (g_hideOn) {
        HideReleased(block, released);
        if (!lowLatency) g_avgWaitTicks = g_avgWaitTicks * 0.95 + static_cast<double>(released - arrived) * 0.05;
        block->pacedFrames = block->pacedFrames + 1;
        block->appliedIntervalUs = TicksToUs(g_hider->IntervalTicks());
        block->avgWaitUs = TicksToUs(g_avgWaitTicks);
    } else if (g_pacer->Release(released); g_pacer->Active()) {
        // Low latency counts its wait after Present (above); Smooth's is this one.
        if (!lowLatency) g_avgWaitTicks = g_avgWaitTicks * 0.95 + static_cast<double>(released - arrived) * 0.05;
        block->pacedFrames = g_pacer->PacedFrames();
        block->lateFrames = g_pacer->LateFrames();
        block->appliedIntervalUs = TicksToUs(g_pacer->IntervalTicks());
        block->avgWaitUs = TicksToUs(g_avgWaitTicks);
    } else {
        block->appliedIntervalUs = 0;
        block->avgWaitUs = 0;
    }
    if (g_lastRelease > 0) block->lastIntervalUs = TicksToUs(static_cast<double>(released - g_lastRelease));
    g_lastRelease = released;
    WriteHookName(api);
    if (!lowLatency) {
        g_gameStart = 0;
        UpdateLowLatencyStatsLocked(block, false, false, false, false);
    }
    ReleaseSRWLockExclusive(&g_lock);

    // Marks the end of this frame's GPU work, for the queue reading and the GPU lag cut.
    if (g_loadOn || g_hideOn) {
        // Marked before the wait already (LoadCapBeforeWait, HideSlot).
    } else if (lowLatency) {
        MarkAndNote(source, false);
    } else {
        if (g_fenceFrame) flatline::gpufence::Forget();   // Left Low latency: let go of the game's objects.
        g_fenceFrame = false;
    }
}

void CountPresent() {
    if (!g_block) return;
    g_block->presents = g_block->presents + 1;
    g_block->heartbeatMs = GetTickCount64();
}

// HDR status for the app's HDR tab (1.41): what the game's DXGI swap chain sends
// to the display. Checked at most once a second; the display is read again only
// when the format, the color space, the monitor or the DXGI factory changes.
void ReportHdr(IDXGISwapChain* swapChain) {
    core::PacerBlock* block = g_block;
    if (!block || !swapChain) return;
    static ULONGLONG lastMs = 0;
    const ULONGLONG now = GetTickCount64();
    if (now - lastMs < 1000) return;
    lastMs = now;
    DXGI_SWAP_CHAIN_DESC desc{};
    if (FAILED(flatline::sdrhdr::GetRealDesc(swapChain, &desc))) return;   // 1.43: the real format when SDR to HDR converted it.
    const int32_t colorSpace = flatline::pacer::ColorSpaceOf(swapChain);
    const HMONITOR monitor = desc.OutputWindow ? MonitorFromWindow(desc.OutputWindow, MONITOR_DEFAULTTONEAREST) : nullptr;
    static void* seenChain = nullptr;
    static DXGI_FORMAT seenFormat = DXGI_FORMAT_UNKNOWN;
    static int32_t seenSpace = core::kColorSpaceUnknown;
    static HMONITOR seenMonitor = nullptr;
    static bool hdrDisplay = false, displayKnown = false;
    // 1.58: Flatline's own factory, made again when Windows changes the displays
    // (HDR on or off). The game's factory keeps the state it was made in, so
    // Windows HDR turned on after the game started read as off.
    static IDXGIFactory1* factory = nullptr;
    bool reread = swapChain != seenChain || desc.BufferDesc.Format != seenFormat || colorSpace != seenSpace || monitor != seenMonitor || !factory;
    if (!reread && !factory->IsCurrent()) reread = true;
    if (reread) {
        if (factory) { factory->Release(); factory = nullptr; }
        factory = flatline::motion::NewDxgiFactory();
        hdrDisplay = false;
        displayKnown = factory && desc.OutputWindow && flatline::motion::PeakNitsForWindow(desc.OutputWindow, &hdrDisplay, nullptr, factory) > 0;
        seenChain = swapChain;
        seenFormat = desc.BufferDesc.Format;
        seenSpace = colorSpace;
        seenMonitor = monitor;
    }
    const auto format = static_cast<uint32_t>(desc.BufferDesc.Format);
    block->hdrFormat = format;
    block->hdrColorSpace = colorSpace;
    block->hdrDisplayOn = !displayKnown ? -1 : hdrDisplay ? 1 : 0;
    block->hdrGuessed = core::HdrSignalGuessed(format, colorSpace, hdrDisplay) ? 1 : 0;
    // 1.58: who made the HDR. Phosphor shows Flatline the game's 8-bit format;
    // its HDR output is 16-bit float (scRGB).
    const int32_t madeBy = flatline::sdrhdr::MadeBy(swapChain);
    block->hdrMadeBy = madeBy;
    block->hdrSignal = madeBy == static_cast<int32_t>(core::HdrMadeBy::Phosphor) ? static_cast<int32_t>(core::HdrSignal::Scrgb)
                                                                                  : static_cast<int32_t>(core::DxgiHdrSignal(format, colorSpace, hdrDisplay));
}

// The HDR fixes for this DXGI frame (1.42). 1.58: not on HDR that Flatline's SDR
// to HDR or Phosphor made: both already map the picture to the display (gamma
// 2.2, its peak), so the fixes would apply twice.
bool GradeDxgi(IDXGISwapChain* swapChain) {
    if (!flatline::motion::HdrFixWanted()) return false;
    if (g_block && g_block->hdrMadeBy != static_cast<int32_t>(core::HdrMadeBy::Game) && flatline::sdrhdr::MadeBy(swapChain) != static_cast<int32_t>(core::HdrMadeBy::Game)) {
        flatline::motion::WriteHdrFixState(core::kHdrFixMadeHdr);
        return false;
    }
    return true;
}

// The API the game itself presents with, for the overlay's Graphics API line (1.29).
// A present made by a graphics runtime or driver for another API underneath doesn't
// count: NVIDIA shows Vulkan and OpenGL games through a DXGI swap chain, DXVK and
// similar wrappers present DirectX games with Vulkan, often from their own thread,
// where the depth count can't see it. Who called is checked once per call site.
bool IsGraphicsRuntime(const wchar_t* path) {
    const wchar_t* base = path;
    for (const wchar_t* p = path; *p; ++p) if (*p == L'\\' || *p == L'/') base = p + 1;
    static const wchar_t* const kExact[] = {
        L"dxgi.dll", L"d3d8.dll", L"d3d9.dll", L"d3d9on12.dll", L"d3d10.dll", L"d3d10_1.dll", L"d3d10core.dll", L"d3d10_1core.dll",
        L"d3d11.dll", L"d3d11on12.dll", L"d3d12.dll", L"d3d12core.dll", L"ddraw.dll", L"opengl32.dll", L"vulkan-1.dll",
    };
    for (const wchar_t* name : kExact) if (_wcsicmp(base, name) == 0) return true;
    // Driver and wrapper DLLs: NVIDIA (nvoglv, nvwgf2um, nvd3dum), AMD (amdvlk, atio, amdxx, amdxc),
    // Intel (igvk, ig*icd, igd10, igd12), Mesa (vulkan_*), DXVK (dxvk_*), dgVoodoo2.
    static const wchar_t* const kPrefix[] = {
        L"nvoglv", L"nvwgf2um", L"nvd3dum", L"nvldumd", L"amdvlk", L"atio", L"atidx", L"amdxx", L"amdxc", L"aticfx",
        L"igvk", L"igd10", L"igd12", L"igdumd", L"igxelp", L"vulkan_", L"dxvk", L"dgvoodoo",
    };
    for (const wchar_t* prefix : kPrefix) if (_wcsnicmp(base, prefix, wcslen(prefix)) == 0) return true;
    if (_wcsnicmp(base, L"ig", 2) == 0 && wcsstr(base, L"icd")) return true;   // Intel OpenGL: ig9icd64.dll, ig11icd64.dll.
    return false;
}

bool CalledByRuntime(void* caller) {
    thread_local void* lastCaller = nullptr;
    thread_local bool lastResult = false;
    if (caller == lastCaller) return lastResult;
    HMODULE module = nullptr;
    wchar_t path[MAX_PATH]{};
    bool runtime = false;
    if (GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, static_cast<LPCWSTR>(caller), &module) &&
        module && GetModuleFileNameW(module, path, MAX_PATH))
        runtime = IsGraphicsRuntime(path);
    lastCaller = caller;
    lastResult = runtime;
    return runtime;
}

// Called by each hook before it counts the present (t_depth not raised yet).
void NotePresentApi(uint32_t api, void* caller) {
    core::PacerBlock* block = g_block;
    if (!block || !api || t_depth != 0) return;
    if (!CalledByRuntime(caller)) { if (block->presentApi != api) block->presentApi = api; }
    else if (!block->presentApi) block->presentApi = api;   // Only a runtime presents so far: better than nothing.
}

// Direct3D 10, 11 or 12, from the device behind a DXGI swap chain.
uint32_t DxgiApi(IDXGISwapChain* swapChain) {
    // A DXGI swap chain belongs to Direct3D 10, 11 or 12. Some Direct3D 12 runtimes (WARP)
    // don't hand out the queue through GetDevice, so 12 is what's left.
    uint32_t api = core::kMotionApiD3D12;
    if (ID3D11Device* device = flatline::Direct3D11Device(swapChain)) { device->Release(); api = core::kMotionApiD3D11; }
    else if (flatline::Direct3D10(swapChain)) api = core::kMotionApiD3D10;
    return api;   // Asked on every present (a QueryInterface): a freed swap chain's address can come back as another API's.
}

// Games sometimes present more than one swap chain (a launcher view, a second
// window), and tools in the game add their own (an overlay, a frame-warp add-on's
// extra frames). Pace only one, so the cap is not split: the one that presents
// continuously, and never an overlay window over a real one (1.71,
// core::TakesPacing).
std::atomic<void*> g_primarySwapChain{};
std::atomic<uint64_t> g_primaryTick{};
std::atomic<bool> g_primaryOverlay{};

bool IsOverlaySwapChain(IDXGISwapChain* swapChain) {
    DXGI_SWAP_CHAIN_DESC desc{};
    if (FAILED(swapChain->GetDesc(&desc)) || !desc.OutputWindow) return false;   // No window (composition): not an overlay.
    return core::IsOverlayWindowStyle(static_cast<uint32_t>(GetWindowLongPtrW(desc.OutputWindow, GWL_EXSTYLE)));
}

// `overlayOf` is asked only for a swap chain that isn't the paced one.
template <typename OverlayFn>
bool IsPrimaryChain(void* key, OverlayFn overlayOf) {
    const uint64_t now = GetTickCount64();
    void* primary = g_primarySwapChain.load(std::memory_order_relaxed);
    const bool same = primary == key;
    core::PacedChain paced;
    paced.known = primary != nullptr;
    paced.stale = now - g_primaryTick.load(std::memory_order_relaxed) > 500;
    paced.overlay = g_primaryOverlay.load(std::memory_order_relaxed);
    const bool overlay = same ? paced.overlay : overlayOf();
    if (!core::TakesPacing(paced, same, overlay)) return false;
    g_primarySwapChain.store(key, std::memory_order_relaxed);
    g_primaryTick.store(now, std::memory_order_relaxed);
    g_primaryOverlay.store(overlay, std::memory_order_relaxed);
    return true;
}

// Direct3D 9, OpenGL and Vulkan: keyed by device, window or queue; no overlay check.
bool IsPrimarySwapChain(void* key) { return IsPrimaryChain(key, [] { return false; }); }
void* VkKey(VkSwapchainKHR chain) { return reinterpret_cast<void*>(static_cast<uintptr_t>((uint64_t)chain)); }
bool IsPrimaryDxgiSwapChain(IDXGISwapChain* swapChain) {
    return IsPrimaryChain(swapChain, [swapChain] { return IsOverlaySwapChain(swapChain); });
}

// ---------------------------------------------------------------------------
// Hooks. Direct3D 11 and 12 swap chains can use different Present functions,
// so there are two slots for each.
// ---------------------------------------------------------------------------

using PresentFn = HRESULT(STDMETHODCALLTYPE*)(IDXGISwapChain*, UINT, UINT);
using Present1Fn = HRESULT(STDMETHODCALLTYPE*)(IDXGISwapChain1*, UINT, UINT, const DXGI_PRESENT_PARAMETERS*);
using SwapBuffersFn = BOOL(WINAPI*)(HDC);

constexpr int kSlots = 2;
PresentFn g_present[kSlots]{};
Present1Fn g_present1[kSlots]{};
void* g_presentTarget[kSlots]{};
void* g_present1Target[kSlots]{};
SwapBuffersFn g_swapBuffers{};

using D3D9PresentFn = HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice9*, const RECT*, const RECT*, HWND, const RGNDATA*);
using D3D9PresentExFn = HRESULT(STDMETHODCALLTYPE*)(IDirect3DDevice9Ex*, const RECT*, const RECT*, HWND, const RGNDATA*, DWORD);
using D3D9SwapPresentFn = HRESULT(STDMETHODCALLTYPE*)(IDirect3DSwapChain9*, const RECT*, const RECT*, HWND, const RGNDATA*, DWORD);
D3D9PresentFn g_d3d9Present[kSlots]{};
D3D9PresentExFn g_d3d9PresentEx[kSlots]{};
D3D9SwapPresentFn g_d3d9SwapPresent[kSlots]{};
void* g_d3d9PresentTarget[kSlots]{};
void* g_d3d9PresentExTarget[kSlots]{};
void* g_d3d9SwapPresentTarget[kSlots]{};
// Vulkan: the loader's export, and each driver's or layer's own function (up to 4).
constexpr int kVkSlots = 4;
PFN_vkQueuePresentKHR g_vkPresent[kVkSlots]{};
void* g_vkPresentTarget[kVkSlots]{};

// Motion clarity (motion_dxgi.h, motion_presenter.h): the game's frame goes to
// Flatline's presenter, which also times the game's frames while it runs, so
// the cap waits are skipped then.
template <int N>
HRESULT STDMETHODCALLTYPE HookPresent(IDXGISwapChain* swapChain, UINT syncInterval, UINT flags) {
    if (flatline::motion::presenter::OnThread()) return g_present[N](swapChain, syncInterval, flags);   // 1.60: Flatline's own swap chain.
    if ((flags & DXGI_PRESENT_TEST) == 0) NotePresentApi(DxgiApi(swapChain), _ReturnAddress());
    if (t_depth == 0 && (flags & DXGI_PRESENT_TEST) == 0) flatline::sdrhdr::BeforePresent(swapChain, _ReturnAddress());   // 1.43: SDR to HDR first.
    const bool pace = t_depth == 0 && (flags & DXGI_PRESENT_TEST) == 0 && IsPrimaryDxgiSwapChain(swapChain);
    ++t_depth;
    const bool motion = pace && flatline::motion::Enabled();
    const bool capWaits = pace && (!motion || flatline::motion::GamePacing());
    if (pace) { CountPresent(); ReportHdr(swapChain); }
    if (capWaits) Pace(L"DXGI Present", true, {.dxgi = swapChain});
    HRESULT hr = S_OK;
    // 1.42: fixes for HDR games also run with motion clarity off (drawn into the frame, presented below).
    const bool grade = pace && !motion && GradeDxgi(swapChain);
    if (pace && !motion) flatline::motion::EndMotion();   // Off means off, with this frame.
    const bool hide = capWaits && !motion && g_hideWhole;
    if (hide) HideArguments(syncInterval, flags);
    if (!((motion || grade) && flatline::motion::Present(swapChain, syncInterval, flags, nullptr, g_present[N], nullptr, hr)))
        hr = g_present[N](swapChain, syncInterval, flags);
    if (hide) HideNote(swapChain);
    if (capWaits) Pace(L"DXGI Present", false);
    --t_depth;
    return hr;
}

template <int N>
HRESULT STDMETHODCALLTYPE HookPresent1(IDXGISwapChain1* swapChain, UINT syncInterval, UINT flags, const DXGI_PRESENT_PARAMETERS* parameters) {
    if (flatline::motion::presenter::OnThread()) return g_present1[N](swapChain, syncInterval, flags, parameters);
    if ((flags & DXGI_PRESENT_TEST) == 0) NotePresentApi(DxgiApi(swapChain), _ReturnAddress());
    if (t_depth == 0 && (flags & DXGI_PRESENT_TEST) == 0) flatline::sdrhdr::BeforePresent(swapChain, _ReturnAddress());
    const bool pace = t_depth == 0 && (flags & DXGI_PRESENT_TEST) == 0 && IsPrimaryDxgiSwapChain(swapChain);
    ++t_depth;
    const bool motion = pace && flatline::motion::Enabled();
    const bool capWaits = pace && (!motion || flatline::motion::GamePacing());
    if (pace) { CountPresent(); ReportHdr(swapChain); }
    if (capWaits) Pace(L"DXGI Present1", true, {.dxgi = swapChain});
    HRESULT hr = S_OK;
    const bool grade = pace && !motion && GradeDxgi(swapChain);
    if (pace && !motion) flatline::motion::EndMotion();   // Off means off, with this frame.
    const bool hide = capWaits && !motion && g_hideWhole;
    if (hide) HideArguments(syncInterval, flags);
    if (!((motion || grade) && flatline::motion::Present(swapChain, syncInterval, flags, parameters, nullptr, g_present1[N], hr)))
        hr = g_present1[N](swapChain, syncInterval, flags, parameters);
    if (hide) HideNote(swapChain);
    if (capWaits) Pace(L"DXGI Present1", false);
    --t_depth;
    return hr;
}

// IDXGISwapChain3::SetColorSpace1 (1.41): records the game's color space, so a
// 10-bit SDR swap chain isn't taken for HDR10 (pacer/color_space.h).
using SetColorSpace1Fn = HRESULT(STDMETHODCALLTYPE*)(IDXGISwapChain3*, DXGI_COLOR_SPACE_TYPE);
SetColorSpace1Fn g_setColorSpace1[kSlots]{};
void* g_setColorSpace1Target[kSlots]{};
template <int N>
HRESULT STDMETHODCALLTYPE HookSetColorSpace1(IDXGISwapChain3* swapChain, DXGI_COLOR_SPACE_TYPE colorSpace) {
    // 1.43: a swap chain SDR to HDR converted stays scRGB.
    if (HRESULT kept = S_OK; flatline::sdrhdr::FilterSetColorSpace(swapChain, colorSpace, kept)) return kept;
    const HRESULT hr = g_setColorSpace1[N](swapChain, colorSpace);
    if (SUCCEEDED(hr)) flatline::pacer::NoteColorSpace(swapChain, static_cast<int32_t>(colorSpace));
    return hr;
}
void* const kSetColorSpace1Detours[kSlots]{reinterpret_cast<void*>(&HookSetColorSpace1<0>), reinterpret_cast<void*>(&HookSetColorSpace1<1>)};

// Direct3D 12: remembers the presenting thread's queue for motion clarity.
using ExecuteCommandListsFn = void(STDMETHODCALLTYPE*)(ID3D12CommandQueue*, UINT, ID3D12CommandList* const*);
ExecuteCommandListsFn g_executeCommandLists{};
void STDMETHODCALLTYPE HookExecuteCommandLists(ID3D12CommandQueue* queue, UINT count, ID3D12CommandList* const* lists) {
    flatline::motion::NoteQueue(queue);
    g_executeCommandLists(queue, count, lists);
}

// Wine shows Direct3D frames with OpenGL, on a thread of its own: not an OpenGL game.
bool OnWineDirect3DThread() {
    thread_local const bool s_is = [] {
        const HMODULE wine = GetModuleHandleW(L"wined3d.dll"), ntdll = GetModuleHandleW(L"ntdll.dll");
        using QueryFn = LONG(NTAPI*)(HANDLE, int, void*, ULONG, ULONG*);
        const auto query = wine && ntdll ? reinterpret_cast<QueryFn>(reinterpret_cast<void*>(GetProcAddress(ntdll, "NtQueryInformationThread"))) : nullptr;
        void* start = nullptr;
        HMODULE from = nullptr;
        return query && query(GetCurrentThread(), 9, &start, sizeof(start), nullptr) == 0 &&   // ThreadQuerySetWin32StartAddress
               GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, static_cast<LPCWSTR>(start), &from) && from == wine;
    }();
    return s_is;
}

// OpenGL: the cap only. Motion clarity reports "not supported" here (1.60).
BOOL WINAPI HookSwapBuffers(HDC dc) {
    if (OnWineDirect3DThread()) return g_swapBuffers(dc);
    NotePresentApi(core::kMotionApiOpenGl, _ReturnAddress());
    HWND window = WindowFromDC(dc);
    const bool pace = t_depth == 0 && IsPrimarySwapChain(window ? static_cast<void*>(window) : static_cast<void*>(dc));
    ++t_depth;
    const bool motion = pace && flatline::motion::Enabled();
    const bool capWaits = pace && (!motion || flatline::motion::GamePacing());
    if (pace) CountPresent();
    if (pace && !motion && flatline::motion::HdrFixWanted()) flatline::motion::WriteHdrFixState(core::kHdrFixUnsupported);   // 1.42: HDR fixes need DXGI or Vulkan.
    if (capWaits) Pace(L"OpenGL SwapBuffers", true, {.openGl = true});
    // 1.60: motion clarity has no display-paced presenter on OpenGL yet.
    if (motion) flatline::motion::NoteUnsupported(core::kMotionApiOpenGl, core::kMotionErrorApi);
    else if (pace) flatline::motion::EndMotion();
    if (pace) flatline::sdrhdr::screen::PresentOpenGl(window);
    if (capWaits && !motion && g_hideWhole) g_glSwap.Hold();
    else if (pace) g_glSwap.LetGo();
    const BOOL ok = g_swapBuffers(dc);
    if (capWaits) Pace(L"OpenGL SwapBuffers", false);
    --t_depth;
    return ok;
}

void* const kPresentDetours[kSlots]{reinterpret_cast<void*>(&HookPresent<0>), reinterpret_cast<void*>(&HookPresent<1>)};
void* const kPresent1Detours[kSlots]{reinterpret_cast<void*>(&HookPresent1<0>), reinterpret_cast<void*>(&HookPresent1<1>)};

// Direct3D 9: motion clarity (motion_d3d9.h) as for DXGI.
HRESULT D3D9Paced(void* key, const wchar_t* api, flatline::motion::d3d9::PresentCall call, void* caller) {
    NotePresentApi(core::kMotionApiD3D9, caller);
    const bool pace = t_depth == 0 && IsPrimarySwapChain(key);
    ++t_depth;
    const bool motion = pace && flatline::motion::Enabled();
    const bool capWaits = pace && (!motion || flatline::motion::GamePacing());
    if (pace) CountPresent();
    if (pace && !motion && flatline::motion::HdrFixWanted()) flatline::motion::WriteHdrFixState(core::kHdrFixUnsupported);   // 1.42: HDR fixes need DXGI or Vulkan.
    if (capWaits) Pace(api, true, {.d3d9 = call.device, .d3d9Chain = call.swapChain});
    // 1.60: motion clarity has no display-paced presenter on Direct3D 9 yet.
    if (motion) flatline::motion::NoteUnsupported(core::kMotionApiD3D9, core::kMotionErrorApi);
    else if (pace) flatline::motion::EndMotion();
    if (pace) flatline::sdrhdr::screen::PresentD3D9(call.device, call.swapChain, call.window, call.source, call.dest);
    if (capWaits && !motion && g_hideWhole) call.flags &= ~(DWORD{D3DPRESENT_DONOTWAIT} | 0x100u);   // As WholeFrameArguments. 0x100: D3DPRESENT_FORCEIMMEDIATE, which MinGW lacks.
    HRESULT hr = S_OK;
    if (call.swapPresent) hr = call.swapPresent(call.swapChain, call.source, call.dest, call.window, call.dirty, call.flags);
    else if (call.presentEx) hr = call.presentEx(static_cast<IDirect3DDevice9Ex*>(call.device), call.source, call.dest, call.window, call.dirty, call.flags);
    else hr = call.present(call.device, call.source, call.dest, call.window, call.dirty);
    if (capWaits) Pace(api, false);
    --t_depth;
    return hr;
}

template <int N>
HRESULT STDMETHODCALLTYPE HookD3D9Present(IDirect3DDevice9* device, const RECT* source, const RECT* dest, HWND window, const RGNDATA* dirty) {
    flatline::motion::d3d9::PresentCall call;
    call.device = device;
    call.present = g_d3d9Present[N];
    call.source = source; call.dest = dest; call.window = window; call.dirty = dirty;
    return D3D9Paced(device, L"D3D9 Present", call, _ReturnAddress());
}

template <int N>
HRESULT STDMETHODCALLTYPE HookD3D9PresentEx(IDirect3DDevice9Ex* device, const RECT* source, const RECT* dest, HWND window, const RGNDATA* dirty, DWORD flags) {
    flatline::motion::d3d9::PresentCall call;
    call.device = device;
    call.presentEx = g_d3d9PresentEx[N];
    call.source = source; call.dest = dest; call.window = window; call.dirty = dirty; call.flags = flags;
    return D3D9Paced(device, L"D3D9 PresentEx", call, _ReturnAddress());
}

template <int N>
HRESULT STDMETHODCALLTYPE HookD3D9SwapPresent(IDirect3DSwapChain9* swapChain, const RECT* source, const RECT* dest, HWND window, const RGNDATA* dirty, DWORD flags) {
    flatline::motion::d3d9::PresentCall call;
    call.swapChain = swapChain;
    call.swapPresent = g_d3d9SwapPresent[N];
    call.source = source; call.dest = dest; call.window = window; call.dirty = dirty; call.flags = flags;
    return D3D9Paced(swapChain, L"D3D9 Present", call, _ReturnAddress());
}

// Vulkan: motion clarity (motion_vulkan.h) as for DXGI. The loader's export and
// the driver's function are both hooked; the inner call (depth 1) passes through.
thread_local bool t_inVulkan = false;
template <int N>
VkResult VKAPI_CALL HookVkQueuePresent(VkQueue queue, const VkPresentInfoKHR* info) {
    NotePresentApi(core::kMotionApiVulkan, _ReturnAddress());
    void* key = info && info->swapchainCount && info->pSwapchains ? VkKey(info->pSwapchains[0]) : static_cast<void*>(queue);
    const bool pace = t_depth == 0 && IsPrimarySwapChain(key);
    ++t_depth;
    const bool motion = pace && flatline::motion::Enabled();
    const bool capWaits = pace && (!motion || flatline::motion::GamePacing());
    if (pace) CountPresent();
    if (capWaits) Pace(L"Vulkan QueuePresent", true, {.vulkan = queue, .vulkanChain = info && info->swapchainCount && info->pSwapchains ? info->pSwapchains[0] : VK_NULL_HANDLE});
    // 2.26: whole frames (whole_frames.h). Also for what a DirectX game on DXVK presents, from a thread of DXVK's own.
    const bool outer = !std::exchange(t_inVulkan, true);
    flatline::presentmode::Chains::Presenting presenting;
    if (outer) info = flatline::whole::VulkanChains().Present(info, flatline::whole::Wanted() && flatline::whole::InUse(), presenting);
    VkResult result = VK_SUCCESS;
    const bool grade = pace && !motion && flatline::motion::HdrFixWanted();   // 1.42: fixes for HDR games.
    if (pace && !motion) flatline::motion::EndMotion();
    // 2.21: SDR to HDR. What it makes already maps to the display, so the fixes leave it alone.
    if (t_depth == 1 && flatline::sdrhdr::vulkan::Present(queue, info, g_vkPresent[N], pace, motion, result)) {
        if (grade) flatline::motion::WriteHdrFixState(core::kHdrFixMadeHdr);
    } else {
        if (!((motion || grade) && flatline::motion::vulkan::Present(queue, info, g_vkPresent[N], result))) result = g_vkPresent[N](queue, info);
        if (pace) result = flatline::sdrhdr::vulkan::AfterPresent(info, result);
    }
    if (outer) {
        result = flatline::whole::AfterVulkanPresent(info, result, !pace);
        t_inVulkan = false;
    }
    if (capWaits) Pace(L"Vulkan QueuePresent", false);
    --t_depth;
    return result;
}

#define FLATLINE_DETOURS(name) {reinterpret_cast<void*>(&name<0>), reinterpret_cast<void*>(&name<1>)}
void* const kD3D9PresentDetours[kSlots] FLATLINE_DETOURS(HookD3D9Present);
void* const kD3D9PresentExDetours[kSlots] FLATLINE_DETOURS(HookD3D9PresentEx);
void* const kD3D9SwapPresentDetours[kSlots] FLATLINE_DETOURS(HookD3D9SwapPresent);
void* const kVkPresentDetours[kVkSlots]{reinterpret_cast<void*>(&HookVkQueuePresent<0>), reinterpret_cast<void*>(&HookVkQueuePresent<1>),
                                         reinterpret_cast<void*>(&HookVkQueuePresent<2>), reinterpret_cast<void*>(&HookVkQueuePresent<3>)};

int g_lastError = 0;
// Hooks go in from the hook thread, the DLL watcher and (Vulkan) the game's own
// vkCreateDevice: one at a time.
SRWLOCK g_hookLock = SRWLOCK_INIT;

// A hooked function's DLL must stay loaded: a Vulkan driver is unloaded with the
// last VkInstance (Flatline's own probe instance, when Flatline joins a game as
// it starts) and may come back at the same address, unhooked, while MinHook
// still lists the old hook there. Pinning keeps the hook in place, and keeps
// MinHook from ever writing into an unloaded DLL.
void PinModuleOf(void* target) {
    HMODULE module = nullptr;
    GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_PIN, static_cast<LPCWSTR>(target), &module);
}

bool AddHook(void* target, void* const* detours, void** targets, void** originals, int slots = kSlots) {
    if (!target) return false;
    PinModuleOf(target);   // Before the lock: it needs the loader lock, and HoldGame takes them the other way round.
    AcquireSRWLockExclusive(&g_hookLock);
    struct Unlock { ~Unlock() { ReleaseSRWLockExclusive(&g_hookLock); } } unlock;
    for (int i = 0; i < slots; ++i) if (targets[i] == target) return true;   // Same function as another API's.
    for (int i = 0; i < slots; ++i) {
        if (targets[i]) continue;
        const MH_STATUS status = MH_CreateHook(target, detours[i], &originals[i]);
        if (status != MH_OK) { g_lastError = 0x4D480000 | status; return false; }
        targets[i] = target;
        return true;
    }
    return false;
}

void** VTable(void* object) { return *static_cast<void***>(object); }

// SDR to HDR's hooks (1.43), enabled with the rest in HookGraphics.
bool AddSdrHdrHook(void* target, void* detour, void** original) {
    if (!target) return false;
    AcquireSRWLockExclusive(&g_hookLock);
    const MH_STATUS status = MH_CreateHook(target, detour, original);
    ReleaseSRWLockExclusive(&g_hookLock);
    if (status == MH_ERROR_ALREADY_CREATED && *original) return true;   // An earlier try got this far.
    if (status != MH_OK) { g_lastError = 0x4D480000 | status; return false; }
    PinModuleOf(target);
    return true;
}

// SetColorSpace1 is slot 38 of IDXGISwapChain3 (Windows 10 and later; older systems have no HDR).
void HookSetColorSpace(IUnknown* swapChain) {
    IDXGISwapChain3* swapChain3{};
    if (SUCCEEDED(swapChain->QueryInterface(__uuidof(IDXGISwapChain3), reinterpret_cast<void**>(&swapChain3))) && swapChain3) {
        AddHook(VTable(swapChain3)[38], kSetColorSpace1Detours, g_setColorSpace1Target, reinterpret_cast<void**>(g_setColorSpace1));
        swapChain3->Release();
    }
}

HWND CreateDummyWindow() {
    WNDCLASSEXW wc{sizeof(wc)};
    wc.lpfnWndProc = DefWindowProcW;
    wc.hInstance = g_module;
    wc.lpszClassName = L"FlatlinePacerProbe";
    RegisterClassExW(&wc);
    return CreateWindowExW(0, wc.lpszClassName, L"", WS_OVERLAPPEDWINDOW, 0, 0, 64, 64, nullptr, nullptr, g_module, nullptr);
}

// Finds DXGI's Present functions through a throwaway Direct3D 11 swap chain.
bool HookDxgiThroughD3D11() {
    HMODULE d3d11 = LoadLibraryW(L"d3d11.dll");
    if (!d3d11) { g_lastError = static_cast<int>(GetLastError()); return false; }
    auto create = reinterpret_cast<PFN_D3D11_CREATE_DEVICE_AND_SWAP_CHAIN>(GetProcAddress(d3d11, "D3D11CreateDeviceAndSwapChain"));
    if (!create) { g_lastError = static_cast<int>(GetLastError()); return false; }
    HWND window = CreateDummyWindow();
    if (!window) { g_lastError = static_cast<int>(GetLastError()); return false; }
    DXGI_SWAP_CHAIN_DESC desc{};
    desc.BufferCount = 1;
    desc.BufferDesc.Width = 64;
    desc.BufferDesc.Height = 64;
    desc.BufferDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    desc.OutputWindow = window;
    desc.SampleDesc.Count = 1;
    desc.Windowed = TRUE;
    desc.SwapEffect = DXGI_SWAP_EFFECT_DISCARD;
    IDXGISwapChain* swapChain{};
    ID3D11Device* device{};
    ID3D11DeviceContext* context{};
    HRESULT hr = create(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION, &desc, &swapChain, &device, nullptr, &context);
    if (FAILED(hr)) hr = create(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION, &desc, &swapChain, &device, nullptr, &context);
    bool ok = false;
    if (SUCCEEDED(hr) && swapChain) {
        ok = AddHook(VTable(swapChain)[8], kPresentDetours, g_presentTarget, reinterpret_cast<void**>(g_present));
        IDXGISwapChain1* swapChain1{};
        if (SUCCEEDED(swapChain->QueryInterface(__uuidof(IDXGISwapChain1), reinterpret_cast<void**>(&swapChain1))) && swapChain1) {
            AddHook(VTable(swapChain1)[22], kPresent1Detours, g_present1Target, reinterpret_cast<void**>(g_present1));
            swapChain1->Release();
        }
        HookSetColorSpace(swapChain);
    } else {
        g_lastError = static_cast<int>(hr);
    }
    if (context) context->Release();
    if (device) device->Release();
    if (swapChain) swapChain->Release();
    DestroyWindow(window);
    return ok;
}

// Direct3D 12 games: a flip-model swap chain on the game's own device type, in
// case its Present differs from the Direct3D 11 one.
bool HookDxgiThroughD3D12() {
    HMODULE d3d12 = GetModuleHandleW(L"d3d12.dll");
    HMODULE dxgi = GetModuleHandleW(L"dxgi.dll");
    if (!d3d12 || !dxgi) return false;
    using CreateDeviceFn = HRESULT(WINAPI*)(IUnknown*, D3D_FEATURE_LEVEL, REFIID, void**);
    using CreateFactoryFn = HRESULT(WINAPI*)(REFIID, void**);
    auto createDevice = reinterpret_cast<CreateDeviceFn>(GetProcAddress(d3d12, "D3D12CreateDevice"));
    auto createFactory = reinterpret_cast<CreateFactoryFn>(GetProcAddress(dxgi, "CreateDXGIFactory1"));
    if (!createDevice || !createFactory) return false;
    HWND window = CreateDummyWindow();
    if (!window) return false;
    ID3D12Device* device{};
    ID3D12CommandQueue* queue{};
    IDXGIFactory2* factory{};
    IDXGISwapChain1* swapChain{};
    bool ok = false;
    if (SUCCEEDED(createDevice(nullptr, D3D_FEATURE_LEVEL_11_0, __uuidof(ID3D12Device), reinterpret_cast<void**>(&device))) && device) {
        D3D12_COMMAND_QUEUE_DESC queueDesc{};
        queueDesc.Type = D3D12_COMMAND_LIST_TYPE_DIRECT;
        if (SUCCEEDED(device->CreateCommandQueue(&queueDesc, __uuidof(ID3D12CommandQueue), reinterpret_cast<void**>(&queue))) && queue &&
            SUCCEEDED(createFactory(__uuidof(IDXGIFactory2), reinterpret_cast<void**>(&factory))) && factory) {
            DXGI_SWAP_CHAIN_DESC1 desc{};
            desc.Width = 64;
            desc.Height = 64;
            desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
            desc.SampleDesc.Count = 1;
            desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
            desc.BufferCount = 2;
            desc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
            // ExecuteCommandLists is slot 10 of ID3D12CommandQueue.
            if (!g_executeCommandLists) {
                const MH_STATUS status = MH_CreateHook(VTable(queue)[10], reinterpret_cast<void*>(&HookExecuteCommandLists), reinterpret_cast<void**>(&g_executeCommandLists));
                if (status != MH_OK) g_executeCommandLists = nullptr;
            }
            if (SUCCEEDED(factory->CreateSwapChainForHwnd(queue, window, &desc, nullptr, nullptr, &swapChain)) && swapChain) {
                ok = AddHook(VTable(swapChain)[8], kPresentDetours, g_presentTarget, reinterpret_cast<void**>(g_present));
                AddHook(VTable(swapChain)[22], kPresent1Detours, g_present1Target, reinterpret_cast<void**>(g_present1));
                HookSetColorSpace(swapChain);
            }
        }
    }
    if (swapChain) swapChain->Release();
    if (factory) factory->Release();
    if (queue) queue->Release();
    if (device) device->Release();
    DestroyWindow(window);
    return ok;
}

bool HookNow(void* target, void* detour, void** original);

// 1.81: when another tool wraps every new swap chain (ReShade, and its add-ons
// such as Luma; dxgijoin::CreationWrapped), no throwaway device or swap chain
// is made: it would be wrapped too, and Luma 3.1 crashed on it. The factory's
// swap chain functions are hooked instead, so the next swap chain the game
// makes brings its Present. A game that has its swap chain already keeps it:
// Flatline asks for a restart and joins the game as it starts next time.
using CreateSwapChainFn = HRESULT(STDMETHODCALLTYPE*)(IDXGIFactory*, IUnknown*, DXGI_SWAP_CHAIN_DESC*, IDXGISwapChain**);
using CreateForHwndFn = HRESULT(STDMETHODCALLTYPE*)(IDXGIFactory2*, IUnknown*, HWND, const DXGI_SWAP_CHAIN_DESC1*,
                                                    const DXGI_SWAP_CHAIN_FULLSCREEN_DESC*, IDXGIOutput*, IDXGISwapChain1**);
using CreateForCoreWindowFn = HRESULT(STDMETHODCALLTYPE*)(IDXGIFactory2*, IUnknown*, IUnknown*, const DXGI_SWAP_CHAIN_DESC1*, IDXGIOutput*, IDXGISwapChain1**);
CreateSwapChainFn g_joinCreate{};
CreateForHwndFn g_joinCreateForHwnd{};
CreateForCoreWindowFn g_joinCreateForCoreWindow{};

// The game made a swap chain: hook its Present (and what the probe would have hooked) and turn the hooks on.
void JoinSwapChain(IUnknown* device, IUnknown* swapChain) {
    if (!swapChain) return;
    bool ok = AddHook(VTable(swapChain)[8], kPresentDetours, g_presentTarget, reinterpret_cast<void**>(g_present));
    IDXGISwapChain1* swapChain1{};
    if (SUCCEEDED(swapChain->QueryInterface(__uuidof(IDXGISwapChain1), reinterpret_cast<void**>(&swapChain1))) && swapChain1) {
        AddHook(VTable(swapChain1)[22], kPresent1Detours, g_present1Target, reinterpret_cast<void**>(g_present1));
        swapChain1->Release();
    }
    HookSetColorSpace(swapChain);
    AcquireSRWLockExclusive(&g_hookLock);
    ID3D12CommandQueue* queue{};
    if (device && !g_executeCommandLists && SUCCEEDED(device->QueryInterface(__uuidof(ID3D12CommandQueue), reinterpret_cast<void**>(&queue))) && queue) {
        // ExecuteCommandLists is slot 10 of ID3D12CommandQueue.
        if (MH_CreateHook(VTable(queue)[10], reinterpret_cast<void*>(&HookExecuteCommandLists), reinterpret_cast<void**>(&g_executeCommandLists)) != MH_OK)
            g_executeCommandLists = nullptr;
        queue->Release();
    }
    const MH_STATUS enabled = MH_EnableHook(MH_ALL_HOOKS);
    ReleaseSRWLockExclusive(&g_hookLock);
    if (ok && enabled == MH_OK && g_block) g_block->dxgiJoin = core::kDxgiJoinFound;
}

HRESULT STDMETHODCALLTYPE JoinCreateSwapChain(IDXGIFactory* factory, IUnknown* device, DXGI_SWAP_CHAIN_DESC* desc, IDXGISwapChain** out) {
    const HRESULT hr = g_joinCreate(factory, device, desc, out);
    if (SUCCEEDED(hr) && out) JoinSwapChain(device, *out);
    return hr;
}

HRESULT STDMETHODCALLTYPE JoinCreateForHwnd(IDXGIFactory2* factory, IUnknown* device, HWND window, const DXGI_SWAP_CHAIN_DESC1* desc,
                                            const DXGI_SWAP_CHAIN_FULLSCREEN_DESC* fullscreen, IDXGIOutput* output, IDXGISwapChain1** out) {
    const HRESULT hr = g_joinCreateForHwnd(factory, device, window, desc, fullscreen, output, out);
    if (SUCCEEDED(hr) && out) JoinSwapChain(device, *out);
    return hr;
}

HRESULT STDMETHODCALLTYPE JoinCreateForCoreWindow(IDXGIFactory2* factory, IUnknown* device, IUnknown* window, const DXGI_SWAP_CHAIN_DESC1* desc,
                                                  IDXGIOutput* output, IDXGISwapChain1** out) {
    const HRESULT hr = g_joinCreateForCoreWindow(factory, device, window, desc, output, out);
    if (SUCCEEDED(hr) && out) JoinSwapChain(device, *out);
    return hr;
}

// A DXGI factory of the game's own dxgi.dll (no device, no swap chain): its swap
// chain functions. Each is hooked once; a later call tries only the ones that failed.
bool HookDxgiFactory() {
    IDXGIFactory1* factory = flatline::dxgijoin::NewFactory();
    if (!factory) return false;
    if (!g_joinCreate) HookNow(VTable(factory)[10], reinterpret_cast<void*>(&JoinCreateSwapChain), reinterpret_cast<void**>(&g_joinCreate));
    IDXGIFactory2* factory2{};
    if (SUCCEEDED(factory->QueryInterface(__uuidof(IDXGIFactory2), reinterpret_cast<void**>(&factory2))) && factory2) {
        if (!g_joinCreateForHwnd) HookNow(VTable(factory2)[15], reinterpret_cast<void*>(&JoinCreateForHwnd), reinterpret_cast<void**>(&g_joinCreateForHwnd));
        if (!g_joinCreateForCoreWindow) HookNow(VTable(factory2)[16], reinterpret_cast<void*>(&JoinCreateForCoreWindow), reinterpret_cast<void**>(&g_joinCreateForCoreWindow));
        factory2->Release();
    }
    factory->Release();
    return g_joinCreate || g_joinCreateForHwnd;
}

// Direct3D 9: a throwaway device of each kind (plain and Ex), whose Present
// functions are the ones every Direct3D 9 device in the process uses.
bool HookD3D9() {
    HMODULE d3d9 = GetModuleHandleW(L"d3d9.dll");
    if (!d3d9) return false;
    using CreateFn = IDirect3D9*(WINAPI*)(UINT);
    using CreateExFn = HRESULT(WINAPI*)(UINT, IDirect3D9Ex**);
    auto create = reinterpret_cast<CreateFn>(GetProcAddress(d3d9, "Direct3DCreate9"));
    auto createEx = reinterpret_cast<CreateExFn>(GetProcAddress(d3d9, "Direct3DCreate9Ex"));
    HWND window = CreateDummyWindow();
    if (!window) return false;
    D3DPRESENT_PARAMETERS params{};
    params.Windowed = TRUE;
    params.SwapEffect = D3DSWAPEFFECT_DISCARD;
    params.BackBufferFormat = D3DFMT_UNKNOWN;
    params.BackBufferWidth = 64;
    params.BackBufferHeight = 64;
    params.hDeviceWindow = window;
    const DWORD flags = D3DCREATE_SOFTWARE_VERTEXPROCESSING | D3DCREATE_NOWINDOWCHANGES | D3DCREATE_DISABLE_DRIVER_MANAGEMENT;
    bool ok = false;
    auto hookDevice = [&](IDirect3DDevice9* device, bool ex) {
        flatline::motion::d3d9::InstallDevice(device, ex, &HookNow);
        ok = AddHook(VTable(device)[17], kD3D9PresentDetours, g_d3d9PresentTarget, reinterpret_cast<void**>(g_d3d9Present)) || ok;
        if (ex) ok = AddHook(VTable(device)[121], kD3D9PresentExDetours, g_d3d9PresentExTarget, reinterpret_cast<void**>(g_d3d9PresentEx)) || ok;
        IDirect3DSwapChain9* swapChain{};
        if (SUCCEEDED(device->GetSwapChain(0, &swapChain)) && swapChain) {
            ok = AddHook(VTable(swapChain)[3], kD3D9SwapPresentDetours, g_d3d9SwapPresentTarget, reinterpret_cast<void**>(g_d3d9SwapPresent)) || ok;
            swapChain->Release();
        }
    };
    if (createEx) {
        IDirect3D9Ex* d3d{};
        if (SUCCEEDED(createEx(D3D_SDK_VERSION, &d3d)) && d3d) {
            flatline::motion::d3d9::InstallFactory(d3d, true, &HookNow);
            IDirect3DDevice9Ex* device{};
            if (SUCCEEDED(d3d->CreateDeviceEx(D3DADAPTER_DEFAULT, D3DDEVTYPE_HAL, window, flags, &params, nullptr, &device)) && device) {
                hookDevice(device, true);
                device->Release();
            }
            d3d->Release();
        }
    }
    if (create) {
        if (IDirect3D9* d3d = create(D3D_SDK_VERSION)) {
            flatline::motion::d3d9::InstallFactory(d3d, false, &HookNow);
            IDirect3DDevice9* device{};
            D3DPRESENT_PARAMETERS legacy = params;
            if (SUCCEEDED(d3d->CreateDevice(D3DADAPTER_DEFAULT, D3DDEVTYPE_HAL, window, flags, &legacy, &device)) && device) {
                hookDevice(device, false);
                device->Release();
            }
            d3d->Release();
        }
    }
    DestroyWindow(window);
    return ok;
}

// Vulkan: the loader's exported vkQueuePresentKHR (games that link it), and the
// function vkGetDeviceProcAddr hands out (games that look it up, most of them).
// The second is found through a throwaway device; every device in the process
// with the same driver and layers dispatches to the same function.
// Motion clarity also needs to see the game set its graphics up (Vulkan
// devices and swap chains, Direct3D 9 devices and their Resets): those hooks
// turn on at once, so a game that is starting is seen from its first device.
bool HookNow(void* target, void* detour, void** original) {
    if (!target) return false;
    AcquireSRWLockExclusive(&g_hookLock);
    MH_STATUS status = MH_CreateHook(target, detour, original);
    if (status == MH_OK) {
        status = MH_EnableHook(target);
        if (status != MH_OK) MH_RemoveHook(target);
    }
    ReleaseSRWLockExclusive(&g_hookLock);
    if (status == MH_OK) PinModuleOf(target);
    return status == MH_OK;
}

// A device's own vkQueuePresentKHR (from the game's vkCreateDevice).
bool VkHookPresent(void* target) {
    if (!target) return false;
    if (!AddHook(target, kVkPresentDetours, g_vkPresentTarget, reinterpret_cast<void**>(g_vkPresent), kVkSlots)) {
        if (g_block) g_block->error = g_lastError ? g_lastError : 0x464C0100;   // MinHook couldn't hook it, or no free slot (the app's details).
        return false;
    }
    const MH_STATUS status = MH_EnableHook(target);
    if (status != MH_OK && status != MH_ERROR_ENABLED && g_block) g_block->error = 0x464C0200 | (static_cast<int32_t>(status) & 0xFF);
    return status == MH_OK || status == MH_ERROR_ENABLED;
}

// Without this, its successor would run without the cap for half a second (TakesPacing).
void VkChainOver(VkSwapchainKHR chain) {
    void* paced = VkKey(chain);
    g_primarySwapChain.compare_exchange_strong(paced, nullptr);
}

bool HookVulkan() {
    HMODULE vulkan = GetModuleHandleW(L"vulkan-1.dll");
    if (!vulkan) return false;
    flatline::motion::vulkan::Install(vulkan, &HookNow, &VkHookPresent, &VkChainOver);
    bool ok = false;
    if (void* exported = reinterpret_cast<void*>(GetProcAddress(vulkan, "vkQueuePresentKHR")))
        ok = AddHook(exported, kVkPresentDetours, g_vkPresentTarget, reinterpret_cast<void**>(g_vkPresent), kVkSlots);
    auto getInstanceProc = reinterpret_cast<PFN_vkGetInstanceProcAddr>(GetProcAddress(vulkan, "vkGetInstanceProcAddr"));
    if (!getInstanceProc) return ok;
    auto createInstance = reinterpret_cast<PFN_vkCreateInstance>(getInstanceProc(nullptr, "vkCreateInstance"));
    if (!createInstance) return ok;
    VkApplicationInfo app{VK_STRUCTURE_TYPE_APPLICATION_INFO};
    app.pApplicationName = "FlatlinePacer";
    app.apiVersion = VK_API_VERSION_1_0;
    VkInstanceCreateInfo instanceInfo{VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO};
    instanceInfo.pApplicationInfo = &app;
    VkInstance instance{};
    if (createInstance(&instanceInfo, nullptr, &instance) != VK_SUCCESS || !instance) { if (g_block) g_block->motionSetup |= 0x1000u; return ok; }
    auto destroyInstance = reinterpret_cast<PFN_vkDestroyInstance>(getInstanceProc(instance, "vkDestroyInstance"));
    auto enumerate = reinterpret_cast<PFN_vkEnumeratePhysicalDevices>(getInstanceProc(instance, "vkEnumeratePhysicalDevices"));
    auto queueFamilies = reinterpret_cast<PFN_vkGetPhysicalDeviceQueueFamilyProperties>(getInstanceProc(instance, "vkGetPhysicalDeviceQueueFamilyProperties"));
    auto createDevice = reinterpret_cast<PFN_vkCreateDevice>(getInstanceProc(instance, "vkCreateDevice"));
    auto getDeviceProc = reinterpret_cast<PFN_vkGetDeviceProcAddr>(getInstanceProc(instance, "vkGetDeviceProcAddr"));
    if (enumerate && queueFamilies && createDevice && getDeviceProc) {
        uint32_t count = 0;
        enumerate(instance, &count, nullptr);
        VkPhysicalDevice physical[8]{};
        count = std::min<uint32_t>(count, 8);
        if (count && enumerate(instance, &count, physical) >= VK_SUCCESS) {
            // Each GPU's driver may have its own function: hook up to two.
            for (uint32_t i = 0; i < count; ++i) {
                uint32_t families = 0;
                queueFamilies(physical[i], &families, nullptr);
                if (!families) continue;
                const float priority = 1.0f;
                VkDeviceQueueCreateInfo queueInfo{VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO};
                queueInfo.queueFamilyIndex = 0;
                queueInfo.queueCount = 1;
                queueInfo.pQueuePriorities = &priority;
                const char* extensions[]{VK_KHR_SWAPCHAIN_EXTENSION_NAME};
                VkDeviceCreateInfo deviceInfo{VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO};
                deviceInfo.queueCreateInfoCount = 1;
                deviceInfo.pQueueCreateInfos = &queueInfo;
                deviceInfo.enabledExtensionCount = 1;
                deviceInfo.ppEnabledExtensionNames = extensions;
                VkDevice device{};
                const VkResult created = createDevice(physical[i], &deviceInfo, nullptr, &device);
                if (g_block) g_block->motionSetup |= created == VK_SUCCESS ? 0x100u : (0x200u | ((static_cast<uint32_t>(-created) & 0xFF) << 24));
                if (created != VK_SUCCESS || !device) continue;
                if (void* present = reinterpret_cast<void*>(getDeviceProc(device, "vkQueuePresentKHR"))) {
                    const bool hooked = AddHook(present, kVkPresentDetours, g_vkPresentTarget, reinterpret_cast<void**>(g_vkPresent), kVkSlots);
                    if (g_block) g_block->motionSetup |= hooked ? 0x400u : (0x800u | ((static_cast<uint32_t>(g_lastError) & 0xFF) << 16));
                    ok = hooked || ok;
                }
                if (auto destroyDevice = reinterpret_cast<PFN_vkDestroyDevice>(getDeviceProc(device, "vkDestroyDevice"))) destroyDevice(device, nullptr);
            }
        }
    }
    if (destroyInstance) destroyInstance(instance, nullptr);
    return ok;
}

bool HookOpenGl() {
    if (!GetModuleHandleW(L"opengl32.dll")) return false;
    if (g_swapBuffers) return true;
    const MH_STATUS status = MH_CreateHookApi(L"opengl32", "wglSwapBuffers", reinterpret_cast<void*>(&HookSwapBuffers), reinterpret_cast<void**>(&g_swapBuffers));
    if (status != MH_OK) { g_lastError = 0x4D480000 | status; return false; }
    PinModuleOf(reinterpret_cast<void*>(GetProcAddress(GetModuleHandleW(L"opengl32.dll"), "wglSwapBuffers")));
    return true;
}

// ---------------------------------------------------------------------------
// Upscaler readout (64-bit only): the size the game renders at, the size the
// upscaler outputs, the quality mode and DLSS's preset hint. Read from the
// game's own calls into NVIDIA's NGX runtime (_nvngx.dll, used by every DLSS
// game, Streamline included) and Intel's libxess.dll (Direct3D 12). Hooks go in
// when either DLL loads; a loader notification wakes a thread that otherwise
// sleeps, so this costs nothing until a game uses an upscaler.
// ---------------------------------------------------------------------------

#if defined(_WIN64)

namespace ngx {

using Result = int;   // NVSDK_NGX_Result.
inline bool Ok(Result r) { return (static_cast<uint32_t>(r) & 0xFFF00000u) != 0xBAD00000u; }

struct Handle { unsigned int id; };

// Same declaration order as NVSDK_NGX_Parameter in nvsdk_ngx_defs.h, so the
// compiler lays out the same vtable (both sides are built with MSVC).
struct Parameter {
    virtual void Set(const char* name, unsigned long long value) = 0;
    virtual void Set(const char* name, float value) = 0;
    virtual void Set(const char* name, double value) = 0;
    virtual void Set(const char* name, unsigned int value) = 0;
    virtual void Set(const char* name, int value) = 0;
    virtual void Set(const char* name, ID3D11Resource* value) = 0;
    virtual void Set(const char* name, ID3D12Resource* value) = 0;
    virtual void Set(const char* name, void* value) = 0;
    virtual Result Get(const char* name, unsigned long long* value) const = 0;
    virtual Result Get(const char* name, float* value) const = 0;
    virtual Result Get(const char* name, double* value) const = 0;
    virtual Result Get(const char* name, unsigned int* value) const = 0;
    virtual Result Get(const char* name, int* value) const = 0;
    virtual Result Get(const char* name, ID3D11Resource** value) const = 0;
    virtual Result Get(const char* name, ID3D12Resource** value) const = 0;
    virtual Result Get(const char* name, void** value) const = 0;
    virtual void Reset() = 0;
};

constexpr int kSuperSampling = 1;          // NVSDK_NGX_Feature_SuperSampling.
constexpr int kRayReconstruction = 13;     // NVSDK_NGX_Feature_RayReconstruction.

bool g_broken = false;   // A read faulted: stop reading, never risk the game.

unsigned int GetValue(const Parameter* parameters, const char* name, bool* found = nullptr) {
    unsigned int value = 0;
    bool ok = false;
    if (!parameters || g_broken) return 0;
#if defined(_MSC_VER)
    __try {
        ok = Ok(parameters->Get(name, &value));
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        g_broken = true;
        ok = false;
    }
#else
    ok = Ok(parameters->Get(name, &value));
#endif
    if (!ok) value = 0;
    if (found) *found = ok;
    return value;
}

struct Feature {
    unsigned int id = 0;
    int kind = 0;            // kPacerUpscalerDlss or kPacerUpscalerDlssRr.
    int32_t quality = 0;     // PacerQuality DLSS was given.
    bool translated = false; // A mod turned the game's FSR into this DLSS.
    int32_t preset = -1;
    unsigned int width = 0, height = 0, outWidth = 0, outHeight = 0;
    bool used = false;
};

SRWLOCK g_featureLock = SRWLOCK_INIT;
Feature g_features[16];
unsigned int g_nextFeature = 0;

const char* PresetKey(int kind, int32_t quality) {
    const bool rr = kind == core::kPacerUpscalerDlssRr;
    switch (quality) {
    case core::kPacerQualityNative: return rr ? "RayReconstruction.Hint.Render.Preset.DLAA" : "DLSS.Hint.Render.Preset.DLAA";
    case core::kPacerQualityUltraQuality: return rr ? "RayReconstruction.Hint.Render.Preset.UltraQuality" : "DLSS.Hint.Render.Preset.UltraQuality";
    case core::kPacerQualityQuality: return rr ? "RayReconstruction.Hint.Render.Preset.Quality" : "DLSS.Hint.Render.Preset.Quality";
    case core::kPacerQualityBalanced: return rr ? "RayReconstruction.Hint.Render.Preset.Balanced" : "DLSS.Hint.Render.Preset.Balanced";
    case core::kPacerQualityPerformance: return rr ? "RayReconstruction.Hint.Render.Preset.Performance" : "DLSS.Hint.Render.Preset.Performance";
    case core::kPacerQualityUltraPerformance: return rr ? "RayReconstruction.Hint.Render.Preset.UltraPerformance" : "DLSS.Hint.Render.Preset.UltraPerformance";
    default: return nullptr;
    }
}

// Reads what the game set when it created (or now evaluates) a DLSS feature.
Feature Describe(unsigned int id, int kind, const Parameter* parameters) {
    Feature f;
    f.id = id;
    f.kind = kind;
    f.used = true;
    bool found = false;
    const unsigned int quality = GetValue(parameters, "PerfQualityValue", &found);
    f.quality = found ? core::PacerQualityFromNgx(static_cast<int32_t>(quality)) : core::kPacerQualityUnknown;
    f.width = GetValue(parameters, "Width");
    f.height = GetValue(parameters, "Height");
    f.outWidth = GetValue(parameters, "OutWidth");
    f.outHeight = GetValue(parameters, "OutHeight");
    if (const char* key = PresetKey(kind, f.quality)) {
        const unsigned int preset = GetValue(parameters, key, &found);
        f.preset = found ? core::DlssPresetHint(preset) : 0;
    }
    return f;
}

void Remember(const Feature& f) {
    AcquireSRWLockExclusive(&g_featureLock);
    Feature* slot = nullptr;
    for (auto& existing : g_features) if (existing.used && existing.id == f.id) slot = &existing;
    if (!slot) slot = &g_features[g_nextFeature++ % std::size(g_features)];
    *slot = f;
    ReleaseSRWLockExclusive(&g_featureLock);
}

bool Find(unsigned int id, Feature& out) {
    AcquireSRWLockShared(&g_featureLock);
    bool found = false;
    for (const auto& f : g_features) if (f.used && f.id == id) { out = f; found = true; break; }
    ReleaseSRWLockShared(&g_featureLock);
    return found;
}

bool Plausible(unsigned int w, unsigned int h) { return w >= 16 && h >= 16 && w <= 16384 && h <= 16384; }

void Publish(uint32_t kind, int32_t quality, int32_t preset, unsigned int w, unsigned int h, unsigned int outW, unsigned int outH) {
    core::PacerBlock* block = g_block;
    if (!block) return;
    if (block->upscaler != kind) block->upscaler = kind;
    if (block->upscalerQuality != quality) block->upscalerQuality = quality;
    if (block->upscalerPreset != preset) block->upscalerPreset = preset;
    if (Plausible(w, h)) {
        if (block->renderWidth != w) block->renderWidth = w;
        if (block->renderHeight != h) block->renderHeight = h;
    }
    if (Plausible(outW, outH)) {
        if (block->outputWidth != outW) block->outputWidth = outW;
        if (block->outputHeight != outH) block->outputHeight = outH;
    }
    block->upscaleTickMs = GetTickCount64();
}

void OnCreate(Result result, int feature, const Parameter* parameters, Handle** handle) {
    if (!Ok(result) || !handle || !*handle) return;
    if (feature != kSuperSampling && feature != kRayReconstruction) return;
    Remember(Describe((*handle)->id, feature == kSuperSampling ? core::kPacerUpscalerDlss : core::kPacerUpscalerDlssRr, parameters));
}

void OnEvaluate(const Handle* handle, const Parameter* parameters) {
    if (!handle || !parameters || g_broken) return;
    Feature f;
    if (!Find(handle->id, f)) {
        // Created before the hook went in. Only DLSS features carry a quality
        // mode, which keeps frame generation and other features out.
        bool found = false;
        GetValue(parameters, "PerfQualityValue", &found);
        if (!found) return;
        f = Describe(handle->id, core::kPacerUpscalerDlss, parameters);
        Remember(f);
    }
    unsigned int w = GetValue(parameters, "DLSS.Render.Subrect.Dimensions.Width");
    unsigned int h = GetValue(parameters, "DLSS.Render.Subrect.Dimensions.Height");
    if (!Plausible(w, h)) { w = f.width; h = f.height; }
    if (!f.translated) {
        // OptiScaler hands over FSR's camera values, which no DLSS game sets, from the first frame on.
        GetValue(parameters, "FSR.cameraNear", &f.translated);
        if (f.translated) Remember(f);
    }
    if (core::PacerBlock* block = g_block) {
        block->upscalerGivenQuality = f.quality;
        block->upscalerTranslated = f.translated ? 1u : 0u;
    }
    Publish(static_cast<uint32_t>(f.kind), core::ShownDlssQuality(f.quality, f.translated, w, f.outWidth), f.preset, w, h, f.outWidth, f.outHeight);
}

using CreateFn = Result(*)(void*, int, Parameter*, Handle**);
using Create1Fn = Result(*)(void*, void*, int, Parameter*, Handle**);
using EvaluateFn = Result(*)(void*, const Handle*, const Parameter*, void*);

constexpr int kHookSlots = 24;
void* g_original[kHookSlots]{};
void* g_target[kHookSlots]{};
int g_hookCount = 0;

template <int N> Result CreateDetour(void* context, int feature, Parameter* parameters, Handle** handle) {
    const Result r = reinterpret_cast<CreateFn>(g_original[N])(context, feature, parameters, handle);
    OnCreate(r, feature, parameters, handle);
    return r;
}
template <int N> Result Create1Detour(void* device, void* context, int feature, Parameter* parameters, Handle** handle) {
    const Result r = reinterpret_cast<Create1Fn>(g_original[N])(device, context, feature, parameters, handle);
    OnCreate(r, feature, parameters, handle);
    return r;
}
template <int N> Result EvaluateDetour(void* context, const Handle* handle, const Parameter* parameters, void* callback) {
    OnEvaluate(handle, parameters);
    return reinterpret_cast<EvaluateFn>(g_original[N])(context, handle, parameters, callback);
}

template <int... I>
constexpr std::array<void*, sizeof...(I)> CreateTable(std::integer_sequence<int, I...>) { return {reinterpret_cast<void*>(&CreateDetour<I>)...}; }
template <int... I>
constexpr std::array<void*, sizeof...(I)> Create1Table(std::integer_sequence<int, I...>) { return {reinterpret_cast<void*>(&Create1Detour<I>)...}; }
template <int... I>
constexpr std::array<void*, sizeof...(I)> EvaluateTable(std::integer_sequence<int, I...>) { return {reinterpret_cast<void*>(&EvaluateDetour<I>)...}; }

const auto kCreateDetours = CreateTable(std::make_integer_sequence<int, kHookSlots>{});
const auto kCreate1Detours = Create1Table(std::make_integer_sequence<int, kHookSlots>{});
const auto kEvaluateDetours = EvaluateTable(std::make_integer_sequence<int, kHookSlots>{});

enum class Kind { Create, Create1, Evaluate };

bool HookExport(HMODULE module, const char* name, Kind kind) {
    void* target = reinterpret_cast<void*>(GetProcAddress(module, name));
    if (!target) return false;
    for (int i = 0; i < g_hookCount; ++i) if (g_target[i] == target) return true;
    if (g_hookCount >= kHookSlots) return false;
    const int slot = g_hookCount;
    const auto& table = kind == Kind::Create ? kCreateDetours : kind == Kind::Create1 ? kCreate1Detours : kEvaluateDetours;
    if (MH_CreateHook(target, table[static_cast<size_t>(slot)], &g_original[slot]) != MH_OK) return false;
    if (MH_EnableHook(target) != MH_OK) { MH_RemoveHook(target); return false; }
    PinModuleOf(target);
    g_target[slot] = target;
    ++g_hookCount;
    return true;
}

bool HookModule(HMODULE module) {
    bool ok = false;
    for (const char* name : {"NVSDK_NGX_D3D12_CreateFeature", "NVSDK_NGX_D3D11_CreateFeature", "NVSDK_NGX_VULKAN_CreateFeature"})
        ok = HookExport(module, name, Kind::Create) || ok;
    ok = HookExport(module, "NVSDK_NGX_VULKAN_CreateFeature1", Kind::Create1) || ok;
    for (const char* name : {"NVSDK_NGX_D3D12_EvaluateFeature", "NVSDK_NGX_D3D12_EvaluateFeature_C", "NVSDK_NGX_D3D11_EvaluateFeature",
                             "NVSDK_NGX_D3D11_EvaluateFeature_C", "NVSDK_NGX_VULKAN_EvaluateFeature", "NVSDK_NGX_VULKAN_EvaluateFeature_C"})
        ok = HookExport(module, name, Kind::Evaluate) || ok;
    return ok;
}

} // namespace ngx

namespace xess {

using Result = int;   // xess_result_t; 0 = success.
struct Size2d { uint32_t x, y; };
// Leading fields of xess_d3d12_init_params_t and xess_d3d12_execute_params_t.
struct InitParams { Size2d outputResolution; int32_t qualitySetting; uint32_t initFlags; };
struct ExecuteParams {
    void* textures[6];   // Color, velocity, depth, exposure scale, responsive mask, output.
    float jitterX, jitterY, exposureScale;
    uint32_t resetHistory;
    uint32_t inputWidth;
    uint32_t inputHeight;
};

using InitFn = Result(*)(void*, const InitParams*);
using ExecuteFn = Result(*)(void*, void*, const ExecuteParams*);
InitFn g_init{};
ExecuteFn g_execute{};
void* g_initTarget{};
void* g_executeTarget{};
std::atomic<int32_t> g_quality{0};
std::atomic<uint32_t> g_outW{0}, g_outH{0};

Result InitDetour(void* context, const InitParams* params) {
    const Result r = g_init(context, params);
    if (r == 0 && params) {
        g_quality = core::PacerQualityFromXess(params->qualitySetting);
        g_outW = params->outputResolution.x;
        g_outH = params->outputResolution.y;
    }
    return r;
}

Result ExecuteDetour(void* context, void* commandList, const ExecuteParams* params) {
    if (params) ngx::Publish(core::kPacerUpscalerXess, g_quality, -1, params->inputWidth, params->inputHeight, g_outW, g_outH);
    return g_execute(context, commandList, params);
}

bool Hook(HMODULE module) {
    bool ok = g_executeTarget != nullptr;
    if (!g_initTarget) {
        if (void* target = reinterpret_cast<void*>(GetProcAddress(module, "xessD3D12Init"));
            target && MH_CreateHook(target, reinterpret_cast<void*>(&InitDetour), reinterpret_cast<void**>(&g_init)) == MH_OK) {
            if (MH_EnableHook(target) == MH_OK) { g_initTarget = target; PinModuleOf(target); } else MH_RemoveHook(target);
        }
    }
    if (!g_executeTarget) {
        if (void* target = reinterpret_cast<void*>(GetProcAddress(module, "xessD3D12Execute"));
            target && MH_CreateHook(target, reinterpret_cast<void*>(&ExecuteDetour), reinterpret_cast<void**>(&g_execute)) == MH_OK) {
            if (MH_EnableHook(target) == MH_OK) { g_executeTarget = target; ok = true; PinModuleOf(target); } else MH_RemoveHook(target);
        }
    }
    return ok;
}

} // namespace xess

// Hooks whichever upscaler DLLs are loaded now. Runs on the watcher thread only.
void HookUpscalers() {
    uint32_t hooks = g_block ? g_block->upscalerHooks : 0;
    for (const wchar_t* name : {L"_nvngx.dll", L"nvngx.dll"})
        if (HMODULE module = GetModuleHandleW(name); module && ngx::HookModule(module)) hooks |= 1u;
    if (HMODULE module = GetModuleHandleW(L"libxess.dll"); module && xess::Hook(module)) hooks |= 2u;
    if (g_block) g_block->upscalerHooks = hooks;
}

#else
void HookUpscalers() {}
#endif

// ---------------------------------------------------------------------------
// DLLs the game loads after Flatline (it loads into games with a motion mode as
// they start, before most of their graphics DLLs): a loader notification wakes a
// thread that otherwise sleeps, which then hooks what is new.
// ---------------------------------------------------------------------------

struct LdrString { USHORT length; USHORT maximumLength; PWSTR buffer; };
struct LdrNotification { ULONG flags; const LdrString* fullName; const LdrString* baseName; void* base; ULONG size; };
using LdrCallback = VOID(CALLBACK*)(ULONG reason, const LdrNotification* data, void* context);
using LdrRegisterFn = LONG(NTAPI*)(ULONG flags, LdrCallback callback, void* context, void** cookie);

HANDLE g_loadEvent{};
HANDLE g_wakeEvent{};          // 1.43: set by the app after it changes a setting that needs hooks.
uint32_t g_apis = 0;          // Hooked so far (watcher thread only, after InstallHooks).
bool g_hooksReady = false;    // MinHook is set up.

bool IsDll(const LdrString* name, const wchar_t* dll) {
    const size_t length = wcslen(dll);
    return name && name->buffer && name->length / sizeof(wchar_t) == length && _wcsnicmp(name->buffer, dll, length) == 0;
}

constexpr const wchar_t* kDirect3DDlls[]{L"d3d10.dll", L"d3d10_1.dll", L"d3d11.dll", L"d3d12.dll"};

bool IsWatchedDll(const LdrString* name) {
    for (const wchar_t* candidate : {L"_nvngx.dll", L"nvngx.dll", L"libxess.dll", L"vulkan-1.dll", L"d3d9.dll", L"opengl32.dll", L"dxgi.dll"})
        if (IsDll(name, candidate)) return true;
    for (const wchar_t* candidate : kDirect3DDlls) if (IsDll(name, candidate)) return true;
    return false;
}

// Runs under the loader lock, before the game can call the DLL: only signal the watcher and hold the game's first device.
VOID CALLBACK OnDllNotification(ULONG reason, const LdrNotification* data, void*) {
    if (reason != 1 || !data || !IsWatchedDll(data->baseName) || !g_loadEvent) return;
    const auto module = static_cast<HMODULE>(data->base);
    for (const wchar_t* dll : kDirect3DDlls) if (IsDll(data->baseName, dll)) flatline::sdrhdr::HoldGame(&HookNow, dll, module);
    if (IsDll(data->baseName, L"vulkan-1.dll")) {
        flatline::sdrhdr::vulkan::HoldGame(module, &HookNow);
        // 2.22: NVIDIA pacing has to see the game make its device, so these don't wait for the watcher. 2.24: so has motion clarity.
        // 2.26: and Hide tearing its first swap chain.
        if (g_block && (g_block->driverPacing == static_cast<int32_t>(core::DriverPacingRequest::On) || g_block->tearHide || flatline::motion::Enabled())) flatline::motion::vulkan::Install(module, &HookNow, &VkHookPresent, &VkChainOver);
    }
    SetEvent(g_loadEvent);
}

// Hooks each graphics API whose DLL is loaded and isn't hooked yet.
void HookGraphics() {
    if (!g_hooksReady) return;
    for (const wchar_t* dll : kDirect3DDlls)   // Loaded before Flatline came.
        if (const HMODULE module = GetModuleHandleW(dll)) flatline::sdrhdr::HoldGame(&HookNow, dll, module);
    const HMODULE vulkan = GetModuleHandleW(L"vulkan-1.dll");   // One that loads from here on is for the next round.
    flatline::sdrhdr::vulkan::HoldGame(vulkan, &HookNow);
    struct Go { bool vulkan; ~Go() { flatline::sdrhdr::LetGameGo(); if (vulkan) flatline::sdrhdr::vulkan::LetGameGo(); } } go{vulkan != nullptr};   // However this ends.
    uint32_t added = 0;
    if (!(g_apis & core::kPacerApiDxgi) && GetModuleHandleW(L"dxgi.dll")) {
        wchar_t wrapper[32]{};
        if (flatline::dxgijoin::CreationWrapped(wrapper, std::size(wrapper))) {
            if (g_block) {
                wcsncpy_s(g_block->dxgiWrapper, wrapper, _TRUNCATE);
                g_block->dxgiJoin = core::kDxgiJoinWaiting;
            }
            if (HookDxgiFactory()) added |= core::kPacerApiDxgi;
        } else {
            const bool viaD3D11 = HookDxgiThroughD3D11();
            const bool viaD3D12 = HookDxgiThroughD3D12();
            if (viaD3D11 || viaD3D12) added |= core::kPacerApiDxgi;
        }
    }
    if (!(g_apis & core::kPacerApiD3D9) && HookD3D9()) added |= core::kPacerApiD3D9;
    if (!(g_apis & core::kPacerApiOpenGl) && HookOpenGl()) added |= core::kPacerApiOpenGl;
    if (!(g_apis & core::kPacerApiVulkan) && HookVulkan()) added |= core::kPacerApiVulkan;
    // 1.43: SDR to HDR's hooks, only once the app turns it on for this game.
    const bool sdrHdr = flatline::sdrhdr::Wanted() && !flatline::sdrhdr::Installed() && flatline::sdrhdr::Install(&AddSdrHdrHook);
    if (!added && !sdrHdr) return;
    AcquireSRWLockExclusive(&g_hookLock);
    const MH_STATUS enabled = MH_EnableHook(MH_ALL_HOOKS);
    ReleaseSRWLockExclusive(&g_hookLock);
    if (enabled != MH_OK) return;
    g_apis |= added;
    if (g_block) {
        g_block->apis = g_apis;
        g_block->error = 0;
        g_block->state = static_cast<int32_t>(core::PacerState::Ready);
    }
}

// Listens for DLL loads (before the first look, so none is missed).
void StartLoadWatch() {
    g_loadEvent = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    if (!g_loadEvent) return;
    wchar_t wake[64]{};
    swprintf(wake, std::size(wake), L"%ls%lu", core::kPacerWakePrefix, GetCurrentProcessId());
    g_wakeEvent = CreateEventW(nullptr, FALSE, FALSE, wake);
    if (HMODULE ntdll = GetModuleHandleW(L"ntdll.dll")) {
        if (auto reg = reinterpret_cast<LdrRegisterFn>(GetProcAddress(ntdll, "LdrRegisterDllNotification"))) {
            void* cookie = nullptr;
            reg(0, &OnDllNotification, nullptr, &cookie);
        }
    }
}

void MotionWait(int64_t deadline) { g_waiter.WaitUntil(deadline); }

DWORD WINAPI InstallHooks(void*) {
    static core::FramePacer pacer(g_qpcFrequency);
    g_pacer = &pacer;
    static core::LeadEstimator lead(g_qpcFrequency);
    g_lead = &lead;
    static core::GpuQueueEstimator gpuCut(g_qpcFrequency);
    g_gpuCut = &gpuCut;
    static core::LoadCap loadCap(g_qpcFrequency);
    g_loadCap = &loadCap;
    static core::TearHider hider(g_qpcFrequency);
    g_hider = &hider;
    flatline::motion::Host host;
    host.block = g_block;
    host.qpcFrequency = g_qpcFrequency;
    host.waitUntil = &MotionWait;
    flatline::motion::Init(host);
    flatline::sdrhdr::Init(g_block);
    const MH_STATUS init = MH_Initialize();
    if (init == MH_OK || init == MH_ERROR_ALREADY_INITIALIZED) {
        g_hooksReady = true;
        StartLoadWatch();
        HookGraphics();
        HookUpscalers();
        // Nothing to hook yet (Flatline came first): Ready; APIs are added as they load.
        if (g_block && !g_apis) { g_block->apis = 0; g_block->error = 0; g_block->state = static_cast<int32_t>(core::PacerState::Ready); }
        // This thread then sleeps until the game loads a DLL Flatline hooks.
        while (g_loadEvent) {
            const HANDLE events[2]{g_loadEvent, g_wakeEvent};
            WaitForMultipleObjects(g_wakeEvent ? 2 : 1, events, FALSE, INFINITE);
            HookGraphics();
            HookUpscalers();
        }
    } else {
        g_lastError = 0x4D480000 | init;
        if (g_block) {
            g_block->apis = 0;
            g_block->error = g_lastError;
            g_block->state = static_cast<int32_t>(core::PacerState::Failed);
        }
    }
    return 0;
}

void CreateBlock() {
    wchar_t name[64]{};
    swprintf(name, std::size(name), L"%ls%lu", core::kPacerBlockPrefix, GetCurrentProcessId());
    g_mapping = CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0, sizeof(core::PacerBlock), name);
    if (!g_mapping) return;
    const bool existed = GetLastError() == ERROR_ALREADY_EXISTS;
    g_block = static_cast<core::PacerBlock*>(MapViewOfFile(g_mapping, FILE_MAP_ALL_ACCESS, 0, 0, sizeof(core::PacerBlock)));
    if (!g_block) return;
    if (!existed) {
        ZeroMemory(g_block, sizeof(core::PacerBlock));
        g_block->pacingPoint = static_cast<int32_t>(core::PacingPoint::Smooth);
        g_block->ramp = 1;
        const auto asked = [&](const wchar_t* prefix) {
            swprintf(name, std::size(name), L"%ls%lu", prefix, GetCurrentProcessId());
            const HANDLE event = OpenEventW(SYNCHRONIZE, FALSE, name);
            const bool there = event || GetLastError() == ERROR_ACCESS_DENIED;   // It is the elevated app's: being there says it.
            if (event) CloseHandle(event);
            return there;
        };
        if (asked(core::kPacerHdrPrefix)) {
            g_block->sdrHdrOn = 1;
            flatline::sdrhdr::AllowHold();
        }
        if (asked(core::kPacerNvidiaPrefix)) g_block->driverPacing = static_cast<int32_t>(core::DriverPacingRequest::On);
        if (asked(core::kPacerTearPrefix)) g_block->tearHide = static_cast<int32_t>(core::TearHideWay::WholeFrames);
    }
    g_block->protocol = core::kPacerProtocol;
    g_block->dllVersion = FLATLINE_VERSION_MAJOR * 10000 + FLATLINE_VERSION_MINOR * 100;
    g_block->state = static_cast<int32_t>(core::PacerState::Loading);
    g_block->hdrColorSpace = core::kColorSpaceUnknown;
    g_block->magic = core::kPacerMagic;
}

} // namespace

BOOL APIENTRY DllMain(HMODULE module, DWORD reason, LPVOID) {
    if (reason == DLL_PROCESS_ATTACH) {
        g_module = module;
        DisableThreadLibraryCalls(module);
        // Stay loaded for the life of the game: hooks point into this DLL.
        HMODULE pinned{};
        GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_PIN, reinterpret_cast<LPCWSTR>(&DllMain), &pinned);
        LARGE_INTEGER frequency{};
        if (QueryPerformanceFrequency(&frequency) && frequency.QuadPart > 0) g_qpcFrequency = frequency.QuadPart;
        CreateBlock();
        // Hooks need D3D11 and window calls, which must not run under the loader lock.
        if (HANDLE thread = CreateThread(nullptr, 0, InstallHooks, nullptr, 0, nullptr)) CloseHandle(thread);
        else if (g_block) { g_block->state = static_cast<int32_t>(core::PacerState::Failed); g_block->error = static_cast<int>(GetLastError()); }
    }
    return TRUE;
}
