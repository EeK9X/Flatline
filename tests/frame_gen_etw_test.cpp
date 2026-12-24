// Real and generated FPS on Windows (2.02): the way from Windows' event tracing to the numbers in the overlay.
//
// This program plays the game. It presents to a small window, sends the same events a game with
// frame generation sends (NVIDIA's PC latency markers, Intel PresentMon's frame types), and reads
// its own frame rate back through Flatline's trace session. A copy of it plays Lossless Scaling.
// Needs administrator rights, as Flatline does. Exit code: the number of failed checks.
#include "../src/app/presentation_etw.h"
#include "../src/core/frame_gen.h"

#include <d3d11.h>
#include <dxgi1_3.h>
#include <evntprov.h>
#include <timeapi.h>
#include <TraceLoggingProvider.h>

#include <cmath>
#include <cstdio>
#include <string>

using namespace spikebuster;

// As NVIDIA's pclstats.h declares it (MIT, Streamline).
TRACELOGGING_DEFINE_PROVIDER(g_pcl, "PCLStatsTraceLoggingProvider", (0x0d216f06, 0x82a6, 0x4d49, 0xbc, 0x4f, 0x8f, 0x38, 0xae, 0x56, 0xef, 0xab));

namespace {

// Intel PresentMon's provider, as the FSR and XeSS libraries use it.
constexpr GUID kPresentMonProvider{0xecaa4712, 0x4644, 0x442f, {0xb9, 0x4c, 0xa3, 0x2f, 0x6c, 0xf8, 0xa4, 0x99}};
REGHANDLE g_types = 0;

void SendPresentType(uint32_t frameId, uint8_t type, uint32_t appFrame) {
    const EVENT_DESCRIPTOR event{1, 1, 0, 4, 0, 1, 0x1};   // PresentFrameType, version 1.
    EVENT_DATA_DESCRIPTOR data[3];
    EventDataDescCreate(&data[0], &frameId, sizeof(frameId));
    EventDataDescCreate(&data[1], &type, sizeof(type));
    EventDataDescCreate(&data[2], &appFrame, sizeof(appFrame));
    EventWrite(g_types, &event, 3, data);
}

void SendDriverFrame(uint64_t presentId, uint8_t type) {
    const EVENT_DESCRIPTOR event{2, 1, 0, 4, 0, 2, 0x1};   // FlipFrameType, version 1.
    const uint32_t source = 0, layer = 0;
    LARGE_INTEGER now{};
    QueryPerformanceCounter(&now);
    EVENT_DATA_DESCRIPTOR data[5];
    EventDataDescCreate(&data[0], &source, sizeof(source));
    EventDataDescCreate(&data[1], &layer, sizeof(layer));
    EventDataDescCreate(&data[2], &presentId, sizeof(presentId));
    EventDataDescCreate(&data[3], &type, sizeof(type));
    EventDataDescCreate(&data[4], &now, sizeof(now));
    EventWrite(g_types, &event, 5, data);
}

// A minimized window: CI's Windows has no display that reports when a frame reached the screen, and would leave its
// presents open for good. The ones of a minimized window end at once, everywhere.
struct Window {
    HRESULT last = S_OK;
    HWND hwnd = nullptr;
    IDXGISwapChain* chain = nullptr;
    ID3D11Device* device = nullptr;

    bool Open() {
        hwnd = CreateWindowExW(0, L"STATIC", L"Flatline frame generation test", WS_OVERLAPPEDWINDOW, 40, 40, 320, 180, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
        ShowWindow(hwnd, SW_SHOWMINNOACTIVE);
        DXGI_SWAP_CHAIN_DESC desc{};
        desc.BufferCount = 1;
        desc.BufferDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
        desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
        desc.OutputWindow = hwnd;
        desc.SampleDesc.Count = 1;
        desc.Windowed = TRUE;
        desc.SwapEffect = DXGI_SWAP_EFFECT_DISCARD;
        for (const auto driver : {D3D_DRIVER_TYPE_HARDWARE, D3D_DRIVER_TYPE_WARP})
            if (SUCCEEDED(D3D11CreateDeviceAndSwapChain(nullptr, driver, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION, &desc, &chain, &device, nullptr, nullptr))) return true;
        return false;
    }
    void Present() {
        MSG msg;
        while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) DispatchMessageW(&msg);
        last = chain->Present(0, 0);
    }
};

double Now() {
    static const double frequency = [] { LARGE_INTEGER f{}; QueryPerformanceFrequency(&f); return static_cast<double>(f.QuadPart); }();
    LARGE_INTEGER now{};
    QueryPerformanceCounter(&now);
    return static_cast<double>(now.QuadPart) / frequency;
}

// Calls frame(i) `fps` times a second for `seconds`; every() ten times a second.
template <class Frame, class Every>
void Play(double fps, double seconds, Frame frame, Every every) {
    const double start = Now();
    double nextRead = start + 0.1;
    for (int i = 0; i < static_cast<int>(fps * seconds); ++i) {
        while (Now() < start + i / fps) Sleep(1);
        frame(i);
        if (Now() >= nextRead) { every(); nextRead += 0.1; }
    }
}

int g_failed = 0;
void Check(bool ok, const std::string& text) {
    std::printf("[ %s ] %s\n", ok ? "PASS" : "FAIL", text.c_str());
    std::fflush(stdout);
    if (!ok) ++g_failed;
}

} // namespace

int wmain(int argc, wchar_t** argv) {
    timeBeginPeriod(1);
    Window window;
    if (!window.Open()) { std::printf("No swap chain\n"); return 1; }
    if (argc > 1) {   // The stand-in for Lossless Scaling.
        Play(120, 60, [&](int) { window.Present(); }, [] {});
        return 0;
    }

    TraceLoggingRegister(g_pcl);
    EventRegister(&kPresentMonProvider, nullptr, nullptr, &g_types);
    SetPresentationEtwTarget(GetCurrentProcessId());
    if (!StartPresentationEtw()) { std::printf("No trace session: run as administrator\n"); return 1; }

    core::FrameGenMeter meter;
    size_t presents = 0, events = 0, others = 0;
    auto read = [&] {
        const auto batch = TakePresentationFrames();
        meter.SetQpcFrequency(batch.qpcFrequency);
        for (const auto& frame : batch.frames) meter.AddPresent(frame.presentQpc, frame.swapChain);
        for (const auto& event : batch.frameGen) { meter.AddEvent(event); ++(event.kind == core::FrameGenEventKind::OtherPresent ? others : events); }
        presents += batch.frames.size();
    };
    // One scene: starts clean, plays, then waits for the last frames to reach the screen.
    auto scene = [&](const char* name, uint32_t tools, double real, double shown, auto frame) {
        read();
        meter.Reset();
        presents = events = others = 0;
        Play(60, 3, frame, read);
        for (int i = 0; i < 3; ++i) { Sleep(100); read(); }
        const auto rates = meter.Rates(tools);
        char text[320];
        std::snprintf(text, sizeof(text), "%s: real %.1f, shown %.1f, known %d (%zu presents, %zu events, %zu of the other program, last present 0x%08lX)", name,
                      rates.realFps, rates.shownFps, rates.known ? 1 : 0, presents, events, others, static_cast<unsigned long>(window.last));
        Check(rates.known && std::abs(rates.realFps - real) < real * 0.08 && std::abs(rates.shownFps - shown) < shown * 0.08, text);
    };

    scene("no frame generation", core::kFrameGenDlss, 60, 60, [&](int i) {
        TraceLoggingWrite(g_pcl, "PCLStatsEvent", TraceLoggingUInt32(4, "Marker"), TraceLoggingUInt64(static_cast<uint64_t>(i), "FrameID"));
        window.Present();
    });
    scene("DLSS, 4 frames for each real one", core::kFrameGenDlss, 15, 60, [&](int i) {
        if (i % 4 == 0)
            for (const uint32_t marker : {0u, 1u, 2u, 3u, 4u, 5u})
                TraceLoggingWrite(g_pcl, "PCLStatsEvent", TraceLoggingUInt32(marker, "Marker"), TraceLoggingUInt64(static_cast<uint64_t>(1000 + i / 4), "FrameID"));
        window.Present();
    });
    scene("FSR, 2 frames for each real one", core::kFrameGenFsr, 30, 60, [&](int i) {
        SendPresentType(static_cast<uint32_t>(i / 2), i % 2 ? 1 : 101, static_cast<uint32_t>(i / 2));
        window.Present();
    });
    scene("Fluid Motion Frames", core::kFrameGenAmdDriver, 60, 120, [&](int i) {
        window.Present();
        SendDriverFrame(static_cast<uint64_t>(i), 100);
    });

    wchar_t self[MAX_PATH]{};
    GetModuleFileNameW(nullptr, self, MAX_PATH);
    std::wstring command = L"\"" + std::wstring(self) + L"\" --other";
    STARTUPINFOW startup{sizeof(startup)};
    PROCESS_INFORMATION other{};
    if (CreateProcessW(nullptr, command.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr, &startup, &other)) {
        SetPresentationEtwCompanion(other.dwProcessId);
        Sleep(1000);
        scene("Lossless Scaling, 2 frames for each real one", core::kFrameGenLossless, 60, 120, [&](int) { window.Present(); });
        TerminateProcess(other.hProcess, 0);
        CloseHandle(other.hThread);
        CloseHandle(other.hProcess);
    } else {
        Check(false, "the other program didn't start");
    }

    StopPresentationEtw();
    std::printf("%d check(s) failed\n", g_failed);
    return g_failed;
}
