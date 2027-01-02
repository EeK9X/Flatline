// FlatlinePacer.dll: motion clarity's presenter (see motion_presenter.h).
//
// Two threads meet here. The game's presenting thread runs Submit and the
// grabbers (its own device and context). The presenter thread runs Presenter
// (its own device, context, window and swap chain). They share, under g_lock:
// the logic (core::DisplayPacedMotion) and the ring of images, which live on
// the presenter's device (a Direct3D 11 device is free-threaded; only its
// context belongs to one thread) and are opened on the game's by handle.

#include "pacer/motion_presenter.h"

#include <d3d11_4.h>
#include <d3d12.h>
#include <dxgi1_6.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <cwchar>
#include <iterator>
#include <thread>
#include <utility>
#include <vector>

#include "core/hdr.h"
#include "core/hdr_fix.h"
#include "core/motion.h"
#include "core/osd_share.h"
#include "pacer/split_marks.h"
#include "core/refresh_pacing.h"
#include "core/steady_motion.h"
#include "core/strobe_guard.h"
#include "pacer/color_space.h"
#include "pacer/d3d_device.h"
#include "pacer/motion_loop.h"
#include "pacer/phosphor_link.h"
#include "pacer/sdr_hdr.h"
#include "pacer/steady_drawing.h"

namespace flatline::motion::presenter {
namespace {

namespace core = spikebuster::core;

template <class T> void SafeRelease(T*& p) { if (p) { p->Release(); p = nullptr; } }

const wchar_t kWindowClass[] = L"FlatlineMotionPresenter";
// Flatline.exe's own overlay window (the frame rate display): stays above the presenter's.
const wchar_t kOsdClass[] = L"Flatline.Overlay";

thread_local bool t_presenter = false;

// ---------------------------------------------------------------------------
// Shared between the game's thread and the presenter's.
// ---------------------------------------------------------------------------

SRWLOCK g_lock = SRWLOCK_INIT;
struct Lock {
    Lock() { AcquireSRWLockExclusive(&g_lock); }
    ~Lock() { ReleaseSRWLockExclusive(&g_lock); }
    Lock(const Lock&) = delete;
    Lock& operator=(const Lock&) = delete;
};

// The game's frames: images on the presenter's device, shared by handle.
struct Ring {
    uint32_t generation = 0;      // Bumped whenever the images are made again.
    UINT width = 0, height = 0;
    DXGI_FORMAT format = DXGI_FORMAT_UNKNOWN;   // The format that reads the game's raw values.
    int encoding = 0;             // 0 SDR gamma, 1 scRGB, 2 HDR10 PQ.
    double peakNits = 0, fullFrameNits = 0;
    ID3D11Texture2D* texture[kSlots]{};
    ID3D11ShaderResourceView* view[kSlots]{};
    HANDLE handle[kSlots]{};
    uint64_t lastRead[kSlots]{};  // The last picture the presenter drew from each image.
};

struct Shared {   // Under g_lock.
    core::DisplayPacedMotion logic;
    Ring ring;
    ID3D11Device* device = nullptr;   // The presenter's.
    HANDLE fenceHandle = nullptr;     // Its shared fence; null: none here (the game's thread waits for its copy instead).
    HWND gameWindow = nullptr;
    uint64_t copiesDone = UINT64_MAX; // How far the GPU has come with the frame copies, as the presenter last saw it.
    // 1.97, steady motion: when each frame shows the game's world (its own time), and what wakes the presenter for a new one.
    core::AdvanceClock clock;
    double own[kSlots]{};
    bool unfiltered[kSlots]{};        // 2.26: Grabber::unfiltered of each frame.
    HANDLE frameEvent = nullptr;
    ID3D11Fence* copyFence = nullptr; // The presenter's two, each with a reference of its own.
    ID3D11Fence* readFence = nullptr;
};
Shared g;

AdapterId g_adapter;   // The game's.

enum Phase : int { kNone, kStarting, kReady, kFailed };
std::atomic<int> g_phase{kNone};
std::atomic<bool> g_stop{false};
std::atomic<bool> g_active{false};       // The presenter is showing pictures: frames are handed over.
std::atomic<int64_t> g_lastSubmit{0};    // When the game last presented (QPC).
std::atomic<uint64_t> g_readsDone{0};    // Pictures the presenter's GPU work is finished for (without a read fence: Ring).
std::atomic<uint64_t> g_fenceValue{0};   // The shared fence's last value given out.
HANDLE g_thread = nullptr;
int32_t g_threadError = 0;               // Why the thread gave up (kFailed).
bool g_threadUnsupported = false;

// A failure on this swap chain: not tried again until the settings change.
bool g_failed = false;
uint32_t g_failedSequence = 0;
bool g_checkEnded = false;                  // The check of the display couldn't pass: not again until a mode is picked,
uint32_t g_checkPicks = 0;                  // PacerBlock::motionPicks when it ended.
core::StrobeGuard g_guard;                  // 1.89: the proof nothing strobes without; presenter thread only, its failures count for the whole game.
core::LandingCheck g_landing;               // 1.68: where each picture landed; presenter thread only, kept for the whole game (as the block's counters are).
int64_t g_landingTicks = 0;                 // 2.00: how long its pictures were on the screen (with G-SYNC or VRR their number doesn't tell).

// 1.63: why it is not showing, and which setup step failed, for the Motion tab
// and the report. Neither is cleared when motion clarity stops.
void NoteWait(core::MotionWait wait) {
    auto* b = HostInfo().block;
    if (!b) return;
    b->motionWait = static_cast<int32_t>(wait);
    if (wait != core::MotionWait::None) b->motionWaitSeen = b->motionWaitSeen | (1u << static_cast<uint32_t>(wait));
}

void NoteStep(core::MotionStep step, int32_t error) {
    auto* b = HostInfo().block;
    if (!b || step == core::MotionStep::None) return;
    b->motionStep = static_cast<int32_t>(step);
    b->motionStepError = error;
}

void ReleaseRing() {   // Lock held.
    for (int i = 0; i < kSlots; ++i) {
        SafeRelease(g.ring.view[i]);
        SafeRelease(g.ring.texture[i]);
        if (g.ring.handle[i]) { CloseHandle(g.ring.handle[i]); g.ring.handle[i] = nullptr; }
        g.ring.lastRead[i] = 0;
    }
    g.ring.width = g.ring.height = 0;
    g.ring.format = DXGI_FORMAT_UNKNOWN;
}

// Steady motion is chosen (1.97): every refresh shows a picture of its own and nothing is
// darkened, so neither the proof nor the app's word on strobing (CheckOnly) concerns it.
bool SteadyMode() {
    auto* b = HostInfo().block;
    return b && b->motionMode == static_cast<int32_t>(core::MotionMode::Steady);
}

// The game runs at a rate of its own, and each picture shown is one of its frames moved on to
// the refresh it shows on: steady motion, and black frames or CRT beam at any frame rate.
bool Advancing() {
    auto* b = HostInfo().block;
    return SteadyMode() || (b && b->motionAnyRate != 0 && !CheckOnly());
}

// The scan starts over (lock held). One place for it, so that every restart
// keeps what the process runs as. 1.64 check only: the game is never held for a
// scan that isn't shown, and every refresh shows the game's newest frame (no
// cycle of several refreshes).
void ResetLogic(double ratio) {
    const bool check = CheckOnly() || SteadyMode();
    g.clock.Reset(static_cast<double>(HostInfo().qpcFrequency));
    g.logic.Reset(check ? 1.0 : std::max(2.0, ratio), static_cast<double>(HostInfo().qpcFrequency), !check && !Advancing());
}

// Makes the ring for the game's frames (lock held). The images are shared by
// NT handle so that Direct3D 11 and Direct3D 12 games can both open them.
HRESULT MakeRing(UINT width, UINT height, DXGI_FORMAT format, int encoding, double peakNits, double fullFrameNits) {
    ReleaseRing();
    if (!g.device) return E_FAIL;
    D3D11_TEXTURE2D_DESC d{};
    d.Width = width; d.Height = height; d.MipLevels = 1; d.ArraySize = 1;
    d.Format = format; d.SampleDesc.Count = 1; d.Usage = D3D11_USAGE_DEFAULT;
    d.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET;
    d.MiscFlags = D3D11_RESOURCE_MISC_SHARED | D3D11_RESOURCE_MISC_SHARED_NTHANDLE;
    HRESULT hr = S_OK;
    for (int i = 0; i < kSlots && SUCCEEDED(hr); ++i) {
        IDXGIResource1* resource = nullptr;
        hr = g.device->CreateTexture2D(&d, nullptr, &g.ring.texture[i]);
        if (SUCCEEDED(hr)) hr = g.device->CreateShaderResourceView(g.ring.texture[i], nullptr, &g.ring.view[i]);
        if (SUCCEEDED(hr)) hr = g.ring.texture[i]->QueryInterface(__uuidof(IDXGIResource1), reinterpret_cast<void**>(&resource));
        if (SUCCEEDED(hr)) hr = resource->CreateSharedHandle(nullptr, DXGI_SHARED_RESOURCE_READ | DXGI_SHARED_RESOURCE_WRITE, nullptr, &g.ring.handle[i]);
        SafeRelease(resource);
    }
    if (FAILED(hr)) { ReleaseRing(); return hr; }
    g.ring.width = width; g.ring.height = height; g.ring.format = format;
    g.ring.encoding = encoding; g.ring.peakNits = peakNits; g.ring.fullFrameNits = fullFrameNits;
    ++g.ring.generation;
    // Frames still waiting were in the old images.
    ResetLogic(g.logic.Ratio());
    return S_OK;
}

// ---------------------------------------------------------------------------
// The presenter thread.
// ---------------------------------------------------------------------------

LRESULT CALLBACK WindowProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam) {
    switch (message) {
    case WM_NCHITTEST: return HTTRANSPARENT;
    case WM_MOUSEACTIVATE: return MA_NOACTIVATE;
    case WM_ERASEBKGND: return 1;
    default: return DefWindowProcW(window, message, wParam, lParam);
    }
}

class Presenter {
public:
    ~Presenter() { Destroy(); }
    bool Init();
    void Run();

    int32_t error = 0;
    bool unsupported = false;
    core::MotionStep m_step = core::MotionStep::OwnDevice;   // What is being set up now: Fail() reports it (1.63).

private:
    bool Fail(HRESULT hr, bool notSupported = false) {
        error = static_cast<int32_t>(FAILED(hr) ? hr : E_FAIL);
        unsupported = notSupported;
        NoteStep(m_step, error);
        return false;
    }
    void Destroy();
    void Pump();
    void Track(int64_t now);
    void Replan();
    bool Reconfigure();
    int Missed(int64_t wake);
    void SleepUntil(int64_t deadline);
    bool WaitForRefresh(int64_t turnStart);   // True: by the display's vblank signal.
    Params BuildParams(const core::RefreshPlan& plan, int64_t now);
    void Draw(const Params& params, ID3D11ShaderResourceView* const views[3], ID3D11RenderTargetView* target);
    void TellPhosphor(bool unfiltered);
    bool PresentStandby();
    void CompareNewest(int64_t until);
    void TakeCompared();
    void CompareUntil(int64_t deadline);
    double NextShown(int64_t now) const;
    double DrawingTicks() const;
    bool SteadyFits();
    int32_t GivenUp(int64_t now);
    void WriteProof();
    void TestFreeze();
    bool EnsureMeasure();
    bool Measure(const Params& params, ID3D11ShaderResourceView* view, float* bins);
    void Capture(const core::RefreshPlan& plan, int missed);
    bool SavePicture(ID3D11Texture2D* staging, int number);
    void SaveKept();
    void WriteBlock(const core::RefreshPlan& plan);
    void Show();
    void Hide(core::MotionState state, int32_t why = 0);
    void OpenOsd();
    bool MakeOsdDrawing();
    void TakeOsd();
    bool DrawOsd(ID3D11RenderTargetView* target);
    bool DrawLayer(ID3D11RenderTargetView* target, ID3D11ShaderResourceView* picture, float x, float y, float width, float height);
    void MakeSplitMarks();
    void DrawSplitMarks(ID3D11RenderTargetView* target);

    IDXGIFactory2* m_factory = nullptr;
    ID3D11Device* m_dev = nullptr;
    ID3D11DeviceContext* m_ctx = nullptr;
    ID3D11DeviceContext4* m_ctx4 = nullptr;
    IDXGIDevice1* m_dxgiDevice = nullptr;
    ID3D11Fence* m_copyFence = nullptr;   // Signaled by the game's device when a frame's copy is finished.
    ID3D11Fence* m_readFence = nullptr;   // Signaled by this device when a picture's drawing is finished.
    ID3D11VertexShader* m_vs = nullptr;
    ID3D11PixelShader* m_ps = nullptr;
    ID3D11PixelShader* m_ms = nullptr;    // Bright-scene guard (1.33).
    ID3D11Buffer* m_cb = nullptr;
    ID3D11Texture2D* m_measure = nullptr;
    ID3D11RenderTargetView* m_measureRtv = nullptr;
    ID3D11Texture2D* m_measureRead[3]{};
    UINT m_measureNext = 0;
    bool m_measureFailed = false;

    HWND m_window = nullptr;
    IDXGISwapChain1* m_swap = nullptr;
    ID3D11Texture2D* m_back = nullptr;
    ID3D11RenderTargetView* m_rtv = nullptr;
    // 1.89: the steady picture that waits behind each one (PresentStandby).
    ID3D11Texture2D* m_steady = nullptr;
    ID3D11RenderTargetView* m_steadyRtv = nullptr;
    bool m_standbyOut = false;   // It is waiting now.
    core::StandbyCheck m_standbyCheck;
    bool m_standbyFails = false; // The display kept showing them (StandbyCheck): none until the presenter starts again.
    UINT m_standbyShown = 0;     // The last one that went up, by its present count.
    uint32_t m_standbys = 0;     // How many went out: the display counts them as presents, but they aren't pictures.
    uint32_t m_generation = 0;
    bool m_resize = false;       // 2.26: asked to make the swap chain's buffers again (Pump).
    bool m_toldUnfiltered = false;   // What the swap chain says (TellPhosphor).
    bool m_phosphorHere = false;     // Its module that could filter this window is in the game.
    UINT m_width = 0, m_height = 0;
    DXGI_FORMAT m_format = DXGI_FORMAT_UNKNOWN;
    int m_encoding = 0;
    double m_peakNits = 0, m_fullFrameNits = 0;

    // The game's window and display.
    bool m_active = false, m_shown = false;
    RECT m_rect{};
    int64_t m_trackAt = 0, m_refreshAt = 0;
    double m_refreshHz = 0;
    double m_planRefresh = 0;   // The refresh rate the running plan was made for.
    HWND m_game = nullptr;

    // The plan.
    uint32_t m_sequence = 0;
    bool m_replan = true;
    core::MotionMode m_mode = core::MotionMode::Off;
    double m_ratio = 2.0;
    int m_latency = 0;                    // The device's frame latency as set last.
    core::RefreshClock m_clock;
    int64_t m_wake = 0, m_lastWake = 0;
    uint64_t m_picture = 0;
    double m_phase = 0;                   // LCD image-retention guard, per cycle.
    core::AblSmoother m_abl;
    double m_ablTarget = 1.0;
    bool m_ablHave = false;
    int32_t m_ablBudget = 0, m_ablLimit = 0;
    int m_shaderScan = 0;

    // The display's own timing (DXGI frame statistics).
    bool m_haveStats = false;
    UINT m_seenPresent = 0, m_seenPresentRefresh = 0;
    bool m_timed = false;
    uint64_t m_seenDropped = 0, m_seenHolds = 0;

    // 1.64: the proof that the display takes one picture per refresh, and this
    // thread's own wait for the refresh where it doesn't.
    core::RefreshLock m_lock;
    uint64_t m_seenFast = 0, m_seenLosses = 0;
    bool m_checkOnly = true;    // It only measures here: nothing is strobed, the picture is unchanged.
    core::StrobeSwitch m_strobe;
    int64_t m_noStandbySince = 0;   // GivenUp: the last time the proof didn't stand, or a steady picture waited.
    core::AppWatch m_app;       // 1.98: Flatline.exe still runs.
    core::StrobeEase m_ease;    // 1.89: into the strobing and out of it without a flicker.
    bool m_noSync = false;      // Self-test: present without waiting, as a display that doesn't hold does.
    bool m_needLock = false;    // Self-test: strobe only with the proof, as a game would.
    bool m_testStandby = false, m_testFreeze = false, m_testBare = false, m_testEase = false;   // Self-test (kCaptureStandby ...).
    int64_t m_freezeAt = 0;
    // Self-test (kCaptureWaits): when the display would be done with the last picture, and the signal before that.
    bool m_testWaits = false;
    double m_testDone = 0, m_testSignal = 0, m_testShown = 0;   // m_testShown: when the last picture went up.
    int m_surplus = 0;          // Presents beyond one per refresh since the last look, by the display's own count.
    // 1.68: where each picture landed (measure only). The vblank before, and when each present was called, by its present count.
    uint64_t m_lastSyncCount = 0;
    int64_t m_lastSyncTime = 0;
    int m_landSettle = 0;       // 1.72: looks after the window went up that the landing check leaves out.
    core::SteadyPace m_pace;    // 2.00: steady motion, where the display waits for pictures too.
    core::PresentLead m_lead;   // 1.77: how long before the vblank pictures go out.
    int m_unseen = 0;           // 1.97: pictures until the window may be seen (Show).
    int64_t m_landedAt = 0;     // 2.00: the last look that counted for g_landing.
    bool m_latching = false;    // 1.77: the next picture goes out m_lead before the vblank.
    static constexpr int kLandSettle = 3;
    // arrival (1.77): a new game frame's hand-over, else 0; latched: presented m_lead before the vblank.
    // picture (1.89): the present count without the steady pictures in waiting; one of those has the number of the picture it waits behind.
    struct PresentCall { UINT count = 0; int64_t at = 0; double arrival = 0; bool latched = false; uint32_t picture = 0; bool standby = false; };
    PresentCall m_calls[64]{};
    size_t m_lastCall = 0;      // Of the last picture that wasn't a steady one in waiting.
    double m_turn = 0;          // A picture's turn (plan, draw, present), smoothed.
    IDXGIOutput* m_output = nullptr;
    int64_t m_outputRetryAt = 0, m_lastOwnWait = 0;
    HANDLE m_timer = nullptr;

    // 1.85: Flatline's overlay inside the picture (core/osd_share.h).
    HANDLE m_osdMapping = nullptr;
    const void* m_osdSection = nullptr;
    ID3D11PixelShader* m_osdPs = nullptr;
    ID3D11BlendState* m_osdBlend = nullptr;
    ID3D11Buffer* m_osdCb = nullptr;
    ID3D11Texture2D* m_osdTexture = nullptr;
    ID3D11ShaderResourceView* m_osdSrv = nullptr;
    core::OsdPicture m_osd;
    std::thread m_osdBuild;         // Makes m_osdPs, m_osdBlend and m_osdCb; m_osdReady once they are there.
    std::atomic<bool> m_osdReady{false};
    uint32_t m_osdSeq = 0;          // The picture in m_osdTexture.
    ULONGLONG m_osdAt = 0;          // When it came.
    std::vector<uint32_t> m_osdPixels;
    // 2.24: split screen's line and labels (pacer/split_marks.h), made again when what they say changes.
    struct Mark { ID3D11ShaderResourceView* srv = nullptr; float width = 0, height = 0; };
    Mark m_splitLine, m_splitLabels;
    Mark m_splitNext[2];            // The next ones, m_splitBuild's until m_splitBuilt.
    std::thread m_splitBuild;
    std::atomic<bool> m_splitBuilt{false};
    std::wstring m_splitLabel;
    UINT m_splitHeight = 0;

    // 1.97: steady motion.
    bool m_advance = false;         // The running plan's Advancing().
    bool Steady() const { return m_mode == core::MotionMode::Steady; }
    SteadyDrawing m_drawing;
    HANDLE m_frameEvent = nullptr;  // A new frame of the game is ready (its copy is finished).
    double m_comparedArrival = 0, m_comparedOwn = 0;   // The frame being compared, or the last one that was.
    bool m_comparedUnfiltered = false;
    double m_newArrival = 0;        // The newest frame's hand-over until a picture has shown it, else 0.
    int64_t m_loadAt = 0;           // SteadyFits: since when it counts,
    int m_compares = 0, m_slowSeconds = 0;   // the frames compared since, and the seconds in a row that didn't fit.

    // Self-test captures.
    wchar_t m_captureFolder[MAX_PATH]{};
    int m_captureCount = 0, m_captureTaken = 0, m_captureLines = 0;
    std::vector<ID3D11Texture2D*> m_kept;   // m_testWaits: pictures still to be saved, from number 0 on.
    static constexpr int kCaptureLines = 6000;
    bool m_selfTest = false;
    bool m_noHold = false;   // Self-test pixel runs: repeated refreshes and an unproven lock are counted but don't stop the strobing.
    FILE* m_captureLog = nullptr;
};

bool Presenter::Init() {
    const Host& host = HostInfo();
    // Physical pixels, whatever the game's own DPI setting.
    SetThreadDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    // The strobe first, then the driver, then the game (Blur Busters' advice): a
    // late refresh flickers, a late game frame only stutters.
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_TIME_CRITICAL);
    uint32_t captureFlags = 0;
    m_selfTest = CaptureConfig(m_captureFolder, std::size(m_captureFolder), m_captureCount, &captureFlags);
    if (m_selfTest) m_drawing.smallHeight = 43;
    m_noHold = m_selfTest && (captureFlags & kCaptureNoHold);
    m_noSync = m_selfTest && (captureFlags & kCaptureNoSync);
    m_needLock = (captureFlags & kCaptureLock) != 0;
    m_testStandby = m_selfTest && (captureFlags & kCaptureStandby);
    m_testFreeze = m_selfTest && (captureFlags & kCaptureFreeze);
    m_testBare = m_selfTest && (captureFlags & kCaptureBare);
    m_testEase = m_selfTest && (captureFlags & kCaptureEase);
    m_testWaits = m_selfTest && (captureFlags & kCaptureWaits);
    m_checkOnly = CheckOnly();
    if (!g_guard.Ready()) g_guard.Reset(static_cast<double>(host.qpcFrequency));   // Once: turning motion clarity off and on doesn't clear its failures.
    g_guard.TryAgain();
    WriteProof();
    // A timer of this thread's own (the limiter's belongs to the game's thread).
    m_timer = CreateWaitableTimerExW(nullptr, nullptr, 0x00000002 /* CREATE_WAITABLE_TIMER_HIGH_RESOLUTION */, TIMER_ALL_ACCESS);
    if (!m_timer) m_timer = CreateWaitableTimerExW(nullptr, nullptr, 0, TIMER_ALL_ACCESS);

    HMODULE dxgi = LoadLibraryW(L"dxgi.dll");
    using CreateFactoryFn = HRESULT(WINAPI*)(REFIID, void**);
    const auto createFactory = dxgi ? reinterpret_cast<CreateFactoryFn>(reinterpret_cast<void*>(GetProcAddress(dxgi, "CreateDXGIFactory1"))) : nullptr;
    if (!createFactory) return Fail(HRESULT_FROM_WIN32(ERROR_MOD_NOT_FOUND));
    HRESULT hr = createFactory(__uuidof(IDXGIFactory2), reinterpret_cast<void**>(&m_factory));
    if (FAILED(hr) || !m_factory) return Fail(hr);

    // A device of Flatline's own on the game's graphics card: its work is
    // scheduled apart from the game's, ahead of it.
    hr = MakeDevice(g_adapter, &m_dev, &m_ctx);
    if (FAILED(hr) || !m_dev || !m_ctx) return Fail(hr);
    if (SUCCEEDED(m_dev->QueryInterface(__uuidof(IDXGIDevice1), reinterpret_cast<void**>(&m_dxgiDevice))) && m_dxgiDevice) {
        m_dxgiDevice->SetMaximumFrameLatency(1);
        m_dxgiDevice->SetGPUThreadPriority(7);
    }

    ID3DBlob* vs = nullptr;
    ID3DBlob* ps = nullptr;
    if (FAILED(hr = CompileMotionShader("VS", "vs_4_0", &vs)) || FAILED(hr = CompileMotionShader("PS", "ps_4_0", &ps))) { SafeRelease(vs); SafeRelease(ps); return Fail(hr); }
    hr = m_dev->CreateVertexShader(vs->GetBufferPointer(), vs->GetBufferSize(), nullptr, &m_vs);
    if (SUCCEEDED(hr)) hr = m_dev->CreatePixelShader(ps->GetBufferPointer(), ps->GetBufferSize(), nullptr, &m_ps);
    SafeRelease(vs);
    SafeRelease(ps);
    if (FAILED(hr)) return Fail(hr);
    // The bright-scene guard's measurement is optional: without it HDR runs unguarded.
    ID3DBlob* ms = nullptr;
    if (SUCCEEDED(CompileMotionShader("MS", "ps_4_0", &ms)) && ms) m_dev->CreatePixelShader(ms->GetBufferPointer(), ms->GetBufferSize(), nullptr, &m_ms);
    SafeRelease(ms);
    D3D11_BUFFER_DESC cb{};
    cb.ByteWidth = sizeof(Params);
    cb.Usage = D3D11_USAGE_DYNAMIC;
    cb.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    cb.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
    if (FAILED(hr = m_dev->CreateBuffer(&cb, nullptr, &m_cb))) return Fail(hr);
    OpenOsd();

    // Fences (Windows 10 1703 and later): the game's device signals one when a
    // frame's copy is finished, so a frame is never shown half copied and nobody
    // waits for the GPU. Without them the game's thread waits for its copy.
    HANDLE fenceHandle = nullptr;
    ID3D11Device5* dev5 = nullptr;
    if (SUCCEEDED(m_dev->QueryInterface(__uuidof(ID3D11Device5), reinterpret_cast<void**>(&dev5))) && dev5 &&
        SUCCEEDED(m_ctx->QueryInterface(__uuidof(ID3D11DeviceContext4), reinterpret_cast<void**>(&m_ctx4))) && m_ctx4) {
        if (SUCCEEDED(dev5->CreateFence(0, D3D11_FENCE_FLAG_SHARED, __uuidof(ID3D11Fence), reinterpret_cast<void**>(&m_copyFence))) && m_copyFence) {
            if (FAILED(m_copyFence->CreateSharedHandle(nullptr, GENERIC_ALL, nullptr, &fenceHandle))) { fenceHandle = nullptr; SafeRelease(m_copyFence); }
        }
        // Not D3D11_FENCE_FLAG_NONE by name: some SDK headers give it another value than 0.
        dev5->CreateFence(0, static_cast<D3D11_FENCE_FLAG>(0), __uuidof(ID3D11Fence), reinterpret_cast<void**>(&m_readFence));
    }
    SafeRelease(dev5);

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = WindowProc;
    GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, reinterpret_cast<LPCWSTR>(&WindowProc), &wc.hInstance);
    wc.lpszClassName = kWindowClass;
    // No background brush: WM_ERASEBKGND is answered, and the DLL imports nothing from GDI (CI checks its imports).
    RegisterClassExW(&wc);   // Already registered after a restart: fine.
    // Topmost, never active, out of the taskbar and Alt+Tab; layered and
    // transparent so that every click and the pointer go to the game below.
    m_step = core::MotionStep::OwnWindow;
    m_window = CreateWindowExW(WS_EX_TOPMOST | WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW | WS_EX_LAYERED | WS_EX_TRANSPARENT, kWindowClass, L"", WS_POPUP,
                               0, 0, 16, 16, nullptr, nullptr, wc.hInstance, nullptr);
    if (!m_window) {
        const DWORD code = GetLastError();
        if (fenceHandle) CloseHandle(fenceHandle);
        return Fail(HRESULT_FROM_WIN32(code));
    }
    // Opaque: the game below stays hidden. 1.77's see-through window let the game go to the
    // display by independent flip, and G-SYNC followed it. Since 1.80 fixed refresh in the
    // game's driver profile keeps G-SYNC off instead (core::MotionNeedsGameRestart).
    // (See-through until it has a picture to show: Show.)
    SetLayeredWindowAttributes(m_window, 0, 1, LWA_ALPHA);

    m_clock.Reset(static_cast<double>(host.qpcFrequency) / 120.0);
    m_lead.Reset(static_cast<double>(host.qpcFrequency) / 1000.0);
    {
        Lock lock;
        ResetLogic(2.0);
        g.device = m_dev;
        g.device->AddRef();
        g.fenceHandle = fenceHandle;
        m_frameEvent = CreateEventW(nullptr, FALSE, FALSE, nullptr);
        g.frameEvent = m_frameEvent;
        if (m_copyFence && m_frameEvent) { g.copyFence = m_copyFence; g.copyFence->AddRef(); }
        if (m_readFence) { g.readFence = m_readFence; g.readFence->AddRef(); }
    }
    return true;
}

void Presenter::Destroy() {
    if (m_osdBuild.joinable()) m_osdBuild.join();
    if (m_splitBuild.joinable()) m_splitBuild.join();
    SaveKept();
    if (m_captureLog) { fclose(m_captureLog); m_captureLog = nullptr; }
    {
        Lock lock;
        ReleaseRing();
        SafeRelease(g.device);
        if (g.fenceHandle) { CloseHandle(g.fenceHandle); g.fenceHandle = nullptr; }
        SafeRelease(g.copyFence);
        SafeRelease(g.readFence);
        g.frameEvent = nullptr;
    }
    g_active.store(false);
    m_drawing.Stop();
    if (m_ctx) { m_ctx->ClearState(); m_ctx->Flush(); }
    SafeRelease(m_steadyRtv); SafeRelease(m_steady);
    SafeRelease(m_rtv); SafeRelease(m_back); SafeRelease(m_output); SafeRelease(m_swap);
    if (m_timer) { CloseHandle(m_timer); m_timer = nullptr; }
    if (m_frameEvent) { CloseHandle(m_frameEvent); m_frameEvent = nullptr; }
    if (m_window) { DestroyWindow(m_window); m_window = nullptr; }
    SafeRelease(m_measureRtv); SafeRelease(m_measure);
    for (auto*& r : m_measureRead) SafeRelease(r);
    SafeRelease(m_cb); SafeRelease(m_ms); SafeRelease(m_ps); SafeRelease(m_vs);
    for (auto* mark : {&m_splitLine, &m_splitLabels, &m_splitNext[0], &m_splitNext[1]}) SafeRelease(mark->srv);
    SafeRelease(m_osdSrv); SafeRelease(m_osdTexture); SafeRelease(m_osdCb); SafeRelease(m_osdBlend); SafeRelease(m_osdPs);
    if (m_osdSection) { UnmapViewOfFile(m_osdSection); m_osdSection = nullptr; }
    if (m_osdMapping) { CloseHandle(m_osdMapping); m_osdMapping = nullptr; }
    SafeRelease(m_readFence); SafeRelease(m_copyFence);
    SafeRelease(m_dxgiDevice); SafeRelease(m_ctx4); SafeRelease(m_ctx); SafeRelease(m_dev); SafeRelease(m_factory);
    if (auto* b = HostInfo().block) { b->motionOverlayChain = 0; b->motionHold = 0; b->motionOsdShown = 0; }
}

void Presenter::Pump() {
    MSG message{};
    while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE)) {
        // 2.26: Windows sends this one, and never posts it. Phosphor does, when its HDR is on: it can make a swap chain HDR
        // only while that is being resized, the size it has included.
        if (message.message == WM_SIZE && message.hwnd == m_window) m_resize = true;
        DispatchMessageW(&message);
    }
}

// 2.26: Phosphor filters Flatline's pictures where the game's came without its filter (pacer/phosphor_link.h).
void Presenter::TellPhosphor(bool unfiltered) {
    if (unfiltered == m_toldUnfiltered) return;
    const DWORD yes = 1;
    if (SUCCEEDED(m_swap->SetPrivateData(flatline::phosphor::kPictureHasNoFilter, unfiltered ? sizeof(yes) : 0, unfiltered ? &yes : nullptr))) m_toldUnfiltered = unfiltered;
}

void Presenter::Hide(core::MotionState state, int32_t why) {
    if (m_shown) {
        ShowWindow(m_window, SW_HIDE);
        SetLayeredWindowAttributes(m_window, 0, 1, LWA_ALPHA);
        m_shown = false;
    }
    g_guard.Restart();
    m_strobe = {};
    m_ease = {};
    if (m_active) {
        m_active = false;
        g_active.store(false);
    }
    SetState(state, why);
    if (auto* b = HostInfo().block) { b->motionHold = 0; b->motionOsdShown = 0; }   // Flatline shows its own overlay window again.
}

// 1.85: the section Flatline.exe writes its overlay into. Optional: without it the
// overlay stays a window of its own over the picture. What draws it is made on a
// thread of its own (MakeOsdDrawing compiles a shader, up to a few hundred ms on a
// cold start): on the presenter's start it held back the first pictures, and on
// this thread it would cost refreshes.
void Presenter::OpenOsd() {
    wchar_t name[64]{};
    swprintf_s(name, L"%ls%lu", core::kOsdSharePrefix, GetCurrentProcessId());
    m_osdMapping = CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0, static_cast<DWORD>(core::kOsdShareBytes), name);
    if (m_osdMapping) m_osdSection = MapViewOfFile(m_osdMapping, FILE_MAP_READ | FILE_MAP_WRITE, 0, 0, core::kOsdShareBytes);
    m_osdBuild = std::thread([this] { m_osdReady.store(MakeOsdDrawing(), std::memory_order_release); });
}

bool Presenter::MakeOsdDrawing() {
    ID3DBlob* blob = nullptr;
    if (SUCCEEDED(CompileMotionShader("OsdPS", "ps_4_0", &blob)) && blob) m_dev->CreatePixelShader(blob->GetBufferPointer(), blob->GetBufferSize(), nullptr, &m_osdPs);
    SafeRelease(blob);
    D3D11_BLEND_DESC blend{};
    auto& t = blend.RenderTarget[0];
    t.BlendEnable = TRUE;
    t.SrcBlend = t.SrcBlendAlpha = D3D11_BLEND_ONE;
    t.DestBlend = t.DestBlendAlpha = D3D11_BLEND_INV_SRC_ALPHA;
    t.BlendOp = t.BlendOpAlpha = D3D11_BLEND_OP_ADD;
    t.RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
    m_dev->CreateBlendState(&blend, &m_osdBlend);
    D3D11_BUFFER_DESC cb{};
    cb.ByteWidth = 16;
    cb.Usage = D3D11_USAGE_DYNAMIC;
    cb.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    cb.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
    m_dev->CreateBuffer(&cb, nullptr, &m_osdCb);
    return m_osdPs && m_osdBlend && m_osdCb;   // Else not drawn: Flatline.exe keeps its window.
}

// A new overlay picture, once a refresh, after the present (off the picture's turn).
void Presenter::TakeOsd() {
    if (!m_osdSection) return;
    const ULONGLONG now = GetTickCount64();
    core::OsdPicture picture;
    const uint32_t seq = core::OsdShareRead(m_osdSection, m_osdSeq, picture, m_osdPixels);
    if (!seq) {
        // Not renewed: Flatline.exe closed or hangs, so nothing of it stays in the picture.
        if (m_osd.visible && now - m_osdAt > core::kOsdShareStaleMs) m_osd.visible = false;
        return;
    }
    m_osdSeq = seq;
    m_osdAt = now;
    m_osd = picture;
    if (!picture.visible || !m_osdReady.load(std::memory_order_acquire)) return;
    D3D11_TEXTURE2D_DESC have{};
    if (m_osdTexture) m_osdTexture->GetDesc(&have);
    if (!m_osdTexture || have.Width != static_cast<UINT>(picture.width) || have.Height != static_cast<UINT>(picture.height)) {
        SafeRelease(m_osdSrv);
        SafeRelease(m_osdTexture);
        D3D11_TEXTURE2D_DESC d{};
        d.Width = static_cast<UINT>(picture.width); d.Height = static_cast<UINT>(picture.height); d.MipLevels = 1; d.ArraySize = 1;
        d.Format = DXGI_FORMAT_B8G8R8A8_UNORM; d.SampleDesc.Count = 1; d.Usage = D3D11_USAGE_DEFAULT; d.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        if (FAILED(m_dev->CreateTexture2D(&d, nullptr, &m_osdTexture)) || FAILED(m_dev->CreateShaderResourceView(m_osdTexture, nullptr, &m_osdSrv))) {
            SafeRelease(m_osdSrv);
            SafeRelease(m_osdTexture);
            m_osd.visible = false;
            return;
        }
    }
    m_ctx->UpdateSubresource(m_osdTexture, 0, nullptr, m_osdPixels.data(), static_cast<UINT>(picture.width) * 4, 0);
}

// After the picture: the overlay over it. True when the picture carries what
// Flatline.exe last wrote (the overlay, or nothing because it is hidden).
bool Presenter::DrawOsd(ID3D11RenderTargetView* target) {
    if (!m_osdSection || !m_osdSeq) return false;
    if (!m_osd.visible) return true;
    // Pixel for pixel only: a picture the display stretches (the game's frame isn't its
    // window's size) would stretch the overlay too, so it keeps its own window then.
    const bool oneToOne = m_rect.right - m_rect.left == static_cast<LONG>(m_width) && m_rect.bottom - m_rect.top == static_cast<LONG>(m_height);
    if (!m_osdSrv || !oneToOne || !core::OsdPictureFits(m_osd, m_rect.left, m_rect.top, m_rect.right, m_rect.bottom)) return false;
    return DrawLayer(target, m_osdSrv, static_cast<float>(m_osd.left - m_rect.left), static_cast<float>(m_osd.top - m_rect.top), static_cast<float>(m_osd.width), static_cast<float>(m_osd.height));
}

// A picture as the overlay's over the one Draw made.
bool Presenter::DrawLayer(ID3D11RenderTargetView* target, ID3D11ShaderResourceView* picture, float x, float y, float width, float height) {
    auto* b = HostInfo().block;
    const double peak = m_peakNits > 0 ? m_peakNits : 800.0;
    const double white = b && b->sdrHdrWhiteNits >= 80 ? b->sdrHdrWhiteNits : 200.0;
    const float constants[4]{x, y, static_cast<float>(std::min(white, peak) / peak), 0};
    D3D11_MAPPED_SUBRESOURCE mapped{};
    if (FAILED(m_ctx->Map(m_osdCb, 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped))) return false;
    memcpy(mapped.pData, constants, sizeof(constants));
    m_ctx->Unmap(m_osdCb, 0);
    // The picture's own state from Draw stays (target, shaders, its constants in b0).
    const D3D11_VIEWPORT viewport{x, y, width, height, 0, 1};
    m_ctx->RSSetViewports(1, &viewport);
    m_ctx->OMSetRenderTargets(1, &target, nullptr);
    m_ctx->OMSetBlendState(m_osdBlend, nullptr, 0xFFFFFFFFu);
    m_ctx->VSSetShader(m_vs, nullptr, 0);
    m_ctx->PSSetShader(m_osdPs, nullptr, 0);
    m_ctx->PSSetConstantBuffers(0, 1, &m_cb);
    m_ctx->PSSetConstantBuffers(1, 1, &m_osdCb);
    m_ctx->PSSetShaderResources(3, 1, &picture);
    m_ctx->Draw(3, 0);
    ID3D11ShaderResourceView* none = nullptr;
    m_ctx->PSSetShaderResources(3, 1, &none);
    m_ctx->OMSetBlendState(nullptr, nullptr, 0xFFFFFFFFu);
    return true;
}

// At most once a second during the display check, else once. Made on a thread of its own: text takes Windows a
// moment, and a late picture would fail the very check it counts down.
void Presenter::MakeSplitMarks() {
    const auto* b = HostInfo().block;
    if (m_splitBuild.joinable()) {
        if (!m_splitBuilt.load(std::memory_order_acquire)) return;
        m_splitBuild.join();
        SafeRelease(m_splitLine.srv); SafeRelease(m_splitLabels.srv);
        m_splitLine = std::exchange(m_splitNext[0], {});
        m_splitLabels = std::exchange(m_splitNext[1], {});
    }
    if (!b->motionCompare || !m_height || !m_osdReady.load(std::memory_order_acquire)) return;
    const bool checking = core::MotionStrobes(m_mode) && !m_checkOnly && !m_selfTest && !g_guard.MayStrobe();
    auto label = core::MotionSplitLabel(m_mode, m_checkOnly, checking ? std::max(1, static_cast<int>(std::ceil(g_guard.ProofNeeded() - g_guard.CleanSeconds()))) : 0);
    if (label == m_splitLabel && m_height == m_splitHeight) return;
    m_splitHeight = m_height;
    m_splitLabel = label;
    m_splitBuilt.store(false, std::memory_order_relaxed);
    const auto make = [this](const MarkPicture& p) {
        Mark mark{nullptr, static_cast<float>(p.width), static_cast<float>(p.height)};
        if (p.pixels.empty()) return mark;
        D3D11_TEXTURE2D_DESC d{};
        d.Width = static_cast<UINT>(p.width); d.Height = static_cast<UINT>(p.height); d.MipLevels = 1; d.ArraySize = 1;
        d.Format = DXGI_FORMAT_B8G8R8A8_UNORM; d.SampleDesc.Count = 1; d.Usage = D3D11_USAGE_IMMUTABLE; d.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        const D3D11_SUBRESOURCE_DATA data{p.pixels.data(), static_cast<UINT>(p.width) * 4, 0};
        ID3D11Texture2D* texture = nullptr;
        if (SUCCEEDED(m_dev->CreateTexture2D(&d, &data, &texture))) m_dev->CreateShaderResourceView(texture, nullptr, &mark.srv);
        SafeRelease(texture);
        return mark;
    };
    m_splitBuild = std::thread([this, make, height = static_cast<int>(m_height), label = std::move(label)] {
        m_splitNext[0] = make(SplitLine(height));
        m_splitNext[1] = make(SplitLabels(height, L"Off", label.c_str()));
        m_splitBuilt.store(true, std::memory_order_release);
    });
}

void Presenter::DrawSplitMarks(ID3D11RenderTargetView* target) {
    if (!HostInfo().block->motionCompare || m_splitLine.height != static_cast<float>(m_height)) return;
    const float middle = static_cast<float>(m_width / 2);
    if (m_splitLine.srv) DrawLayer(target, m_splitLine.srv, middle - std::floor(m_splitLine.width / 2), 0, m_splitLine.width, m_splitLine.height);
    if (m_splitLabels.srv)
        DrawLayer(target, m_splitLabels.srv, middle - m_splitLabels.width / 2, static_cast<float>(SplitLabelsTop(static_cast<int>(m_height), static_cast<int>(m_splitLabels.height))),
                  m_splitLabels.width, m_splitLabels.height);
}

void Presenter::Show() {
    if (m_shown) return;
    m_shown = true;
    // 1.97: Windows puts the window up at once, still empty or with the picture from before it was
    // hidden. So it is see-through (1 of 255) until its second picture is on the way.
    m_unseen = 2;
    // 1.72: the display's count starts over here. The time the window was hidden
    // isn't refreshes the display skipped (the 1.68 check counted 2,430 of those
    // over three window switches), and the first pictures land wherever they can.
    m_haveStats = false;
    m_lastSyncTime = 0;
    m_landSettle = kLandSettle;
    g_landing.PeriodGap();
    if (auto* b = HostInfo().block) b->motionShows = b->motionShows + 1;
    SetWindowPos(m_window, HWND_TOPMOST, m_rect.left, m_rect.top, m_rect.right - m_rect.left, m_rect.bottom - m_rect.top, SWP_NOACTIVATE | SWP_SHOWWINDOW);
    // Flatline's own frame rate display stays on top of the picture.
    if (HWND osd = FindWindowW(kOsdClass, nullptr)) SetWindowPos(m_window, osd, 0, 0, 0, 0, SWP_NOACTIVATE | SWP_NOMOVE | SWP_NOSIZE);
}

// The game's window: is it in front, where is it, and what does its display
// refresh at. A hundred times a second (1.97), so the picture follows a moved window.
void Presenter::Track(int64_t now) {
    if (now < m_trackAt) return;
    const int64_t freq = HostInfo().qpcFrequency;
    m_trackAt = now + freq / 100;
    HWND game = nullptr;
    {
        Lock lock;
        game = g.gameWindow;
    }
    // 1.63: the first reason it can't show is kept for the Motion tab and the report.
    auto wait = core::MotionWait::None;
    bool want = game && IsWindow(game) && IsWindowVisible(game) && !IsIconic(game);
    if (!want) wait = core::MotionWait::Hidden;
    // Only over the game while it is in front: the window is topmost. (The
    // self-test's window isn't always let to the front on a build machine.)
    if (want && !m_selfTest) {
        const HWND front = GetForegroundWindow();
        want = front && (front == game || front == GetAncestor(game, GA_ROOT) || front == GetAncestor(game, GA_ROOTOWNER));
        if (!want) {
            DWORD owner = 0;
            if (front) GetWindowThreadProcessId(front, &owner);
            wait = owner == GetCurrentProcessId() ? core::MotionWait::OtherWindow : core::MotionWait::OtherApp;
        }
    }
    // And only while the game presents: a game that stopped (a video, a native
    // dialog) must not stay covered by its last frame.
    if (want && now - g_lastSubmit.load(std::memory_order_relaxed) >= freq / 2) { want = false; wait = core::MotionWait::NotDrawing; }
    RECT rect{};
    if (want) {
        RECT client{};
        POINT origin{0, 0};
        want = GetClientRect(game, &client) && ClientToScreen(game, &origin) && client.right > 0 && client.bottom > 0;
        rect = RECT{origin.x, origin.y, origin.x + client.right, origin.y + client.bottom};
        if (!want) wait = core::MotionWait::NoSize;
    }
    if (!want) {
        if (m_active || m_shown) Hide(core::MotionState::Paused);
        NoteWait(wait);
        return;
    }
    if (game != m_game || now >= m_refreshAt) {
        m_game = game;
        m_refreshAt = now + freq;
        m_phosphorHere = GetModuleHandleW(sizeof(void*) == 8 ? L"phosphor_dx.dll" : L"phosphor_dx32.dll") != nullptr;
        double refresh = RefreshForWindow(game);
        if (refresh <= 0) {
            // The precise rate can't be read here: the display mode's whole number (the clock measures the rest).
            MONITORINFOEXW info{};
            info.cbSize = sizeof(info);
            DEVMODEW mode{};
            mode.dmSize = sizeof(mode);
            if (GetMonitorInfoW(MonitorFromWindow(game, MONITOR_DEFAULTTONEAREST), &info) && EnumDisplaySettingsW(info.szDevice, ENUM_CURRENT_SETTINGS, &mode) && mode.dmDisplayFrequency > 1)
                refresh = static_cast<double>(mode.dmDisplayFrequency);
        }
        if (refresh > 0 && std::fabs(refresh - m_refreshHz) > 0.01) { m_refreshHz = refresh; m_replan = true; }
    }
    if (!EqualRect(&rect, &m_rect)) {
        m_rect = rect;
        SetWindowPos(m_window, nullptr, rect.left, rect.top, rect.right - rect.left, rect.bottom - rect.top, SWP_NOACTIVATE | SWP_NOZORDER);
    }
    if (!m_active) {
        m_active = true;
        m_replan = true;
        g_active.store(true);
        NoteWait(core::MotionWait::FirstFrame);   // Until the first picture is up (WriteBlock).
    }
}

// How far the check is, for Flatline.exe. Also when it starts over: the presenter may be paused, and the end of the last one is no longer true.
void Presenter::WriteProof() {
    auto* b = HostInfo().block;
    b->motionProofState = static_cast<int32_t>(g_guard.State());
    b->motionProofLast = static_cast<int32_t>(g_guard.last);
    b->motionProofFailures = static_cast<uint32_t>(g_guard.failures);
    b->motionProofs = static_cast<uint32_t>(g_guard.proofs);
    b->motionProofClean = static_cast<uint32_t>(g_guard.CleanSeconds());
    b->motionProofNeeded = static_cast<uint32_t>(g_guard.ProofNeeded());
}

// 2.17: the check of the display has ended without a result to strobe on: why, else 0. Not before
// the picture is as bright as the game's own again (core::StrobeSwitch).
int32_t Presenter::GivenUp(int64_t now) {
    if (m_selfTest || m_checkOnly || Steady()) return 0;
    if (!g_guard.MayStrobe() || m_standbyOut) m_noStandbySince = now;
    if (now - m_noStandbySince > 5 * HostInfo().qpcFrequency) return core::kMotionErrorNoStandby;
    if (!g_guard.GaveUp() || !m_strobe.AtRest()) return 0;
    return !g_guard.Hopeless() ? core::kMotionErrorMisses : g_guard.last == core::StrobeFault::NoTiming ? core::kMotionErrorNoTiming : core::kMotionErrorUnsteady;
}

// The settings or the display changed, or the game is back: the scan starts over.
void Presenter::Replan() {
    const Host& host = HostInfo();
    auto* b = host.block;
    const auto mode = static_cast<core::MotionMode>(b->motionMode);
    const double refresh = m_refreshHz > 0 ? m_refreshHz : 120.0;
    const double content = b->motionContentMilliHz > 0 ? b->motionContentMilliHz / 1000.0 : refresh / 2.0;
    // Whole refreshes per frame only (1.60): a fraction makes the light itself swing.
    const double ratio = std::clamp(std::round(core::MotionRatio(refresh, content, true)), 2.0, static_cast<double>(core::kMotionMaxRatio));
    // Brightness, gamma, scan or split screen changed: the next picture takes
    // them (BuildParams). The cadence, and what it learned about this PC, go on.
    const bool checkOnly = CheckOnly();   // 1.98: the app may allow strobing while the game runs.
    const bool same = !m_replan && checkOnly == m_checkOnly && mode == m_mode && m_advance == Advancing() && ratio == m_ratio && refresh == m_planRefresh;
    m_replan = false;
    m_sequence = b->motionSequence;
    if (same) return;
    // Another mode, or the flicker warning accepted just now: the check gets its full time from here.
    if (mode != m_mode || checkOnly != m_checkOnly) g_guard.TryAgain();
    m_checkOnly = checkOnly;
    m_mode = mode;
    m_advance = Advancing();
    // The next frame may be of another game scene, long after the last one.
    m_drawing.Forget();
    m_comparedArrival = m_newArrival = 0;
    m_loadAt = 0;
    m_slowSeconds = 0;
    m_ratio = ratio;
    m_planRefresh = refresh;
    m_clock.Reset(static_cast<double>(host.qpcFrequency) / refresh);
    m_pace.Reset();
    m_haveStats = false;
    m_lastWake = 0;
    m_abl.Reset();
    m_ablTarget = 1.0;
    m_ablHave = false;
    m_phase = 0;
    m_seenDropped = m_seenHolds = 0;
    // The proof starts over with the plan, and the display may be another one.
    m_lock.Reset(static_cast<double>(host.qpcFrequency));
    m_seenFast = m_seenLosses = 0;
    g_guard.Restart();
    WriteProof();
    m_ease = {};
    m_strobe = {};
    m_surplus = 0;
    SafeRelease(m_output);
    m_outputRetryAt = 0;
    {
        Lock lock;
        ResetLogic(m_ratio);
    }
    b->motionRatioMilli = static_cast<int32_t>(std::lround(m_ratio * 1000.0));
    b->motionRefreshMilliHz = static_cast<int32_t>(std::lround(refresh * 1000.0));
}

// The ring was made again (the game's size or format changed): this window's
// swap chain follows it.
bool Presenter::Reconfigure() {
    uint32_t generation = 0;
    m_resize = false;
    {
        Lock lock;
        generation = g.ring.generation;
        m_width = g.ring.width; m_height = g.ring.height; m_format = g.ring.format;
        m_encoding = g.ring.encoding; m_peakNits = g.ring.peakNits; m_fullFrameNits = g.ring.fullFrameNits;
    }
    if (!m_width || !m_height) { m_generation = generation; return true; }
    m_step = core::MotionStep::OwnSwapChain;
    // The frames compared so far have the old size or format.
    m_drawing.Forget();
    m_comparedArrival = m_newArrival = 0;
    m_ctx->OMSetRenderTargets(0, nullptr, nullptr);
    SafeRelease(m_rtv);
    SafeRelease(m_back);
    SafeRelease(m_steadyRtv);
    SafeRelease(m_steady);
    HRESULT hr = S_OK;
    if (!m_swap) {
        DXGI_SWAP_CHAIN_DESC1 d{};
        d.Width = m_width; d.Height = m_height; d.Format = m_format;
        d.SampleDesc.Count = 1;
        d.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
        d.BufferCount = 4;   // On screen, the next one, the steady one behind it (1.89), and the one being drawn.
        d.Scaling = DXGI_SCALING_STRETCH;   // The game's picture at its own size, stretched to its window as its own swap chain does.
        d.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
        d.AlphaMode = DXGI_ALPHA_MODE_UNSPECIFIED;
        // No waitable swap chain: on some drivers its presents stop waiting for V-SYNC.
        hr = m_factory->CreateSwapChainForHwnd(m_dev, m_window, &d, nullptr, nullptr, &m_swap);
        if (FAILED(hr) || !m_swap) return Fail(hr);
        m_factory->MakeWindowAssociation(m_window, DXGI_MWA_NO_ALT_ENTER | DXGI_MWA_NO_WINDOW_CHANGES);
    } else if (FAILED(hr = m_swap->ResizeBuffers(0, m_width, m_height, m_format, 0))) {
        return Fail(hr);
    }
    if (IDXGISwapChain3* swap3 = nullptr; SUCCEEDED(m_swap->QueryInterface(__uuidof(IDXGISwapChain3), reinterpret_cast<void**>(&swap3))) && swap3) {
        swap3->SetColorSpace1(m_encoding == 2 ? DXGI_COLOR_SPACE_RGB_FULL_G2084_NONE_P2020
                            : m_encoding == 1 ? DXGI_COLOR_SPACE_RGB_FULL_G10_NONE_P709 : DXGI_COLOR_SPACE_RGB_FULL_G22_NONE_P709);
        swap3->Release();
    }
    if (FAILED(hr = m_swap->GetBuffer(0, __uuidof(ID3D11Texture2D), reinterpret_cast<void**>(&m_back))) || !m_back) return Fail(hr);
    if (FAILED(hr = m_dev->CreateRenderTargetView(m_back, nullptr, &m_rtv))) return Fail(hr);
    // 1.89: without it nothing waits behind the pictures, and nothing may strobe in a game.
    D3D11_TEXTURE2D_DESC steady{};
    steady.Width = m_width; steady.Height = m_height; steady.MipLevels = 1; steady.ArraySize = 1;
    steady.Format = m_format; steady.SampleDesc.Count = 1; steady.BindFlags = D3D11_BIND_RENDER_TARGET;
    if (SUCCEEDED(m_dev->CreateTexture2D(&steady, nullptr, &m_steady)) && FAILED(m_dev->CreateRenderTargetView(m_steady, nullptr, &m_steadyRtv))) SafeRelease(m_steady);
    m_generation = generation;
    m_haveStats = false;
    g_guard.Restart();   // Its counts start over.
    SafeRelease(m_output);
    m_outputRetryAt = 0;
    if (auto* b = HostInfo().block) {
        b->motionOverlayChain = reinterpret_cast<uintptr_t>(m_swap);
        b->motionFormat = static_cast<uint32_t>(m_format);
        b->motionHdr = m_encoding ? 1 : 0;
        b->motionPeakNits = static_cast<int32_t>(m_peakNits);
    }
    return true;
}

// Refreshes the display showed without a new picture since the last look, from
// its own record of when each picture went up (DXGI frame statistics). Where it
// keeps none: from this thread's own wake-up times.
int Presenter::Missed(int64_t wake) {
    int missed = 0;
    DXGI_FRAME_STATISTICS st{};
    const HRESULT hr = m_swap ? m_swap->GetFrameStatistics(&st) : E_FAIL;
    // 1.89: which picture that is. A steady one in waiting that went up is no new
    // picture: the one before it was due again, as far as every count here goes.
    const PresentCall& call = m_calls[st.PresentCount % std::size(m_calls)];
    const bool known = call.at && call.count == st.PresentCount;
    const uint32_t shown = known ? call.picture : st.PresentCount;
    const uint32_t shownRefresh = known && call.standby && m_haveStats && shown == m_seenPresent ? m_seenPresentRefresh : st.PresentRefreshCount;
    core::DisplayLook look;
    look.timed = hr == S_OK && st.SyncQPCTime.QuadPart > 0 && st.PresentCount > 0 && (known || !m_standbys);
    if (look.timed) m_clock.Observe(st.SyncRefreshCount, static_cast<double>(st.SyncQPCTime.QuadPart));
    // Only by a display that reports its timing: without it the count doesn't say what went up.
    if (look.timed && known && call.standby && st.PresentCount != m_standbyShown) {
        m_standbyShown = st.PresentCount;
        m_standbyCheck.Shown();
        m_standbyFails = m_standbyFails || !m_standbyCheck.Works();
    }
    look.now = static_cast<double>(wake);
    look.shownPicture = shown;
    look.shownRefresh = shownRefresh;
    look.syncRefresh = st.SyncRefreshCount;
    look.syncTime = static_cast<double>(st.SyncQPCTime.QuadPart);
    g_guard.Look(look, m_clock.period);
    if (look.timed) {
        m_timed = true;
        // 1.68: the refresh period from two vblanks one refresh apart.
        if (m_lastSyncTime && st.SyncRefreshCount == m_lastSyncCount + 1 && st.SyncQPCTime.QuadPart > m_lastSyncTime)
            g_landing.ObservePeriod(static_cast<double>(st.SyncQPCTime.QuadPart - m_lastSyncTime), m_clock.period);
        else if (st.SyncRefreshCount != m_lastSyncCount) g_landing.PeriodGap();   // 1.72: a vblank in between wasn't seen.
        m_lastSyncCount = st.SyncRefreshCount;
        m_lastSyncTime = st.SyncQPCTime.QuadPart;
        if (m_haveStats && shown != m_seenPresent) {
            const auto presents = static_cast<int32_t>(shown - m_seenPresent);
            const auto refreshes = static_cast<int32_t>(shownRefresh - m_seenPresentRefresh);
            if (presents > 0 && refreshes > presents && refreshes - presents < 1000) missed = refreshes - presents;
            // 1.64: more presents than refreshes is a display that doesn't hold them.
            if (presents > 0 && refreshes >= 0 && presents < 100000 && refreshes < 100000) {
                if (presents > refreshes) m_surplus += presents - refreshes;
                // 1.68. 1.72: not the first looks after the window went up (the picture
                // before was shown before the window was hidden, or not at all).
                const int64_t since = wake - std::exchange(m_landedAt, wake);
                if (m_landSettle > 0) --m_landSettle;
                else {
                    g_landing.Observe(presents, refreshes);
                    if (since < HostInfo().qpcFrequency) g_landingTicks += since;
                    // 1.77: a late picture moves the next ones earlier (only pictures that went out by the lead count).
                    if (known && call.latched) m_lead.Landed(presents != refreshes, m_clock.period);
                }
                if (auto* b = HostInfo().block) {
                    b->motionStatPresents = b->motionStatPresents + static_cast<uint64_t>(presents);
                    b->motionStatRefreshes = b->motionStatRefreshes + static_cast<uint64_t>(refreshes);
                }
            }
        }
        if (!m_haveStats || shown != m_seenPresent) {
            // 1.68: from the present call to the refresh this picture went up on.
            if (known && !call.standby && m_clock.period > 0 && st.SyncRefreshCount >= st.PresentRefreshCount &&
                st.SyncRefreshCount - st.PresentRefreshCount < 64) {
                const double upAt = static_cast<double>(st.SyncQPCTime.QuadPart) - static_cast<double>(st.SyncRefreshCount - st.PresentRefreshCount) * m_clock.period;
                const double delay = upAt - static_cast<double>(call.at);
                if (std::fabs(delay) < 16.0 * m_clock.period) g_landing.ObserveScreen(delay);
                // 1.77: a new game frame, from its hand-over to the refresh it first went up on.
                if (call.arrival > 0 && upAt > call.arrival && upAt - call.arrival < 16.0 * m_clock.period) g_landing.ObserveAge(upAt - call.arrival);
            }
            m_haveStats = true;
            m_seenPresent = shown;
            m_seenPresentRefresh = shownRefresh;
        }
    } else {
        if (hr == DXGI_ERROR_FRAME_STATISTICS_DISJOINT) { m_haveStats = false; m_lastSyncTime = 0; g_landing.PeriodGap(); }
        if (!m_timed && m_lastWake && m_clock.period > 0) {
            const double gap = static_cast<double>(wake - m_lastWake) / m_clock.period;
            if (gap > 1.6 && gap < 1000.0) missed = static_cast<int>(std::lround(gap)) - 1;
        }
    }
    m_lastWake = wake;
    return missed;
}

void Presenter::SleepUntil(int64_t deadline) {
    const int64_t second = HostInfo().qpcFrequency;
    for (;;) {
        const int64_t left = deadline - Qpc();
        if (left <= 0 || left > second) return;
        const int64_t spin = second / 3000;   // The timer wakes within about half a millisecond.
        if (m_timer && left > 2 * spin) {
            LARGE_INTEGER due{};
            due.QuadPart = -((left - spin) * 10000000 / second);
            if (due.QuadPart < 0 && SetWaitableTimer(m_timer, &due, 0, nullptr, nullptr, FALSE)) { WaitForSingleObject(m_timer, 1000); continue; }
        }
        if (left > second / 500) Sleep(1);
        else SwitchToThread();
    }
}

// 1.64: the display took a picture without holding this thread for a refresh
// (core::RefreshLock). Whatever the reason, pictures never go out faster than
// the display shows them: this thread waits for the next refresh itself, by the
// display's own vblank signal where there is one, by the clock otherwise.
bool Presenter::WaitForRefresh(int64_t turnStart) {
    const Host& host = HostInfo();
    auto* b = host.block;
    const double period = m_clock.period > 0 ? m_clock.period : static_cast<double>(host.qpcFrequency) / (m_refreshHz > 0 ? m_refreshHz : 120.0);
    b->motionOwnWaits = b->motionOwnWaits + 1;
    if (m_testWaits) {
        SleepUntil(static_cast<int64_t>(m_testSignal));
        m_lastOwnWait = Qpc();
        return true;
    }
    const int64_t before = Qpc();
    if (!m_output && m_swap && before >= m_outputRetryAt) {
        if (FAILED(m_swap->GetContainingOutput(&m_output))) m_output = nullptr;
        m_outputRetryAt = before + host.qpcFrequency;
    }
    bool byVblank = false;
    if (m_output) {
        if (SUCCEEDED(m_output->WaitForVBlank())) {
            // A real vblank comes once per refresh: a second one sooner than that is no signal to go by.
            byVblank = !m_lastOwnWait || static_cast<double>(Qpc() - m_lastOwnWait) >= 0.8 * period;
        } else {
            SafeRelease(m_output);
        }
    }
    if (byVblank) b->motionVblankWaits = b->motionVblankWaits + 1;
    else SleepUntil(std::max(turnStart, m_lastOwnWait) + static_cast<int64_t>(period));
    m_lastOwnWait = Qpc();
    return byVblank;
}

// 1.89: a PC that stops for a moment leaves the last picture on the screen, and
// when strobing that is a black or a doubly bright one for as long as it lasts.
// So right after each refresh a steady picture is handed over to wait for the
// next one; the real next picture replaces it. That takes sync interval 0: such a
// picture is dropped when a newer one is queued. With interval 1 (until 2.16) it
// stayed up for a refresh of its own on the first real TV, whatever
// DXGI_PRESENT_RESTART says, so only every second refresh had a new picture
// (tests/standby_queue_tests.cpp). The real ones keep interval 1: a steady one
// that comes early can't push them out. What stays open is the short time from
// handing a picture over until the refresh that shows it (core::PresentLead).
bool Presenter::PresentStandby() {
    m_ctx->CopyResource(m_back, m_steady);
    const int64_t at = Qpc();
    const HRESULT hr = m_swap->Present(0, 0);
    if (FAILED(hr)) { m_step = core::MotionStep::PresentPicture; return Fail(hr); }
    ++m_standbys;
    m_standbyCheck.Sent();
    if (UINT count = 0; SUCCEEDED(m_swap->GetLastPresentCount(&count))) m_calls[count % std::size(m_calls)] = {count, at, 0, false, count - m_standbys, true};
    m_standbyOut = true;
    return true;
}

// Self-test: this thread stops for 400 ms once a second, right after the steady
// picture went out, and writes down when (the test reads the screen meanwhile).
void Presenter::TestFreeze() {
    const int64_t now = Qpc(), second = HostInfo().qpcFrequency;
    if (!m_freezeAt) m_freezeAt = now + second;
    // While a black or a fully lit picture is up only: the ones that matter.
    if (now < m_freezeAt || !m_strobe.On()) return;
    Sleep(400);
    const int64_t end = Qpc();
    m_freezeAt = end + second * 6 / 10;
    wchar_t path[MAX_PATH + 64]{};
    swprintf(path, std::size(path), L"%ls\\freezes.txt", m_captureFolder);
    FILE* log = nullptr;
    if (_wfopen_s(&log, path, L"a") != 0 || !log) return;
    fprintf(log, "%lld %lld\n", static_cast<long long>(now), static_cast<long long>(end));
    fclose(log);
}

// 1.97, steady motion: the game's newest frame goes to the graphics card to be compared with
// the one before (SteadyDrawing::Compare). Not when that would still be running at `until`,
// when the next picture has to be drawn (0: no such time).
void Presenter::CompareNewest(int64_t until) {
    if (!m_advance || !m_width || m_drawing.Failed() || !m_drawing.Ready()) return;
    TakeCompared();
    if (m_drawing.Comparing()) return;
    if (until && static_cast<double>(until - Qpc()) < 1.3 * m_drawing.compareSeconds * static_cast<double>(HostInfo().qpcFrequency)) return;
    if (!m_drawing.Fit(m_width, m_height, m_format, m_encoding, m_peakNits)) return;
    ID3D11Texture2D* frame = nullptr;
    {
        Lock lock;
        int slot = -1;
        double arrival = 0;
        const uint64_t completed = m_copyFence ? m_copyFence->GetCompletedValue() : UINT64_MAX;
        g.copiesDone = completed;   // So that a fast game writes over the oldest waiting frame, not over this one.
        if (g.ring.generation != m_generation || !g.logic.Queue().Newest(completed, slot, arrival)) return;
        if (arrival <= m_comparedArrival) return;
        m_comparedArrival = arrival;
        m_comparedOwn = g.own[slot];
        // The filter was turned on or off: what it changes isn't motion.
        if (std::exchange(m_comparedUnfiltered, g.unfiltered[slot]) != g.unfiltered[slot]) m_drawing.Forget();
        frame = g.ring.texture[slot];
        frame->AddRef();
        g.ring.lastRead[slot] = ++m_picture;
    }
    m_drawing.Compare(frame);
    frame->Release();
    if (m_readFence && m_ctx4) { m_ctx4->Signal(m_readFence, m_picture); m_ctx->Flush(); }
    ++m_compares;
}

// The compared frame, once the graphics card is done with it. Never waits.
void Presenter::TakeCompared() {
    const auto result = m_drawing.Finish();
    if (!result.done) return;
    bool keep = false, afterHitch = false;
    {
        Lock lock;
        keep = g.clock.Take(m_comparedOwn, result.same);
        afterHitch = g.clock.AfterHitch();
    }
    auto* b = HostInfo().block;
    if (result.same) b->steadyRepeats = b->steadyRepeats + 1;
    else if (result.follow < 0.5f && m_drawing.HasFrame()) b->steadyCuts = b->steadyCuts + 1;
    const bool torn = keep && result.torn && afterHitch;
    if (torn) b->steadyTorn = b->steadyTorn + 1;
    m_drawing.Keep(keep, torn);
    if (keep) m_newArrival = m_comparedArrival;
}

// Waits for the time the next picture is drawn, comparing frames as they come.
void Presenter::CompareUntil(int64_t deadline) {
    const int64_t second = HostInfo().qpcFrequency;
    for (;;) {
        CompareNewest(deadline);
        const int64_t left = deadline - Qpc() - second / 3000;
        if (left <= 0 || left > second || !m_timer || !m_frameEvent) break;
        LARGE_INTEGER due{};
        due.QuadPart = -(left * 10000000 / second);
        const HANDLE wake[]{m_frameEvent, m_timer};
        if (due.QuadPart >= 0 || !SetWaitableTimer(m_timer, &due, 0, nullptr, nullptr, FALSE) || WaitForMultipleObjects(2, wake, FALSE, 1000) != WAIT_OBJECT_0) break;
    }
    SleepUntil(deadline);
}

// Where the display holds this thread, a picture is drawn this far into a refresh at the latest
// (a share of it): the newest frame still gets in, and there is time left to draw.
constexpr double kLateDraw = 0.4;

// What the graphics card needs for a moved-on picture, on top of the lead (core::PresentLead).
double Presenter::DrawingTicks() const {
    return m_advance ? std::min(m_drawing.showSeconds * static_cast<double>(HostInfo().qpcFrequency), 0.5 * m_lead.Offset(m_clock.period)) : 0.0;
}

// When the picture drawn now will be on the screen: a refresh by the display's own clock.
double Presenter::NextShown(int64_t now) const {
    const double period = m_clock.period;
    const double at = static_cast<double>(now);
    if (period <= 0) return at;
    if (m_pace.AtOnce()) return at + DrawingTicks();
    const double from = static_cast<double>(m_timed && m_lastSyncTime ? m_lastSyncTime : m_lastOwnWait ? m_lastOwnWait : now);
    // Drawn shortly before a refresh (m_latching) or in the first half of one (kLateDraw).
    const double passed = (at - from) / period;
    return from + period * ((m_latching ? std::floor(passed) : std::floor(passed + 0.25)) + 1.0);
}

// The pictures are only worth it while the graphics card has the time for them beside the
// game. Looked at once a second; ten seconds in a row above half its time: it can't.
bool Presenter::SteadyFits() {
    const int64_t now = Qpc(), second = HostInfo().qpcFrequency;
    if (!m_loadAt || now - m_loadAt > 2 * second) { m_loadAt = now; m_compares = 0; return true; }
    if (now - m_loadAt < second) return true;
    const double passed = static_cast<double>(now - m_loadAt) / static_cast<double>(second);
    const double load = m_drawing.compareSeconds * m_compares / passed + m_drawing.showSeconds * m_planRefresh;
    m_loadAt = now;
    m_compares = 0;
    m_slowSeconds = load > 0.5 ? m_slowSeconds + 1 : 0;
    return m_selfTest || m_slowSeconds < 10;
}

Params Presenter::BuildParams(const core::RefreshPlan& plan, int64_t now) {
    const Host& host = HostInfo();
    auto* b = host.block;
    const bool hdr = m_encoding != 0;
    const bool scan = m_mode == core::MotionMode::CrtBeam;
    // HDR: always full brightness (the lit refresh uses the display's headroom,
    // see core::MotionDefaultGain); the Brightness setting is for SDR.
    double gain = !hdr && b->motionGainMilli > 0 ? b->motionGainMilli / 1000.0 : core::MotionDefaultGain(m_mode, m_ratio, hdr);
    gain = std::clamp(gain, core::MotionMinGain(m_mode, m_ratio), core::kMotionMaxGain);
    if (m_checkOnly || Steady()) gain = 1.0;   // 1.64 check only: the game's picture as it is. 1.97: nor does steady motion darken anything.
    const double peak = m_peakNits > 0 ? m_peakNits : 800.0;
    m_shaderScan = core::MotionShaderScan(m_mode, scan ? core::CrtScanFromInt(b->motionCrtScan) : core::CrtScan::Rolling);
    // LCD image-retention guard (1.34): the light moves to the neighboring
    // refresh now and then; it changes between cycles only.
    if (plan.newCycle) m_phase = b->motionLcd && !m_selfTest ? core::LcdSaverPhase(core::LcdSaverFor(m_ratio), static_cast<double>(now), static_cast<double>(host.qpcFrequency)) : 0.0;
    Params p{};
    p.ratio = static_cast<float>(m_ratio);
    p.windowStart = static_cast<float>(plan.windowStart);
    p.gain = static_cast<float>(gain);
    p.gamma = static_cast<float>(b->motionGammaMilli >= 1500 && b->motionGammaMilli <= 3000 ? b->motionGammaMilli / 1000.0 : 2.2);
    p.encoding = static_cast<float>(m_encoding);
    p.peakScale = static_cast<float>(m_encoding == 1 ? 80.0 / peak : m_encoding == 2 ? 10000.0 / peak : 1.0);
    // Held steady: every pixel takes the shader's "the game as it is, at the
    // same average brightness" path. Split screen: the left half does.
    p.splitX = plan.hold ? 1e9f : b->motionCompare ? static_cast<float>(m_width / 2) : -1e9f;
    p.scan = static_cast<float>(m_shaderScan);
    p.boost = 1.0f;
    p.ceiling = 1.0f;
    p.phase = static_cast<float>(m_phase);
    // Not on HDR that SDR to HDR or Phosphor made (they already map the picture to the display).
    if (b->hdrMadeBy == static_cast<int32_t>(core::HdrMadeBy::Game)) FillHdrFix(p, m_encoding, m_peakNits);
    return p;
}

void Presenter::Draw(const Params& params, ID3D11ShaderResourceView* const views[3], ID3D11RenderTargetView* target) {
    D3D11_MAPPED_SUBRESOURCE mapped{};
    if (SUCCEEDED(m_ctx->Map(m_cb, 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped))) { memcpy(mapped.pData, &params, sizeof(params)); m_ctx->Unmap(m_cb, 0); }
    const D3D11_VIEWPORT viewport{0, 0, static_cast<float>(m_width), static_cast<float>(m_height), 0, 1};
    m_ctx->RSSetViewports(1, &viewport);
    m_ctx->OMSetRenderTargets(1, &target, nullptr);
    m_ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    m_ctx->VSSetShader(m_vs, nullptr, 0);
    m_ctx->PSSetShader(m_ps, nullptr, 0);
    m_ctx->PSSetConstantBuffers(0, 1, &m_cb);
    m_ctx->PSSetShaderResources(0, 3, views);
    m_ctx->Draw(3, 0);
    ID3D11ShaderResourceView* none[3]{};
    m_ctx->PSSetShaderResources(0, 3, none);
}

bool Presenter::EnsureMeasure() {
    if (m_measure) return true;
    if (m_measureFailed || !m_ms) return false;
    D3D11_TEXTURE2D_DESC d{};
    d.Width = core::kAblBins; d.Height = 1; d.MipLevels = 1; d.ArraySize = 1;
    d.Format = DXGI_FORMAT_R32G32_FLOAT; d.SampleDesc.Count = 1; d.Usage = D3D11_USAGE_DEFAULT; d.BindFlags = D3D11_BIND_RENDER_TARGET;
    bool ok = SUCCEEDED(m_dev->CreateTexture2D(&d, nullptr, &m_measure)) && SUCCEEDED(m_dev->CreateRenderTargetView(m_measure, nullptr, &m_measureRtv));
    d.Usage = D3D11_USAGE_STAGING; d.BindFlags = 0; d.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    for (auto*& r : m_measureRead) ok = ok && SUCCEEDED(m_dev->CreateTexture2D(&d, nullptr, &r));
    if (!ok) {
        m_measureFailed = true;
        SafeRelease(m_measureRtv); SafeRelease(m_measure);
        for (auto*& r : m_measureRead) SafeRelease(r);
    }
    return ok;
}

// 1.33 bright-scene guard: a histogram of the newest frame's light as the lit
// refresh shows it; reads back an earlier frame's result when the GPU has it.
// Never waits.
bool Presenter::Measure(const Params& params, ID3D11ShaderResourceView* view, float* bins) {
    if (!view || !EnsureMeasure()) return false;
    D3D11_MAPPED_SUBRESOURCE mapped{};
    if (SUCCEEDED(m_ctx->Map(m_cb, 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped))) { memcpy(mapped.pData, &params, sizeof(params)); m_ctx->Unmap(m_cb, 0); }
    const D3D11_VIEWPORT viewport{0, 0, static_cast<float>(core::kAblBins), 1, 0, 1};
    m_ctx->RSSetViewports(1, &viewport);
    m_ctx->OMSetRenderTargets(1, &m_measureRtv, nullptr);
    m_ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    m_ctx->VSSetShader(m_vs, nullptr, 0);
    m_ctx->PSSetShader(m_ms, nullptr, 0);
    m_ctx->PSSetConstantBuffers(0, 1, &m_cb);
    m_ctx->PSSetShaderResources(0, 1, &view);
    m_ctx->Draw(3, 0);
    ID3D11ShaderResourceView* none = nullptr;
    m_ctx->PSSetShaderResources(0, 1, &none);
    const UINT n = static_cast<UINT>(std::size(m_measureRead));
    m_ctx->CopyResource(m_measureRead[m_measureNext % n], m_measure);
    ++m_measureNext;
    if (m_measureNext < n) return false;
    ID3D11Texture2D* oldest = m_measureRead[m_measureNext % n];
    if (FAILED(m_ctx->Map(oldest, 0, D3D11_MAP_READ, D3D11_MAP_FLAG_DO_NOT_WAIT, &mapped))) return false;
    memcpy(bins, mapped.pData, sizeof(float) * 2 * core::kAblBins);
    m_ctx->Unmap(oldest, 0);
    return true;
}

bool Presenter::SavePicture(ID3D11Texture2D* staging, int number) {
    D3D11_TEXTURE2D_DESC desc{};
    staging->GetDesc(&desc);
    D3D11_MAPPED_SUBRESOURCE mapped{};
    if (FAILED(m_ctx->Map(staging, 0, D3D11_MAP_READ, 0, &mapped))) return false;
    wchar_t path[MAX_PATH + 64]{};
    swprintf(path, std::size(path), L"%ls\\refresh%03d.bmp", m_captureFolder, number);
    WriteBmp(path, static_cast<const uint8_t*>(mapped.pData), mapped.RowPitch, desc.Width, desc.Height, m_format == DXGI_FORMAT_B8G8R8A8_UNORM);
    m_ctx->Unmap(staging, 0);
    return true;
}

void Presenter::SaveKept() {
    for (size_t i = 0; i < m_kept.size(); ++i) {
        SavePicture(m_kept[i], static_cast<int>(i));
        m_kept[i]->Release();
    }
    m_kept.clear();
}

// Self-test only: one line per picture about to be presented (what it is), and
// the picture itself for the first few once things have settled.
void Presenter::Capture(const core::RefreshPlan& plan, int missed) {
    int saved = -1;
    const bool eightBit = m_format == DXGI_FORMAT_B8G8R8A8_UNORM || m_format == DXGI_FORMAT_R8G8B8A8_UNORM;
    // The gentle start (kCaptureEase): two seconds of dimming, then half a second into the strobing.
    if (m_picture > 30 + (m_testEase ? static_cast<uint64_t>(core::StrobeSwitch::kGlideSeconds * m_planRefresh) : 0u) && (!m_advance || HostInfo().block->steadyAdvanced > 30) && m_captureTaken < m_captureCount && m_back && eightBit) {
        D3D11_TEXTURE2D_DESC desc{};
        m_back->GetDesc(&desc);
        desc.BindFlags = 0; desc.MiscFlags = 0; desc.Usage = D3D11_USAGE_STAGING; desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        ID3D11Texture2D* staging = nullptr;
        if (SUCCEEDED(m_dev->CreateTexture2D(&desc, nullptr, &staging))) {
            m_ctx->CopyResource(staging, m_back);
            if (m_testWaits) {
                // Saved after the last one: saving takes most of a refresh, between drawing a picture for a moment and
                // handing it over. This display shows a late picture late, so that alone would make the motion uneven.
                m_kept.push_back(staging);
                saved = m_captureTaken;
            } else {
                if (SavePicture(staging, m_captureTaken)) saved = m_captureTaken;
                staging->Release();
            }
        }
        ++m_captureTaken;
    }
    if (m_captureLines >= kCaptureLines) return;
    if (!m_captureLog) {
        wchar_t path[MAX_PATH + 64]{};
        swprintf(path, std::size(path), L"%ls\\refreshes.txt", m_captureFolder);
        if (_wfopen_s(&m_captureLog, path, L"w") != 0) m_captureLog = nullptr;
    }
    if (!m_captureLog) return;
    // Read by core::ParseCaptureLog: picture, step of the scan, new cycle, new game frame,
    // held steady, refreshes the display repeated before it, saved picture's number, when its turn began (ms).
    // The made-up display of m_testWaits knows when the picture before went up; the turn begins by the clock after a late one.
    const double began = m_testWaits && m_testShown > 0 ? m_testShown : static_cast<double>(m_wake);
    fprintf(m_captureLog, "%llu %.3f %d %d %d %d %d %.3f\n", static_cast<unsigned long long>(m_picture), plan.windowStart, plan.newCycle ? 1 : 0,
            plan.latched ? 1 : 0, plan.hold ? 1 : 0, missed, saved, began * 1000.0 / static_cast<double>(HostInfo().qpcFrequency));
    fflush(m_captureLog);
    ++m_captureLines;
}

void Presenter::WriteBlock(const core::RefreshPlan& plan) {
    auto* b = HostInfo().block;
    uint64_t dropped = 0, holds = 0;
    bool selfPaced = false;
    {
        Lock lock;
        dropped = g.logic.Queue().dropped;
        holds = g.logic.Health().holds;
        selfPaced = g.logic.selfPaced;
    }
    // The block's counters only ever go up; the logic's start over with every new plan.
    b->motionSubframes = b->motionSubframes + 1;
    if (plan.latched) b->motionFrames = b->motionFrames + 1;
    if (plan.newCycle && !plan.latched) b->motionLate = b->motionLate + 1;
    if (dropped > m_seenDropped) b->motionDropped = b->motionDropped + (dropped - m_seenDropped);
    m_seenDropped = dropped;
    if (holds > m_seenHolds) b->motionPauses = b->motionPauses + (holds - m_seenHolds);
    m_seenHolds = holds;
    b->motionHold = plan.hold ? 1 : 0;
    b->motionSelfPaced = selfPaced ? 1 : 0;
    b->motionTimed = m_timed ? 1 : 0;
    b->motionQueueKeep = plan.queueDepth;
    b->motionShaderScan = m_shaderScan;
    b->motionLcdPhaseMilli = static_cast<int32_t>(std::lround(m_phase * 1000.0));
    b->motionAblBudgetNits = m_ablBudget;
    b->motionAblLimitNits = m_ablLimit;
    WriteHdrFixState(!b->hdrFixOn ? core::kHdrFixOff
                     : b->hdrMadeBy != static_cast<int32_t>(core::HdrMadeBy::Game) ? core::kHdrFixMadeHdr
                     : m_encoding ? core::kHdrFixRunning : core::kHdrFixWaitingForHdr);
    b->motionWait = static_cast<int32_t>(core::MotionWait::None);
    b->motionHave = core::kMotionHaveAll & ~(m_copyFence ? 0u : static_cast<uint32_t>(core::kMotionHaveFence));
    b->motionCheckOnly = m_checkOnly ? 1 : 0;
    b->motionLocked = m_lock.locked ? 1 : 0;
    b->motionOwnPace = Steady() || m_lock.selfPaced || m_timed || m_testStandby ? 1 : 0;
    if (m_lock.fast > m_seenFast) b->motionFast = b->motionFast + (m_lock.fast - m_seenFast);
    m_seenFast = m_lock.fast;
    if (m_lock.losses > m_seenLosses) b->motionLockLosses = b->motionLockLosses + static_cast<uint32_t>(m_lock.losses - m_seenLosses);
    m_seenLosses = m_lock.losses;
    b->motionTurnMicros = static_cast<uint32_t>(std::lround(std::clamp(m_turn * 1e6 / static_cast<double>(HostInfo().qpcFrequency), 0.0, 4e9)));
    // 1.68: where each picture landed (g_landing lasts as long as the game, as the block does).
    const double qpcMicros = 1e6 / static_cast<double>(HostInfo().qpcFrequency);
    const auto micros = [&](double ticks) { return static_cast<int32_t>(std::lround(std::clamp(ticks * qpcMicros, -2e9, 2e9))); };
    const auto nanos = [&](double ticks) { return static_cast<uint32_t>(std::lround(std::clamp(ticks * qpcMicros * 1000.0, 0.0, 4e9))); };
    b->motionLandPictures = g_landing.pictures;
    b->motionLandOnTime = g_landing.onTime;
    b->motionLandShared = g_landing.shared;
    b->motionLandRepeats = g_landing.repeats;
    b->motionLandSlips = g_landing.slips;
    b->motionLandLongest = g_landing.longest;
    b->motionLandMillis = static_cast<uint64_t>(g_landingTicks * 1000 / HostInfo().qpcFrequency);
    b->motionPeriodSamples = g_landing.periodSamples;
    b->motionPeriodOff = g_landing.periodOff;
    b->motionPeriodMinNanos = nanos(g_landing.periodMin);
    b->motionPeriodMaxNanos = nanos(g_landing.periodMax);
    b->motionScreenSamples = g_landing.screenSamples;
    b->motionScreenMinMicros = micros(g_landing.screenMin);
    b->motionScreenMaxMicros = micros(g_landing.screenMax);
    b->motionScreenAvgMicros = micros(g_landing.ScreenAverage());
    b->motionPeriodNoise = g_landing.periodNoise;
    b->motionPeriodLong = g_landing.periodLong;
    b->motionPeriodShort = g_landing.periodShort;
    b->motionPeriodWhole = g_landing.periodWhole;
    b->motionAgeSamples = g_landing.ageSamples;
    b->motionAgeMinMicros = micros(g_landing.ageMin);
    b->motionAgeMaxMicros = micros(g_landing.ageMax);
    b->motionAgeAvgMicros = micros(g_landing.AgeAverage());
    b->motionLeadMicros = m_latching ? micros(m_lead.lead) : 0;
    b->motionLeadLates = static_cast<uint32_t>(m_lead.lates);
    WriteProof();
    b->motionStandby = m_standbyOut ? 1 : 0;
    b->steadyCompareMicros = static_cast<uint32_t>(std::lround(std::clamp(m_drawing.compareSeconds, 0.0, 1.0) * 1e6));
    b->steadyShowMicros = static_cast<uint32_t>(std::lround(std::clamp(m_drawing.showSeconds, 0.0, 1.0) * 1e6));
    // Check only: the regular limiter keeps pacing the game (GamePacing).
    SetState(m_checkOnly && !Steady() ? core::MotionState::Checking : core::MotionState::Running);
}

void Presenter::Run() {
    const Host& host = HostInfo();
    auto* b = host.block;
    m_wake = Qpc();
    while (!g_stop.load(std::memory_order_relaxed)) {
        Pump();
        const int64_t now = Qpc();
        Track(now);
        if (!m_active) { Sleep(10); m_wake = Qpc(); continue; }
        if (m_replan || b->motionSequence != m_sequence || static_cast<core::MotionMode>(b->motionMode) != m_mode) Replan();
        if (m_mode != core::MotionMode::BlackFrames && m_mode != core::MotionMode::CrtBeam && !Steady()) { Sleep(10); m_wake = Qpc(); continue; }

        if (const int32_t why = GivenUp(now)) {
            // The game goes on as without motion clarity: its own picture, its own pace.
            m_step = core::MotionStep::Mode;
            NoteStep(m_step, error = why);
            unsupported = true;
            break;
        }

        // What this refresh shows.
        core::RefreshPlan plan;
        ID3D11ShaderResourceView* views[3]{};
        bool ready = false, reconfigure = false, unfiltered = false;
        double arrival = 0;   // 1.77: when the game handed over the frame this picture starts showing.
        uint32_t have = m_rtv ? core::kMotionHaveSwapChain : 0;   // 1.63: what is there, for the report when nothing shows.
        const int missed = m_swap && m_shown ? Missed(m_wake) : 0;
        if (missed > 0) b->motionMissed = b->motionMissed + static_cast<uint64_t>(missed);
        {
            Lock lock;
            // The display's HDR brightness can change without the ring being made again (the window moved, HDR calibration).
            m_peakNits = g.ring.peakNits;
            m_fullFrameNits = g.ring.fullFrameNits;
            if (g.ring.texture[0]) have |= core::kMotionHaveImages;
            if (g.logic.Queue().HasFrame() || g.logic.Queue().Waiting() > 0) have |= core::kMotionHaveFrame;
            if (g.ring.generation != m_generation || (m_resize && m_swap)) reconfigure = true;
            else if ((have & core::kMotionHaveImages) && (have & core::kMotionHaveFrame)) {
                const uint64_t completed = m_copyFence ? m_copyFence->GetCompletedValue() : UINT64_MAX;
                g.copiesDone = completed;
                if (m_copyFence) have |= core::kMotionHaveFence;
                if (completed > 0) have |= core::kMotionHaveCopy;
                plan = g.logic.BeginRefresh(static_cast<double>(m_wake), m_clock.period, m_noHold ? 0 : missed, completed);
                ready = plan.show;
                if (ready) {
                    if (plan.latched) arrival = g.logic.Queue().ShownArrival();
                    unfiltered = g.unfiltered[plan.slots[0]];
                    ++m_picture;
                    for (int i = 0; i < 3; ++i) {
                        const int slot = plan.slots[i];
                        views[i] = g.ring.view[slot];
                        views[i]->AddRef();
                        g.ring.lastRead[slot] = m_picture;
                    }
                }
            }
        }
        if (reconfigure) {
            if (!Reconfigure()) break;
            m_wake = Qpc();   // A picture's turn starts here (core::RefreshLock measures it).
            continue;
        }
        if (!ready || !m_rtv) {
            // No frame from the game yet (or its first copy isn't finished).
            b->motionHave = have;
            Sleep(1);
            m_wake = Qpc();
            continue;
        }

        // 1.64: nothing strobes without the proof that the display takes one
        // picture per refresh (and nothing at all without the app's word, 1.98).
        // It stops at once and starts again at a cycle's start only. 1.89: the proof is
        // core::StrobeGuard's, by the display's own numbers for the picture before this one,
        // and a steady picture has to be waiting in case this one comes too late.
        const bool appThere = m_selfTest || m_app.There(b->motionAppBeat, static_cast<double>(now) / static_cast<double>(host.qpcFrequency));
        const bool mayStrobe = !m_checkOnly && !Steady() && appThere && core::MotionMayStrobe(!m_checkOnly, m_selfTest, m_selfTest && !m_needLock, g_guard.MayStrobe() && m_standbyOut);
        if (!m_strobe.Next(mayStrobe, plan.newCycle, 1.0 / (m_planRefresh > 0 ? m_planRefresh : 120.0), m_selfTest && !m_testEase)) plan.hold = true;
        b->motionStrobing = m_strobe.On() ? 1 : 0;
        {
            Lock lock;
            g.logic.TimeGame(mayStrobe);
        }

        // 1.97: the newest frame, moved on to the moment this picture is on the screen. Until
        // the shaders are ready and a frame is compared: the frame as it is.
        if (m_advance) {
            if (!m_drawing.Start(m_dev, m_ctx)) {
                m_step = core::MotionStep::Mode;
                Fail(m_drawing.Error(), true);
            } else if (!SteadyFits()) {
                m_step = core::MotionStep::Mode;
                NoteStep(m_step, error = core::kMotionErrorSlow);
                unsupported = true;
            }
            if (error) { for (auto*& v : views) SafeRelease(v); break; }
            TakeCompared();
            if (m_drawing.HasFrame()) {
                double advance = 0;
                {
                    Lock lock;
                    advance = g.clock.For(NextShown(Qpc()), m_clock.period);
                }
                if (ID3D11ShaderResourceView* shown = m_drawing.Show(static_cast<float>(advance), b->motionCompare != 0)) {
                    for (auto*& v : views) { v->Release(); v = shown; v->AddRef(); }
                    unfiltered = m_comparedUnfiltered;
                    b->steadyAdvanced = b->steadyAdvanced + 1;
                    b->steadyAdvanceMilli = static_cast<int32_t>(std::lround(advance * 1000.0));
                }
                arrival = std::exchange(m_newArrival, 0.0);
            }
        }

        Params params = BuildParams(plan, now);
        // Bright-scene guard (1.33, HDR; black frames and CRT beam's global
        // refresh light the whole screen at once): keeps the lit refresh within
        // the display's full-screen brightness, so an OLED's own limiter doesn't dim it.
        m_ablBudget = m_ablLimit = 0;
        const bool wholeScreen = m_mode == core::MotionMode::BlackFrames || !(m_shaderScan & core::kShaderScanRolling);
        const float steadyGain = static_cast<float>(m_strobe.SteadyGain(params.gain));   // 1.98: as bright as the game's own picture while nothing strobes.
        if (plan.hold) params.gain = steadyGain;
        if (!m_selfTest || m_testEase) {
            m_ease.Next(!plan.hold, plan.newCycle, m_ratio, 1.0 / (m_planRefresh > 0 ? m_planRefresh : 120.0), wholeScreen);
            params.soft = plan.hold ? 0.0f : static_cast<float>(1.0 - m_ease.depth);
            if (plan.hold) params.gain *= static_cast<float>(m_ease.level);
        }
        if (m_encoding != 0 && wholeScreen && !plan.hold) {
            const double peak = m_peakNits > 0 ? m_peakNits : 800.0;
            const double budget = core::AblBudgetNits(m_fullFrameNits, peak);
            float bins[2 * core::kAblBins]{};
            if (plan.newCycle && Measure(params, views[0], bins)) {
                m_ablTarget = core::AblTargetCeiling(bins, peak, budget, m_ratio * params.gain);
                m_ablHave = true;
                b->motionAblReads = b->motionAblReads + 1;
            }
            if (m_ablHave) {
                m_ablBudget = static_cast<int32_t>(std::lround(budget));
                if (plan.newCycle) m_abl.Update(m_ablTarget);   // It changes between cycles only.
                const double v = m_abl.value;
                params.ceiling = static_cast<float>(v);
                if (v < 0.999) m_ablLimit = static_cast<int32_t>(std::lround(v * peak));
            }
        } else if (m_ablHave) {
            m_abl.Reset();
            m_ablHave = false;
        }

        Draw(params, views, m_rtv);
        // 1.89: the same moment as a steady picture, for PresentStandby. Only where this
        // thread sets the pace: wherever the display reports its timing (notHeld).
        // Steady motion has no dark picture to be caught in: a late one leaves the one before.
        const bool steadyBehind = m_steadyRtv && !Steady() && !m_standbyFails && !m_testBare && (m_testStandby || m_timed);
        if (steadyBehind) {
            params.splitX = 1e9f;
            params.ceiling = 1.0f;
            params.gain = steadyGain;   // Without m_ease's correction: it may stay up for long.
            Draw(params, views, m_steadyRtv);
        }
        for (auto*& v : views) SafeRelease(v);
        DrawSplitMarks(m_rtv);
        // 2.26: not under Phosphor's filter. In Vulkan games its module tells whether that can be on.
        const bool osdInside = !unfiltered || (b->motionApi == core::kMotionApiVulkan && !m_phosphorHere);
        b->motionOsdShown = osdInside && DrawOsd(m_rtv) ? m_osdSeq : 0;   // 1.85: Flatline.exe hides its own overlay window while this holds.
        if (steadyBehind) {
            DrawSplitMarks(m_steadyRtv);
            if (osdInside) DrawOsd(m_steadyRtv);
        }
        if (m_readFence && m_ctx4) m_ctx4->Signal(m_readFence, m_picture);
        if (m_selfTest) Capture(plan, missed);
        Show();
        TellPhosphor(unfiltered);
        // One picture per refresh: the call returns once the display has taken
        // the picture before this one. Where it doesn't (1.64), this thread
        // waits for the refresh itself and the proof is gone.
        const int64_t turnStart = m_wake;
        const int64_t presentAt = Qpc();
        // Steady motion waits for the refresh itself, so its picture must not wait in line as well:
        // without the tearing flag this shows the newest one at the next refresh, whole.
        const HRESULT hr = m_swap->Present(m_noSync || Steady() ? 0 : 1, m_standbyOut ? DXGI_PRESENT_RESTART : 0);
        m_standbyOut = false;
        const int64_t done = Qpc();
        if (m_unseen > 0 && --m_unseen == 0) SetLayeredWindowAttributes(m_window, 0, 255, LWA_ALPHA);
        if (UINT count = 0; SUCCEEDED(hr) && SUCCEEDED(m_swap->GetLastPresentCount(&count))) {
            m_lastCall = count % std::size(m_calls);
            m_calls[m_lastCall] = {count, presentAt, arrival, m_latching && m_pace.BySignal(), count - m_standbys, false};
        }
        if (Steady()) {
            const double ready = static_cast<double>(presentAt) + DrawingTicks();
            m_pace.Handed(static_cast<double>(presentAt));
            if (m_testWaits) {   // Ready in time: up when the one before is done. Too late: up at once.
                const bool inTime = ready <= m_testDone;
                m_testShown = inTime ? m_testDone : ready;
                m_testSignal = inTime ? m_testDone : ready + m_clock.period;
                m_testDone = inTime ? m_testDone + m_clock.period : m_testSignal;
            }
        }
        m_wake = done;
        if (FAILED(hr)) { m_step = core::MotionStep::PresentPicture; Fail(hr); break; }
        if (m_captureTaken >= m_captureCount) SaveKept();
        TakeOsd();
        MakeSplitMarks();
        CompareNewest(0);
        if (hr != S_OK) {
            // Not a failure, but not a shown picture either (the window is covered, for one).
            b->motionPresentStatus = static_cast<int32_t>(hr);
            b->motionPresentStatusCount = b->motionPresentStatusCount + 1;
        }
        const double busy = static_cast<double>(done - turnStart);
        m_turn = m_turn > 0 ? m_turn + (busy - m_turn) * 0.05 : busy;
        // Steady motion always sets its own pace: drawn shortly before each refresh, with the newest
        // frame, and the graphics card compares frames in the time between. Its own waits would pass
        // for the display's, so its pictures are no proof that the display holds one per refresh.
        // 2.17: nor does anything else leave the pace to a display that reports its timing. Strobing needs a
        // steady picture in waiting, and one that holds this thread would never have let it.
        const bool notHeld = Steady() || m_lock.Update(static_cast<double>(done), busy, m_clock.period, m_surplus) || m_timed || m_testStandby;
        m_surplus = 0;
        m_latching = false;
        if (notHeld) {
            // 1.77: by the vblank signal and the display's own times, the next picture
            // goes out m_lead before the next vblank, with the game's newest frame
            // (core::PresentLead). Its turn starts after that wait.
            // 2.00: steady motion's picture after a late one goes by the clock, not by a signal (core::SteadyPace).
            const bool byClock = !m_pace.BySignal();
            const bool byVblank = byClock || WaitForRefresh(turnStart);
            if (!byVblank) m_pace.Reset();
            m_latching = m_clock.period > 0 && ((byVblank && m_timed) || m_testStandby || m_testWaits);
            if (m_latching) {
                if (steadyBehind && !PresentStandby()) break;
                if (m_testFreeze) TestFreeze();
                const double offset = m_lead.Offset(m_clock.period);
                double due = static_cast<double>(m_lastOwnWait) + offset - DrawingTicks();
                if (Steady()) {
                    due = m_pace.Next(static_cast<double>(m_lastOwnWait), m_clock.period, offset, DrawingTicks());
                    if (m_pace.AtOnce()) {
                        b->steadyLate = b->steadyLate + 1;
                        // Here and not in Missed: with G-SYNC or VRR a late picture still gets a refresh of its own.
                        if (std::exchange(m_calls[m_lastCall].latched, false)) m_lead.Landed(true, m_clock.period);
                    }
                }
                if (offset > 0 && m_advance) CompareUntil(static_cast<int64_t>(due));
                else if (offset > 0) SleepUntil(m_lastOwnWait + static_cast<int64_t>(offset));
            }
            m_lock.Waited();
            m_wake = Qpc();
        } else if (m_advance && m_clock.period > 0) {
            // The display holds this thread, which now is right after a refresh. Waiting for the
            // comparison, and for frames that still come, shows them a refresh sooner.
            CompareUntil(done + static_cast<int64_t>(kLateDraw * m_clock.period - m_drawing.showSeconds * static_cast<double>(host.qpcFrequency)));
        }
        if (!m_readFence) g_readsDone.store(m_picture, std::memory_order_relaxed);
        // The logic counts the picture on screen and those waiting; DXGI counts
        // those waiting behind the one this thread is handing over.
        // Steady motion: always one. A longer queue covers for missed refreshes, which only strobing has to fear, and adds a refresh of lag.
        // With a steady picture in waiting (1.89): room for both, or the present call waits. Neither piles up.
        if (const int latency = Steady() ? 1 : m_standbyOut ? 3 : std::max(1, plan.queueDepth - 1); latency != m_latency && m_dxgiDevice) {
            m_latency = latency;
            m_dxgiDevice->SetMaximumFrameLatency(static_cast<UINT>(latency));
        }
        WriteBlock(plan);
    }
    Hide(error ? (unsupported ? core::MotionState::Unsupported : core::MotionState::Failed) : core::MotionState::Off, error);
}

DWORD WINAPI ThreadMain(void*) {
    t_presenter = true;
    const flatline::sdrhdr::OwnCalls own;   // SDR to HDR must not convert this thread's swap chain.
    {
        Presenter presenter;
        if (presenter.Init()) {
            g_phase.store(kReady);
            presenter.Run();
        }
        g_threadError = presenter.error;
        g_threadUnsupported = presenter.unsupported;
    }
    if (g_threadError) g_phase.store(kFailed);
    return 0;
}

// ---------------------------------------------------------------------------
// The game's thread: grabbers copy the game's finished frame into the ring.
// ---------------------------------------------------------------------------

// A Direct3D 11 or 12 game.
class DxgiGame final : public Game {
public:
    DxgiGame(IDXGISwapChain* swapChain, UINT syncInterval, UINT flags, const DXGI_PRESENT_PARAMETERS* parameters, PresentFn present, Present1Fn present1)
        : chain(swapChain), m_syncInterval(syncInterval), m_flags(flags), m_parameters(parameters), m_present(present), m_present1(present1) {}
    void* Key() const override { return chain; }
    bool Fullscreen() override {
        BOOL state = FALSE;
        return SUCCEEDED(chain->GetFullscreenState(&state, nullptr)) && state;
    }
    Look Describe(GameFrame& frame) override {
        if (FAILED(flatline::sdrhdr::GetRealDesc(chain, &m_desc))) return Look::NotNow;   // 1.43: the real format when SDR to HDR converted it.
        DXGI_FORMAT typeless{};
        if (m_desc.SampleDesc.Count != 1 || !FormatFamily(m_desc.BufferDesc.Format, typeless, frame.format)) return Look::Unsupported;
        frame.window = m_desc.OutputWindow;
        frame.width = m_desc.BufferDesc.Width;
        frame.height = m_desc.BufferDesc.Height;
        return Look::Good;
    }
    Grabber* Connect(HRESULT& hr, uint32_t& api) override;
    uint32_t ColorSerial() override { return flatline::pacer::ColorSpaceSerial(); }
    void ReadOutput(int& encoding, double& peakNits, double& fullFrameNits) override { ReadChainOutput(chain, m_desc.BufferDesc.Format, encoding, peakNits, fullFrameNits); }
    void Present(bool covered) override {
        UINT flags = m_flags;
        if (covered && (m_desc.Flags & DXGI_SWAP_CHAIN_FLAG_ALLOW_TEARING) && m_desc.Windowed) flags |= DXGI_PRESENT_ALLOW_TEARING;
        result = CallPresent(chain, covered ? 0 : m_syncInterval, flags, m_parameters, m_present, m_present1);
    }

    IDXGISwapChain* const chain;
    HRESULT result = S_OK;

private:
    const UINT m_syncInterval, m_flags;
    const DXGI_PRESENT_PARAMETERS* const m_parameters;
    const PresentFn m_present;
    const Present1Fn m_present1;
    DXGI_SWAP_CHAIN_DESC m_desc{};
};

// 2.26: whether Phosphor's picture can be copied where the back buffer would be.
bool SameFamily(DXGI_FORMAT a, DXGI_FORMAT b) {
    DXGI_FORMAT familyA{}, familyB{}, view{};
    return FormatFamily(a, familyA, view) && FormatFamily(b, familyB, view) && familyA == familyB;
}
bool Replaces(ID3D11Texture2D* picture, ID3D11Texture2D* back) {
    D3D11_TEXTURE2D_DESC a{}, b{};
    picture->GetDesc(&a);
    back->GetDesc(&b);
    return a.Width == b.Width && a.Height == b.Height && a.MipLevels == 1 && a.ArraySize == 1 && a.SampleDesc.Count == 1 && SameFamily(a.Format, b.Format);
}
D3D12_RESOURCE_DESC DescOf(ID3D12Resource* resource) {
#if defined(_MSC_VER)
    return resource->GetDesc();
#else
    D3D12_RESOURCE_DESC desc{};
    resource->GetDesc(&desc);
    return desc;
#endif
}
bool Replaces(ID3D12Resource* picture, ID3D12Resource* back) {
    const auto a = DescOf(picture), b = DescOf(back);
    return a.Dimension == D3D12_RESOURCE_DIMENSION_TEXTURE2D && a.Width == b.Width && a.Height == b.Height && a.MipLevels == 1 && a.DepthOrArraySize == 1 &&
           a.SampleDesc.Count == 1 && SameFamily(a.Format, b.Format);
}

// The game's picture as it was before Phosphor's filter, where Phosphor has it for this present: `back` is that one then.
// Steady motion only: black frames and CRT beam move nothing, and the filter belongs under their light, not over it.
template <class Picture>
bool TakeUnfiltered(IDXGISwapChain* swapChain, Picture*& back) {
    if (!SteadyMode()) return false;
    IUnknown* held = nullptr;
    UINT size = sizeof(held);
    if (FAILED(swapChain->GetPrivateData(flatline::phosphor::kUnfilteredPicture, &size, &held)) || !held) return false;
    Picture* picture = nullptr;
    held->QueryInterface(__uuidof(Picture), reinterpret_cast<void**>(&picture));
    held->Release();
    const bool taken = picture && Replaces(picture, back);
    if (taken) std::swap(picture, back);
    SafeRelease(picture);
    return taken;
}

class Grabber11 final : public Grabber {
public:
    ~Grabber11() override {
        m_ring.Close();
        SafeRelease(m_ctx); SafeRelease(m_dev);
    }

    bool Init(IDXGISwapChain* swapChain) {
        api = core::kMotionApiD3D11;
        if (FAILED(hr = swapChain->GetDevice(__uuidof(ID3D11Device), reinterpret_cast<void**>(&m_dev))) || !m_dev) return false;
        m_dev->GetImmediateContext(&m_ctx);
        if (!m_ctx) { hr = E_FAIL; return false; }
        IDXGIDevice* dxgiDevice = nullptr;
        IDXGIAdapter* dxgiAdapter = nullptr;
        if (SUCCEEDED(m_dev->QueryInterface(__uuidof(IDXGIDevice), reinterpret_cast<void**>(&dxgiDevice))) && dxgiDevice &&
            SUCCEEDED(dxgiDevice->GetAdapter(&dxgiAdapter)) && dxgiAdapter) {
            DXGI_ADAPTER_DESC d{};
            if (SUCCEEDED(dxgiAdapter->GetDesc(&d))) { adapter.luid = d.AdapterLuid; adapter.software = d.VendorId == 0x1414 && d.DeviceId == 0x8c; }
        }
        SafeRelease(dxgiAdapter);
        SafeRelease(dxgiDevice);
        return true;
    }

    bool Open(const HANDLE handles[kSlots], HANDLE fence) override { return SUCCEEDED(hr = m_ring.Open(m_dev, m_ctx, handles, fence)); }

    Copied Copy(Game& game, int slot, uint64_t& fence) override {
        ID3D11Texture2D* back = nullptr;
        // 1.43: the real back buffer, not SDR to HDR's stand-in.
        if (FAILED(hr = flatline::sdrhdr::GetRealBuffer(static_cast<DxgiGame&>(game).chain, 0, __uuidof(ID3D11Texture2D), reinterpret_cast<void**>(&back))) || !back) return Copied::Failed;
        unfiltered = TakeUnfiltered(static_cast<DxgiGame&>(game).chain, back);
        m_ctx->CopyResource(m_ring[slot], back);
        back->Release();
        fence = m_ring.Done();   // The game's own present follows only after its wait.
        return Copied::Done;
    }

private:
    ID3D11Device* m_dev = nullptr;
    ID3D11DeviceContext* m_ctx = nullptr;
    Ring11 m_ring;
};

D3D12_RESOURCE_BARRIER Transition(ID3D12Resource* resource, D3D12_RESOURCE_STATES before, D3D12_RESOURCE_STATES after) {
    D3D12_RESOURCE_BARRIER b{};
    b.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    b.Transition.pResource = resource;
    b.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
    b.Transition.StateBefore = before;
    b.Transition.StateAfter = after;
    return b;
}

class Grabber12 final : public Grabber {
public:
    ~Grabber12() override {
        WaitIdle();
        Close();
        for (auto& c : m_cmds) { SafeRelease(c.picture); SafeRelease(c.list); SafeRelease(c.allocator); }
        if (m_event) CloseHandle(m_event);
        SafeRelease(m_queue); SafeRelease(m_dev);
    }

    bool Init(IDXGISwapChain* swapChain) {
        api = core::kMotionApiD3D12;
        ID3D12CommandQueue* queue = nullptr;
        if (FAILED(swapChain->GetDevice(__uuidof(ID3D12CommandQueue), reinterpret_cast<void**>(&queue))) || !queue) {
            queue = LastQueue();
            if (queue) queue->AddRef();
        }
        if (!queue) { hr = E_NOINTERFACE; return false; }
        m_queue = queue;
        D3D12_COMMAND_QUEUE_DESC qd{};
#if defined(_MSC_VER)
        qd = m_queue->GetDesc();
#else
        m_queue->GetDesc(&qd);
#endif
        if (qd.Type != D3D12_COMMAND_LIST_TYPE_DIRECT) { hr = E_NOINTERFACE; return false; }
        if (FAILED(hr = m_queue->GetDevice(__uuidof(ID3D12Device), reinterpret_cast<void**>(&m_dev)))) return false;
        // Asked for with every frame, never kept: a reference of Flatline's on the
        // game's swap chain would keep it alive when the game makes a new one.
        IDXGISwapChain3* chain3 = nullptr;
        if (FAILED(hr = swapChain->QueryInterface(__uuidof(IDXGISwapChain3), reinterpret_cast<void**>(&chain3))) || !chain3) return false;
        chain3->Release();
        m_event = CreateEventW(nullptr, FALSE, FALSE, nullptr);
        for (auto& c : m_cmds) {
            if (FAILED(hr = m_dev->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, __uuidof(ID3D12CommandAllocator), reinterpret_cast<void**>(&c.allocator)))) return false;
            if (FAILED(hr = m_dev->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, c.allocator, nullptr, __uuidof(ID3D12GraphicsCommandList), reinterpret_cast<void**>(&c.list)))) return false;
            c.list->Close();
        }
#if defined(_MSC_VER)
        adapter.luid = m_dev->GetAdapterLuid();
#else
        m_dev->GetAdapterLuid(&adapter.luid);
#endif
        // Which card that is: the software renderer has its own vendor and device numbers.
        HMODULE dxgi = GetModuleHandleW(L"dxgi.dll");
        using CreateFactoryFn = HRESULT(WINAPI*)(REFIID, void**);
        const auto createFactory = dxgi ? reinterpret_cast<CreateFactoryFn>(reinterpret_cast<void*>(GetProcAddress(dxgi, "CreateDXGIFactory1"))) : nullptr;
        IDXGIFactory4* factory = nullptr;
        if (createFactory && SUCCEEDED(createFactory(__uuidof(IDXGIFactory4), reinterpret_cast<void**>(&factory))) && factory) {
            IDXGIAdapter1* a = nullptr;
            DXGI_ADAPTER_DESC1 d{};
            if (SUCCEEDED(factory->EnumAdapterByLuid(adapter.luid, __uuidof(IDXGIAdapter1), reinterpret_cast<void**>(&a))) && a && SUCCEEDED(a->GetDesc1(&d)))
                adapter.software = (d.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) != 0;
            SafeRelease(a);
            factory->Release();
        }
        return true;
    }

    bool Open(const HANDLE handles[kSlots], HANDLE fence) override {
        WaitIdle();
        Close();
        for (int i = 0; i < kSlots; ++i)
            if (FAILED(hr = m_dev->OpenSharedHandle(handles[i], __uuidof(ID3D12Resource), reinterpret_cast<void**>(&m_ring[i]))) || !m_ring[i]) { Close(); return false; }
        if (fence && SUCCEEDED(m_dev->OpenSharedHandle(fence, __uuidof(ID3D12Fence), reinterpret_cast<void**>(&m_fence))) && m_fence) {
            m_shared = true;
        } else {
            m_shared = false;
            if (FAILED(hr = m_dev->CreateFence(0, D3D12_FENCE_FLAG_NONE, __uuidof(ID3D12Fence), reinterpret_cast<void**>(&m_fence)))) { Close(); return false; }
            m_own = 0;
        }
        for (auto& c : m_cmds) c.fence = 0;
        return true;
    }

    Copied Copy(Game& game, int slot, uint64_t& fence) override {
        IDXGISwapChain* const swapChain = static_cast<DxgiGame&>(game).chain;
        ID3D12Resource* back = nullptr;
        IDXGISwapChain3* chain3 = nullptr;
        if (FAILED(hr = swapChain->QueryInterface(__uuidof(IDXGISwapChain3), reinterpret_cast<void**>(&chain3))) || !chain3) return Copied::Failed;
        hr = flatline::sdrhdr::GetRealBuffer(chain3, chain3->GetCurrentBackBufferIndex(), __uuidof(ID3D12Resource), reinterpret_cast<void**>(&back));
        chain3->Release();
        if (FAILED(hr) || !back) return Copied::Failed;
        unfiltered = TakeUnfiltered(swapChain, back);   // Its common state is the back buffer's present state.
        Cmd& c = m_cmds[m_next % std::size(m_cmds)];
        Wait(c.fence, 1000);
        SafeRelease(c.picture);
        if (unfiltered) (c.picture = back)->AddRef();
        if (FAILED(hr = c.allocator->Reset()) || FAILED(hr = c.list->Reset(c.allocator, nullptr))) { back->Release(); return Copied::Failed; }
        // An image shared with Direct3D 11 rests in the common state.
        D3D12_RESOURCE_BARRIER before[2]{Transition(back, D3D12_RESOURCE_STATE_PRESENT, D3D12_RESOURCE_STATE_COPY_SOURCE),
                                         Transition(m_ring[slot], D3D12_RESOURCE_STATE_COMMON, D3D12_RESOURCE_STATE_COPY_DEST)};
        c.list->ResourceBarrier(2, before);
        c.list->CopyResource(m_ring[slot], back);
        D3D12_RESOURCE_BARRIER after[2]{Transition(back, D3D12_RESOURCE_STATE_COPY_SOURCE, D3D12_RESOURCE_STATE_PRESENT),
                                        Transition(m_ring[slot], D3D12_RESOURCE_STATE_COPY_DEST, D3D12_RESOURCE_STATE_COMMON)};
        c.list->ResourceBarrier(2, after);
        back->Release();
        if (FAILED(hr = c.list->Close())) return Copied::Failed;
        ID3D12CommandList* lists[]{c.list};
        m_queue->ExecuteCommandLists(1, lists);
        c.fence = m_shared ? NextFenceValue() : ++m_own;
        m_queue->Signal(m_fence, c.fence);
        ++m_next;
        if (m_shared) { fence = c.fence; return Copied::Done; }
        Wait(c.fence, 100);   // No shared fence: wait for the copy here.
        fence = 0;
        return Copied::Done;
    }

private:
    // `picture`: Phosphor's, kept until this copy is done (Phosphor only knows when its own work is).
    struct Cmd { ID3D12CommandAllocator* allocator = nullptr; ID3D12GraphicsCommandList* list = nullptr; UINT64 fence = 0; ID3D12Resource* picture = nullptr; };

    void Wait(UINT64 value, DWORD ms) {
        if (!m_fence || !value || m_fence->GetCompletedValue() >= value) return;
        m_fence->SetEventOnCompletion(value, m_event);
        WaitForSingleObject(m_event, ms);
    }
    void WaitIdle() {
        UINT64 last = 0;
        for (const auto& c : m_cmds) last = std::max(last, c.fence);
        Wait(last, 2000);
    }
    void Close() {
        for (auto*& r : m_ring) SafeRelease(r);
        SafeRelease(m_fence);
    }

    ID3D12Device* m_dev = nullptr;
    ID3D12CommandQueue* m_queue = nullptr;
    ID3D12Fence* m_fence = nullptr;
    bool m_shared = false;
    UINT64 m_own = 0;
    HANDLE m_event = nullptr;
    Cmd m_cmds[8];
    UINT m_next = 0;
    ID3D12Resource* m_ring[kSlots]{};
};

Grabber* DxgiGame::Connect(HRESULT& hr, uint32_t& api) {
    const auto connect = [&](auto* grabber) -> Grabber* {
        if (grabber->Init(chain)) return grabber;
        hr = grabber->hr;
        api = grabber->api;
        delete grabber;
        return nullptr;
    };
    if (ID3D11Device* d11 = Direct3D11Device(chain)) {
        d11->Release();
        return connect(new Grabber11());
    }
    if (!Direct3D10(chain)) return connect(new Grabber12());
    api = core::kMotionApiD3D10;   // No engine for it yet: the Motion tab names the right API (2.23).
    hr = E_NOINTERFACE;
    return nullptr;
}

// The game's threads' state. Vulkan games may take an old swap chain down on one thread while another presents the new one.
SRWLOCK g_gameLock = SRWLOCK_INIT;
class GameLock {
public:
    GameLock() { AcquireSRWLockExclusive(&g_gameLock); }
    ~GameLock() { Release(); }
    void Release() { if (std::exchange(m_held, false)) ReleaseSRWLockExclusive(&g_gameLock); }
    GameLock(const GameLock&) = delete;
    GameLock& operator=(const GameLock&) = delete;

private:
    bool m_held = true;
};
Grabber* g_grabber = nullptr;
void* g_gameKey = nullptr;
uint32_t g_openedGeneration = 0;
int g_outputChecks = 0;
uint32_t g_colorSpaceSerial = 0;
int g_fullscreenChecks = 0;
bool g_fullscreen = false;   // The game is in exclusive fullscreen now.
int g_encoding = 0;                      // How the game's swap chain encodes light, and the display's peak.
double g_peakNits = 0, g_fullFrameNits = 0;
DXGI_FORMAT g_format = DXGI_FORMAT_UNKNOWN;

void DestroyGrabber() {
    delete g_grabber;
    g_grabber = nullptr;
    g_openedGeneration = 0;
}

// False: the thread is still inside a driver call after `waitMs`. It stays asked
// to stop, and nothing new starts until it has ended (Submit looks again).
bool StopThread(DWORD waitMs = 5000) {
    if (g_thread) {
        g_stop.store(true);
        g_active.store(false);
        if (WaitForSingleObject(g_thread, waitMs) != WAIT_OBJECT_0) return false;
        CloseHandle(g_thread);
        g_thread = nullptr;
    }
    g_stop.store(false);
    g_active.store(false);
    g_phase.store(kNone);
    return true;
}

// The presenter thread ended by itself (its device was lost, say): its own error is the one to report.
bool PresenterEnded() { return g_thread && WaitForSingleObject(g_thread, 100) == WAIT_OBJECT_0 && g_threadError != 0; }

// This swap chain can't run motion clarity: says why, and isn't tried again
// until the settings change.
// `step`: the setup step that failed here, on the game's thread; None when the
// presenter's thread failed (it reported its own step).
bool GiveUp(uint32_t api, int32_t error, bool unsupported, core::MotionStep step) {
    NoteStep(step, error);
    DestroyGrabber();
    StopThread();
    g_failed = true;
    auto* b = HostInfo().block;
    g_failedSequence = b->motionSequence;
    g_checkEnded = core::MotionCheckEnded(error);
    g_checkPicks = b->motionPicks;
    if (api != core::kMotionApiNone) b->motionApi = api;
    SetState(unsupported ? core::MotionState::Unsupported : core::MotionState::Failed, error);
    return false;
}

} // namespace

bool OnThread() { return t_presenter; }

uint64_t NextFenceValue() { return g_fenceValue.fetch_add(1) + 1; }

HRESULT MakeDevice(const AdapterId& wanted, ID3D11Device** device, ID3D11DeviceContext** context) {
    HMODULE dxgi = LoadLibraryW(L"dxgi.dll");
    HMODULE d3d11 = LoadLibraryW(L"d3d11.dll");
    using CreateFactoryFn = HRESULT(WINAPI*)(REFIID, void**);
    const auto createFactory = dxgi ? reinterpret_cast<CreateFactoryFn>(reinterpret_cast<void*>(GetProcAddress(dxgi, "CreateDXGIFactory1"))) : nullptr;
    const auto createDevice = d3d11 ? reinterpret_cast<PFN_D3D11_CREATE_DEVICE>(reinterpret_cast<void*>(GetProcAddress(d3d11, "D3D11CreateDevice"))) : nullptr;
    if (!createFactory || !createDevice) return HRESULT_FROM_WIN32(ERROR_MOD_NOT_FOUND);
    IDXGIFactory1* factory = nullptr;
    HRESULT hr = createFactory(__uuidof(IDXGIFactory1), reinterpret_cast<void**>(&factory));
    if (FAILED(hr) || !factory) return hr;
    IDXGIAdapter1* adapter = nullptr;
    for (UINT i = 0; factory->EnumAdapters1(i, &adapter) != DXGI_ERROR_NOT_FOUND; ++i) {
        DXGI_ADAPTER_DESC1 d{};
        if (SUCCEEDED(adapter->GetDesc1(&d)) && d.AdapterLuid.LowPart == wanted.luid.LowPart && d.AdapterLuid.HighPart == wanted.luid.HighPart) break;
        SafeRelease(adapter);
    }
    factory->Release();
    const D3D_FEATURE_LEVEL levels[]{D3D_FEATURE_LEVEL_11_1, D3D_FEATURE_LEVEL_11_0, D3D_FEATURE_LEVEL_10_1, D3D_FEATURE_LEVEL_10_0};
    D3D_FEATURE_LEVEL level{};
    const D3D_DRIVER_TYPE type = adapter ? D3D_DRIVER_TYPE_UNKNOWN : wanted.software ? D3D_DRIVER_TYPE_WARP : D3D_DRIVER_TYPE_HARDWARE;
    hr = createDevice(adapter, type, nullptr, 0, levels, static_cast<UINT>(std::size(levels)), D3D11_SDK_VERSION, device, &level, context);
    if (hr == E_INVALIDARG) hr = createDevice(adapter, type, nullptr, 0, levels + 1, static_cast<UINT>(std::size(levels)) - 1, D3D11_SDK_VERSION, device, &level, context);
    SafeRelease(adapter);
    return hr;
}

HRESULT Ring11::Open(ID3D11Device* device, ID3D11DeviceContext* context, const HANDLE handles[kSlots], HANDLE fence) {
    Close();
    m_ctx = context;
    ID3D11Device1* dev1 = nullptr;
    HRESULT hr = device->QueryInterface(__uuidof(ID3D11Device1), reinterpret_cast<void**>(&dev1));
    for (int i = 0; SUCCEEDED(hr) && i < kSlots; ++i) hr = dev1->OpenSharedResource1(handles[i], __uuidof(ID3D11Texture2D), reinterpret_cast<void**>(&m_images[i]));
    SafeRelease(dev1);
    ID3D11Device5* dev5 = nullptr;
    if (SUCCEEDED(hr) && fence && SUCCEEDED(device->QueryInterface(__uuidof(ID3D11Device5), reinterpret_cast<void**>(&dev5))) &&
        SUCCEEDED(context->QueryInterface(__uuidof(ID3D11DeviceContext4), reinterpret_cast<void**>(&m_ctx4))))
        dev5->OpenSharedFence(fence, __uuidof(ID3D11Fence), reinterpret_cast<void**>(&m_fence));
    SafeRelease(dev5);
    const D3D11_QUERY_DESC query{D3D11_QUERY_EVENT, 0};
    if (SUCCEEDED(hr) && !m_fence) hr = device->CreateQuery(&query, &m_done);
    if (FAILED(hr)) Close();
    return hr;
}

void Ring11::Close() {
    for (auto*& image : m_images) SafeRelease(image);
    SafeRelease(m_fence);
    SafeRelease(m_done);
    SafeRelease(m_ctx4);
    m_ctx = nullptr;
}

uint64_t Ring11::Done() {
    if (m_fence) {
        const uint64_t value = NextFenceValue();
        m_ctx4->Signal(m_fence, value);
        m_ctx->Flush();
        return value;
    }
    // No fences here: wait until the GPU has the copy (it comes after all of
    // the game's own drawing for this frame). At most a tenth of a second.
    m_ctx->End(m_done);
    m_ctx->Flush();
    BOOL done = FALSE;
    const int64_t until = Qpc() + HostInfo().qpcFrequency / 10;
    while (m_ctx->GetData(m_done, &done, sizeof(done), 0) != S_OK && Qpc() < until) SwitchToThread();
    return 0;
}

Uploader::~Uploader() {
    m_ring.Close();
    SafeRelease(m_ctx);
    SafeRelease(m_dev);
}

HRESULT Uploader::Open(const AdapterId& adapter, const HANDLE handles[kSlots], HANDLE fence) {
    HRESULT hr = m_dev ? S_OK : MakeDevice(adapter, &m_dev, &m_ctx);
    return SUCCEEDED(hr) ? m_ring.Open(m_dev, m_ctx, handles, fence) : hr;
}

uint64_t Uploader::Upload(int slot, const void* pixels, UINT rowBytes) {
    m_ctx->UpdateSubresource(m_ring[slot], 0, nullptr, pixels, rowBytes, 0);
    return m_ring.Done();
}

bool Stop() {
    GameLock lock;
    if (!g_gameKey && !g_failed) {
        if (!g_thread) return false;
        if (g_stop.load()) { StopThread(0); return false; }   // Still inside a driver call: not waited for with every frame.
    }
    DestroyGrabber();
    g_gameKey = nullptr;
    g_fullscreen = false;
    StopThread();
    g_failed = g_checkEnded = false;
    return true;
}

bool Submit(Game& game) {
    const Host& host = HostInfo();
    auto* b = host.block;
    if (!b) return false;
    GameLock mine;   // Until the game's own present.
    const int64_t arrival = Qpc();
    g_lastSubmit.store(arrival, std::memory_order_relaxed);
    // A stop that didn't finish (the thread was inside a driver call): nothing new until it has.
    if (g_thread && g_stop.load() && !StopThread(0)) return false;
    if (g_failed) {
        if (g_checkEnded ? b->motionPicks == g_checkPicks : b->motionSequence == g_failedSequence && g_gameKey == game.Key()) return false;
        g_failed = g_checkEnded = false;   // The settings or the swap chain changed: try again.
    }
    if (g_grabber && !game.Fits(*g_grabber)) DestroyGrabber();
    if (g_gameKey != game.Key()) {
        DestroyGrabber();
        g_gameKey = game.Key();
        g_fullscreenChecks = 0;
        g_fullscreen = false;
    }
    const auto mode = static_cast<core::MotionMode>(b->motionMode);
    if (mode != core::MotionMode::BlackFrames && mode != core::MotionMode::CrtBeam && mode != core::MotionMode::Steady) return GiveUp(core::kMotionApiNone, core::kMotionErrorFormat, true, core::MotionStep::Mode);

    // Nothing can show over exclusive fullscreen. Looked at twice a second or
    // so, also while it lasts: a game that goes borderless gets motion clarity then.
    if (g_fullscreenChecks-- <= 0) {
        g_fullscreenChecks = 30;
        const bool fullscreen = game.Fullscreen();
        if (fullscreen && !g_fullscreen) {
            DestroyGrabber();
            StopThread();
            NoteStep(core::MotionStep::Fullscreen, core::kMotionErrorFullscreen);
            SetState(core::MotionState::Unsupported, core::kMotionErrorFullscreen);
        }
        g_fullscreen = fullscreen;
    }
    if (g_fullscreen) return false;

    // The game's frames: size and format.
    GameFrame frame;
    switch (game.Describe(frame)) {
    case Game::Look::NotNow: return false;
    case Game::Look::Unsupported: return GiveUp(core::kMotionApiNone, core::kMotionErrorFormat, true, core::MotionStep::GameFormat);
    case Game::Look::Good: break;
    }

    if (!g_grabber) {
        HRESULT hr = S_OK;
        uint32_t api = core::kMotionApiNone;
        Grabber* created = game.Connect(hr, api);
        if (!created) return GiveUp(api, hr == E_NOINTERFACE ? static_cast<int32_t>(core::kMotionErrorApi) : static_cast<int32_t>(hr), hr == E_NOINTERFACE || hr == DXGI_ERROR_UNSUPPORTED, core::MotionStep::GameDevice);
        g_grabber = created;
        g_outputChecks = 0;
    }
    b->motionApi = g_grabber->api;

    // The presenter thread.
    switch (g_phase.load()) {
    case kNone: {
        g_adapter = g_grabber->adapter;
        {
            Lock lock;
            g.gameWindow = frame.window;
        }
        g_stop.store(false);
        g_threadError = 0;
        g_phase.store(kStarting);
        g_thread = CreateThread(nullptr, 0, ThreadMain, nullptr, 0, nullptr);
        if (!g_thread) return GiveUp(g_grabber->api, static_cast<int32_t>(HRESULT_FROM_WIN32(GetLastError())), false, core::MotionStep::Thread);
        SetState(core::MotionState::Paused);
        NoteWait(core::MotionWait::Starting);
        return false;
    }
    case kStarting: return false;
    case kFailed: {
        const int32_t error = g_threadError;
        const bool unsupported = g_threadUnsupported;
        return GiveUp(g_grabber->api, error, unsupported, core::MotionStep::None);
    }
    default: break;
    }
    {
        Lock lock;
        g.gameWindow = frame.window;
    }
    if (!g_active.load(std::memory_order_relaxed)) return false;   // The game isn't in front: it presents as usual.

    // The display's HDR state for this swap chain: read again now and then, and
    // when the game changes its color space.
    const uint32_t serial = game.ColorSerial();
    if (g_outputChecks-- <= 0 || serial != g_colorSpaceSerial || frame.format != g_format) {
        g_outputChecks = 120;
        g_colorSpaceSerial = serial;
        g_format = frame.format;
        game.ReadOutput(g_encoding, g_peakNits, g_fullFrameNits);
    }

    // The ring fits the game's frames, and is open on the game's device.
    HANDLE handles[kSlots]{};
    HANDLE fenceHandle = nullptr;
    uint32_t generation = 0;
    HRESULT ringResult = S_OK;
    {
        Lock lock;
        if (g.ring.width != frame.width || g.ring.height != frame.height || g.ring.format != frame.format || g.ring.encoding != g_encoding)
            ringResult = MakeRing(frame.width, frame.height, frame.format, g_encoding, g_peakNits, g_fullFrameNits);
        if (SUCCEEDED(ringResult)) {
            g.ring.peakNits = g_peakNits;
            g.ring.fullFrameNits = g_fullFrameNits;
            generation = g.ring.generation;
            if (generation != g_openedGeneration) {
                // Copies of its own: the presenter may close the originals when it ends.
                auto copy = [](HANDLE h) {
                    HANDLE out = nullptr;
                    if (h && !DuplicateHandle(GetCurrentProcess(), h, GetCurrentProcess(), &out, 0, FALSE, DUPLICATE_SAME_ACCESS)) out = nullptr;
                    return out;
                };
                for (int i = 0; i < kSlots; ++i) handles[i] = copy(g.ring.handle[i]);
                fenceHandle = copy(g.fenceHandle);
            }
        }
    }
    if (FAILED(ringResult)) {
        if (PresenterEnded()) return GiveUp(g_grabber->api, g_threadError, g_threadUnsupported, core::MotionStep::None);
        return GiveUp(g_grabber->api, static_cast<int32_t>(ringResult), false, core::MotionStep::SharedImages);
    }
    if (generation != g_openedGeneration) {
        const bool opened = g_grabber->Open(handles, fenceHandle);
        for (HANDLE h : handles) if (h) CloseHandle(h);
        if (fenceHandle) CloseHandle(fenceHandle);
        if (!opened) {
            if (PresenterEnded()) return GiveUp(g_grabber->api, g_threadError, g_threadUnsupported, core::MotionStep::None);
            // The driver's own code is kept for the report; the Motion tab shows kMotionErrorSharing's text.
            NoteStep(core::MotionStep::OpenImages, FAILED(g_grabber->hr) ? static_cast<int32_t>(g_grabber->hr) : static_cast<int32_t>(core::kMotionErrorSharing));
            return GiveUp(g_grabber->api, static_cast<int32_t>(core::kMotionErrorSharing), true, core::MotionStep::None);
        }
        g_openedGeneration = generation;
    }

    // An image for this frame: never one the presenter still draws from.
    int slot = -1;
    uint64_t lastRead = 0;
    ID3D11Fence* reads = nullptr;
    {
        Lock lock;
        slot = g.logic.AcquireWriteSlot(g.copiesDone);
        if (slot >= 0) lastRead = g.ring.lastRead[slot];
        if ((reads = g.readFence)) reads->AddRef();
    }
    if (slot < 0) { SafeRelease(reads); return false; }
    // The fence itself: with steady motion the presenter may be asleep until this frame comes.
    const auto stillRead = [&] { return (reads ? reads->GetCompletedValue() : g_readsDone.load(std::memory_order_relaxed)) < lastRead; };
    for (int spins = 0; stillRead() && spins < 2000 && g_active.load(std::memory_order_relaxed); ++spins) SwitchToThread();
    SafeRelease(reads);

    uint64_t fence = 0;
    switch (g_grabber->Copy(game, slot, fence)) {
    case Copied::Failed: return GiveUp(g_grabber->api, static_cast<int32_t>(g_grabber->hr), false, core::MotionStep::CopyFrame);
    case Copied::Later: mine.Release(); game.Present(false); return true;
    case Copied::Done: break;
    }
    b->motionSubmits = b->motionSubmits + 1;
    double release = 0;
    const int64_t published = Qpc();
    {
        Lock lock;
        release = g.logic.Publish(slot, fence, static_cast<double>(published));
        g.own[slot] = g.clock.Stamp(static_cast<double>(published));
        g.unfiltered[slot] = g_grabber->unfiltered;
        if (Advancing() && g.frameEvent && (!fence || !g.copyFence || FAILED(g.copyFence->SetEventOnCompletion(fence, g.frameEvent)))) SetEvent(g.frameEvent);
        b->motionGateMicros = static_cast<int32_t>(g.logic.lastWait * 1e6 / static_cast<double>(host.qpcFrequency));
    }

    mine.Release();
    // The game's own present: Flatline's window shows the frame, so this one
    // doesn't wait for V-SYNC (it would hold the game for a refresh for nothing).
    if (CheckOnly() || Advancing()) {
        // 1.64 check only: the game presents exactly as it would without Flatline. So with steady
        // motion and any-rate strobing (1.97): the game's own rate, limiter and V-SYNC go on as they are.
        game.Present(false);
        return true;
    }
    game.Present(true);

    // Then the game waits until its next frame is due (core::DisplayPacedMotion).
    const auto until = static_cast<int64_t>(release);
    if (host.waitUntil && until > Qpc() && until < published + host.qpcFrequency / 4) host.waitUntil(until);
    return true;
}

bool Submit(IDXGISwapChain* swapChain, UINT syncInterval, UINT flags, const DXGI_PRESENT_PARAMETERS* parameters,
            PresentFn present, Present1Fn present1, HRESULT& result) {
    DxgiGame game(swapChain, syncInterval, flags, parameters, present, present1);
    if (!Submit(game)) return false;
    result = game.result;
    return true;
}

void Forget(void* key) {
    GameLock lock;
    if (g_gameKey != key) return;
    DestroyGrabber();
    g_gameKey = nullptr;
}

} // namespace flatline::motion::presenter
