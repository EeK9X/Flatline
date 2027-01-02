#include "pacer/display_clock.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <iterator>

namespace flatline::display {

namespace core = spikebuster::core;

namespace {

// From d3dkmthk.h, which not every build environment has. gdi32.dll exports the calls.
struct OpenAdapter { WCHAR device[32]; UINT adapter; LUID luid; UINT source; };
struct GetScanLine { UINT adapter; UINT source; BOOLEAN inBlank; UINT line; };
struct CloseAdapter { UINT adapter; };
using OpenAdapterFn = LONG(APIENTRY*)(OpenAdapter*);
using GetScanLineFn = LONG(APIENTRY*)(GetScanLine*);
using CloseAdapterFn = LONG(APIENTRY*)(const CloseAdapter*);

int64_t Qpc() { LARGE_INTEGER v{}; QueryPerformanceCounter(&v); return v.QuadPart; }
int64_t Frequency() { LARGE_INTEGER v{}; QueryPerformanceFrequency(&v); return v.QuadPart > 0 ? v.QuadPart : 10'000'000; }

SRWLOCK g_lock = SRWLOCK_INIT;
Reading g_reading;
std::atomic<bool> g_on{false}, g_settled{false};
std::atomic<ULONGLONG> g_askedMs{0};
std::atomic<int32_t> g_testMilliHz{0};
std::atomic<int64_t> g_testFrame{0};
std::atomic<uint32_t> g_round{0};    // Counts up each time it starts: what was known before doesn't count.
HANDLE g_wake{};

struct Mode {
    WCHAR device[32]{};
    double hz = 0;
    int shown = 0, all = 0;
    bool operator==(const Mode& o) const { return !wcscmp(device, o.device) && hz == o.hz && shown == o.shown && all == o.all; }
};

HWND GameWindow() {
    static HWND last = nullptr;
    DWORD pid = 0;
    if (const HWND front = GetForegroundWindow(); front && GetWindowThreadProcessId(front, &pid) && pid == GetCurrentProcessId()) return last = front;
    if (last && IsWindow(last)) return last;
    // In the background from the start: its biggest window.
    struct Best { HWND window = nullptr; LONG area = 0; } best;
    EnumWindows([](HWND window, LPARAM context) -> BOOL {
        DWORD owner = 0;
        RECT r{};
        auto& best = *reinterpret_cast<Best*>(context);
        if (GetWindowThreadProcessId(window, &owner) && owner == GetCurrentProcessId() && IsWindowVisible(window) && GetWindowRect(window, &r))
            if (const LONG area = (r.right - r.left) * (r.bottom - r.top); area > best.area) best = {window, area};
        return TRUE;
    }, reinterpret_cast<LPARAM>(&best));
    return last = best.window;
}

bool ReadMode(Mode& mode) {
    if (const int32_t test = g_testMilliHz; test) {
        mode.hz = std::abs(test) / 1000.0;
        mode.shown = 1080;
        mode.all = 1125;
        return true;
    }
    const HWND window = GameWindow();
    MONITORINFOEXW info{};
    info.cbSize = sizeof(info);
    if (!window || !GetMonitorInfoW(MonitorFromWindow(window, MONITOR_DEFAULTTONEAREST), &info)) return false;
    wcsncpy_s(mode.device, info.szDevice, _TRUNCATE);
    UINT32 pathCount = 0, modeCount = 0;
    if (GetDisplayConfigBufferSizes(QDC_ONLY_ACTIVE_PATHS, &pathCount, &modeCount) != ERROR_SUCCESS) return false;
    DISPLAYCONFIG_PATH_INFO paths[16]{};
    DISPLAYCONFIG_MODE_INFO modes[32]{};
    pathCount = std::min<UINT32>(pathCount, static_cast<UINT32>(std::size(paths)));
    modeCount = std::min<UINT32>(modeCount, static_cast<UINT32>(std::size(modes)));
    if (QueryDisplayConfig(QDC_ONLY_ACTIVE_PATHS, &pathCount, paths, &modeCount, modes, nullptr) != ERROR_SUCCESS) return false;
    int matches = 0;
    for (UINT32 i = 0; i < pathCount; ++i) {
        DISPLAYCONFIG_SOURCE_DEVICE_NAME source{};
        source.header.type = DISPLAYCONFIG_DEVICE_INFO_GET_SOURCE_NAME;
        source.header.size = sizeof(source);
        source.header.adapterId = paths[i].sourceInfo.adapterId;
        source.header.id = paths[i].sourceInfo.id;
        if (DisplayConfigGetDeviceInfo(&source.header) != ERROR_SUCCESS || _wcsicmp(source.viewGdiDeviceName, info.szDevice) != 0) continue;
        const UINT32 index = paths[i].targetInfo.modeInfoIdx;
        if (index >= modeCount || modes[index].infoType != DISPLAYCONFIG_MODE_INFO_TYPE_TARGET) continue;
        const auto& signal = modes[index].targetMode.targetVideoSignalInfo;
        if (!signal.vSyncFreq.Denominator || !signal.vSyncFreq.Numerator || signal.scanLineOrdering == DISPLAYCONFIG_SCANLINE_ORDERING_INTERLACED) continue;
        ++matches;
        mode.hz = static_cast<double>(signal.vSyncFreq.Numerator) / signal.vSyncFreq.Denominator;
        mode.shown = static_cast<int>(signal.activeSize.cy);
        mode.all = static_cast<int>(signal.totalSize.cy);
    }
    return matches == 1 && mode.hz > 20 && mode.shown > 0 && mode.all >= mode.shown;   // Two: the same picture on two displays, with a clock each.
}

class Sampler {
public:
    bool Open(const Mode& mode) {
        Close();
        if (g_testMilliHz) return true;
        if (!m_scan) {
            const HMODULE gdi = GetModuleHandleW(L"gdi32.dll");
            const auto load = [&](auto& fn, const char* name) { fn = gdi ? reinterpret_cast<std::remove_reference_t<decltype(fn)>>(reinterpret_cast<void*>(GetProcAddress(gdi, name))) : nullptr; };
            load(m_open, "D3DKMTOpenAdapterFromGdiDisplayName");
            load(m_scan, "D3DKMTGetScanLine");
            load(m_close, "D3DKMTCloseAdapter");
        }
        if (!m_open || !m_scan || !m_close) return false;
        OpenAdapter open{};
        wcsncpy_s(open.device, mode.device, _TRUNCATE);
        if (m_open(&open) < 0) return false;
        m_adapter = open.adapter;
        m_source = open.source;
        return true;
    }
    // Open() worked, and there really are lines to read: some drivers (virtual and remote displays) always say "in the blank".
    bool Ready(const Mode& mode, int64_t frequency) {
        if (!Open(mode)) return false;
        double when = 0;
        for (int i = 0, line = -1; i < 40; ++i, Sleep(2)) {
            if (!Read(mode, frequency, when, line)) return false;
            if (line >= 0 && line < mode.shown) return true;
        }
        return false;
    }
    void Close() {
        if (m_adapter && m_close) { const CloseAdapter close{m_adapter}; m_close(&close); }
        m_adapter = 0;
    }
    // False: Windows doesn't say. `line` -1: in the blank, or held up while it asked.
    bool Read(const Mode& mode, int64_t frequency, double& when, int& line) const {
        line = -1;
        if (const int32_t test = g_testMilliHz; test) {
            when = static_cast<double>(Qpc());
            const double period = frequency / mode.hz;
            const double into = test > 0 ? std::fmod(when, period) : when - static_cast<double>(g_testFrame.load());   // One that follows the game draws each frame as it comes.
            const int at = static_cast<int>(into / period * mode.all);
            if (at < mode.shown) line = at;
            return true;
        }
        GetScanLine scan{m_adapter, m_source, FALSE, 0};
        const int64_t before = Qpc();
        if (m_scan(&scan) < 0) return false;
        const int64_t after = Qpc();
        when = (static_cast<double>(before) + static_cast<double>(after)) / 2;
        if (!scan.inBlank && after - before < frequency / 5000) line = static_cast<int>(scan.line);
        return true;
    }

private:
    OpenAdapterFn m_open{};
    GetScanLineFn m_scan{};
    CloseAdapterFn m_close{};
    UINT m_adapter = 0, m_source = 0;
};

void Publish(const Reading& reading, uint32_t round) {
    AcquireSRWLockExclusive(&g_lock);
    if (round == g_round) g_reading = reading;   // Otherwise Ask() started over meanwhile.
    ReleaseSRWLockExclusive(&g_lock);
}

DWORD WINAPI Worker(void*) {
    using Verdict = core::RefreshPhase::Verdict;
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_ABOVE_NORMAL);   // A reading is a few microseconds; held up in the middle it is lost.
    const int64_t frequency = Frequency();
    Sampler sampler;
    core::RefreshPhase phase;
    Mode mode;
    Reading reading;
    uint32_t round = 0;
    ULONGLONG modeAt = 0, variesAt = 0, lookAgain = 0;
    int failures = 0, turn = 0;
    const auto start = [&] { phase.Reset(frequency / mode.hz, mode.shown, mode.all); variesAt = 0; };
    for (;;) {
        if (!g_on) {
            sampler.Close();
            mode = Mode{};
            modeAt = 0;
            WaitForSingleObject(g_wake, INFINITE);
            continue;
        }
        const ULONGLONG now = GetTickCount64();
        if (const ULONGLONG asked = g_askedMs; now > asked + 2000) { Sleep(250); continue; }   // The game shows nothing.
        if (round != g_round || now - modeAt >= 1000) {
            const bool fresh = round != g_round;
            round = g_round;
            modeAt = now;
            Mode seen;
            if (!ReadMode(seen)) { reading = Reading{}; mode = Mode{}; }
            else if (fresh || !(seen == mode)) {
                mode = seen;
                failures = 0;
                lookAgain = 10'000;
                reading = Reading{};
                reading.known = sampler.Ready(mode, frequency);
                reading.hz = mode.hz;
                start();
            } else if (!reading.known && sampler.Ready(mode, frequency)) {
                // It can be read again, after the display slept or its driver started over.
                failures = 0;
                reading = Reading{};
                reading.known = true;
                reading.hz = mode.hz;
                start();
            }
            Publish(reading, round);
        }
        if (!reading.known) { WaitForSingleObject(g_wake, 500); continue; }
        // Nothing says whether the display follows the game while the game stands still or isn't at its rate yet.
        const bool counts = phase.Now() == Verdict::Steady || (g_settled && now - g_askedMs < 200);
        double when = 0;
        int line = -1;
        const bool read = sampler.Read(mode, frequency, when, line) && line >= 0 && line < mode.shown;
        if (!read) {
            // A few in a row are in the blank. This many: there is nothing to go by any more, so the normal cap comes back.
            if (++failures >= 60) { reading.known = false; Publish(reading, round); }
        } else if (failures = 0; counts) {
            const Verdict before = reading.verdict;
            if (before == Verdict::Varies && phase.Now() == Verdict::Steady) {
                // It keeps its own time now (G-SYNC was turned off). Make sure, with the game at the rate the look needs.
                if (!variesAt) variesAt = now;
                if (now - variesAt >= lookAgain) { lookAgain = std::min<ULONGLONG>(lookAgain * 2, 600'000); start(); reading.verdict = Verdict::Looking; }
            } else if (before != Verdict::Varies) reading.verdict = phase.Now();
            else variesAt = 0;
            phase.Add(when, line);
            reading.grid = phase.Grid();
            reading.blank = phase.BlankShare();
            Publish(reading, round);
        }
        // Never the same time twice: readings in step with the game's frames would miss what its rate does.
        static constexpr DWORD kUneven[]{27, 34, 23, 38, 31, 25, 36, 29};
        Sleep(reading.verdict == Verdict::Looking ? kUneven[turn++ & 7] : 3 * kUneven[turn++ & 7]);
    }
}

} // namespace

Reading Ask(bool settled, int32_t testMilliHz) {
    g_settled = settled;
    g_askedMs = GetTickCount64();
    if (!g_on.load(std::memory_order_relaxed) || g_testMilliHz != testMilliHz) {
        g_testMilliHz = testMilliHz;
        AcquireSRWLockExclusive(&g_lock);
        g_reading = Reading{};
        g_reading.known = true;   // Until the thread has looked.
        ++g_round;
        ReleaseSRWLockExclusive(&g_lock);
        g_on = true;
        if (!g_wake) {
            g_wake = CreateEventW(nullptr, FALSE, FALSE, nullptr);
            if (const HANDLE thread = g_wake ? CreateThread(nullptr, 0, Worker, nullptr, 0, nullptr) : nullptr) CloseHandle(thread);
            else g_reading.known = false;
        }
        SetEvent(g_wake);
    }
    AcquireSRWLockShared(&g_lock);
    const Reading reading = g_reading;
    ReleaseSRWLockShared(&g_lock);
    return reading;
}

void Stop() { g_on = false; }
void NoteFrame(int64_t qpc) { g_testFrame = qpc; }

} // namespace flatline::display
