// FlatlinePacer.dll: what motion clarity and the fixes for HDR games share
// (see motion_loop.h): the shared block's state, the HDR fixes' shader
// parameters and their frame pass, the display's refresh rate and peak, and the
// self-test's captures.
//
// Up to 1.55 this file also presented the added refreshes from the game's own
// thread (RunFrame). That is gone: a late game frame then left a dark or partly
// scanned refresh on screen. Since 1.60 a thread of Flatline's own presents
// every refresh (motion_presenter.cpp).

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

// A swap chain motion clarity or the fixes couldn't start on: not tried again
// every frame, until the settings change.
struct Run {
    void* key = nullptr;
    bool failed = false;
    uint32_t failedSequence = 0;
};

Run g_run;

} // namespace

void SetState(core::MotionState state, int32_t error) {
    auto* b = g_host.block;
    if (!b) return;
    // Before the state: Flatline.exe says why as soon as it sees that one change.
    if (state == core::MotionState::Failed || (state == core::MotionState::Unsupported && error)) b->motionError = error;
    MemoryBarrier();
    b->motionState = static_cast<int32_t>(state);
    if (state != core::MotionState::Running) b->motionStrobing = 0;
}

// 1.42 fixes for HDR games: their part of the shader's parameters (the app's
// values from the block; light as a fraction of the display's peak).
void FillHdrFix(Params& params, int encoding, double peakNits) {
    auto* b = g_host.block;
    if (!b || !b->hdrFixOn || encoding == 0) return;
    const double peak = peakNits > 0 ? peakNits : 800.0;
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

// Self-test captures (Flatline.exe --motion-selftest only): the environment
// variable FLATLINE_MOTION_CAPTURE=<folder>|<count> makes the presenter write
// one line per picture it presents (refreshes.txt) and save that many of them
// in a row as small BMPs. It also shows without the game's window being in
// front. "|nohold" after the count: repeated refreshes don't stop the strobing
// (the pixel checks need strobed pictures whatever the test machine's timing).
// Never set in games.
// The build's own test game: Flatline.exe started as a self-test run
// (app/motion_test.cpp). An environment variable alone unlocks nothing: a real
// game that happens to inherit it is still a real game.
bool SelfTestProcess() {
    wchar_t path[MAX_PATH]{};
    const DWORD length = GetModuleFileNameW(nullptr, path, static_cast<DWORD>(std::size(path)));
    if (!length || length >= std::size(path)) return false;
    const wchar_t* name = wcsrchr(path, L'\\');
    name = name ? name + 1 : path;
    const wchar_t* line = GetCommandLineW();
    return lstrcmpiW(name, L"Flatline.exe") == 0 && line && wcsstr(line, L"--motion-selftest-run") != nullptr;
}

bool CaptureConfig(wchar_t* folder, size_t size, int& count, uint32_t* flags) {
    if (!SelfTestProcess()) return false;
    wchar_t value[MAX_PATH + 48]{};
    if (!GetEnvironmentVariableW(L"FLATLINE_MOTION_CAPTURE", value, static_cast<DWORD>(std::size(value)))) return false;
    wchar_t* bar = wcschr(value, L'|');
    if (!bar) return false;
    *bar = 0;
    count = _wtoi(bar + 1);
    if (flags) {
        *flags = (wcsstr(bar + 1, L"|nohold") ? kCaptureNoHold : 0u) | (wcsstr(bar + 1, L"|check") ? kCaptureCheck : 0u) |
                 (wcsstr(bar + 1, L"|nosync") ? kCaptureNoSync : 0u) | (wcsstr(bar + 1, L"|lock") ? kCaptureLock : 0u) |
                 (wcsstr(bar + 1, L"|standby") ? kCaptureStandby : 0u) | (wcsstr(bar + 1, L"|freeze") ? kCaptureFreeze : 0u) |
                 (wcsstr(bar + 1, L"|bare") ? kCaptureBare : 0u) | (wcsstr(bar + 1, L"|ease") ? kCaptureEase : 0u) |
                 (wcsstr(bar + 1, L"|waits") ? kCaptureWaits : 0u);
    }
    wcsncpy_s(folder, size, value, _TRUNCATE);
    return count > 0;
}

bool CheckOnly() {
    // The self-test decides for itself. In a game it is the app's word (core::MotionStrobeAllowed), which can change while it runs.
    static const int test = [] {
        wchar_t folder[MAX_PATH]{};
        int count = 0;
        uint32_t flags = 0;
        return !CaptureConfig(folder, std::size(folder), count, &flags) ? 0 : (flags & kCaptureCheck) ? 1 : 2;
    }();
    return test ? test == 1 : !g_host.block || g_host.block->motionMayStrobe == 0;
}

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
    FillHdrFix(params, t.encoding, t.peakNits);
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
    // Steady motion, and strobing at any frame rate (1.97), show whatever the game draws: its limiter goes on pacing it.
    if (!b || b->motionMode == static_cast<int32_t>(core::MotionMode::Off) || b->motionMode == static_cast<int32_t>(core::MotionMode::Steady) || b->motionAnyRate) return true;
    return b->motionState != static_cast<int32_t>(core::MotionState::Running);
}

void NoteUnsupported(uint32_t api, int32_t error) {
    if (!Enabled() || !GamePacing()) return;   // Not while the presenter runs on another swap chain.
    SetState(core::MotionState::Unsupported, error);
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
    SetState(unsupported ? core::MotionState::Unsupported : core::MotionState::Failed, error);
}

void Reset() {
    const bool had = g_run.key != nullptr;
    g_run = Run{};
    if (had) SetState(core::MotionState::Off);
}

void* ActiveKey() { return g_run.failed ? nullptr : g_run.key; }

// 1.60: Vulkan, Direct3D 9 and OpenGL have no display-paced presenter yet, and
// the old way (the game's thread presents the added refreshes) is not coming
// back. Says so in the block; the game presents its frame as usual.
bool RunFrame(void* key, Target& t) {
    (void)key;
    if (!Enabled()) return false;
    if (g_host.block) g_host.block->motionApi = t.api;
    SetState(core::MotionState::Unsupported, core::kMotionErrorApi);
    return false;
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
