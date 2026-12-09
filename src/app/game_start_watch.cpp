// Program starts, from Windows' process events (see game_start_watch.h).

#include "game_start_watch.h"

#include <evntcons.h>
#include <evntrace.h>

#include <cstddef>
#include <cstring>
#include <iterator>

namespace flatline::gamestart {
namespace {

constexpr wchar_t kSessionName[] = L"Flatline Game Start Watch";
// Microsoft-Windows-Kernel-Process.
constexpr GUID kKernelProcess{0x22fb2cd6, 0x0e7b, 0x422b, {0xa0, 0xc7, 0x2f, 0xad, 0x1f, 0xd0, 0xe7, 0x16}};
constexpr ULONGLONG kProcessKeyword = 0x10;   // WINEVENT_KEYWORD_PROCESS.
constexpr USHORT kProcessStart = 1;
constexpr ULONG kMillisecondFlushTimer = 0x10;   // EVENT_TRACE_USE_MS_FLUSH_TIMER (Windows 8 and later).

struct Properties {
    EVENT_TRACE_PROPERTIES p;
    wchar_t name[std::size(kSessionName) + 8];
};

// EVENT_FILTER_EVENT_ID with room for one id (evntprov.h, Windows 8.1 SDK).
struct EventIdFilter {
    BOOLEAN filterIn;
    UCHAR reserved;
    USHORT count;
    USHORT events[1];
};
constexpr ULONG kFilterTypeEventId = 0x80000200;   // EVENT_FILTER_TYPE_EVENT_ID.

TRACEHANDLE g_session = 0;
TRACEHANDLE g_trace = INVALID_PROCESSTRACE_HANDLE;
HANDLE g_thread = nullptr;
HWND g_window = nullptr;
UINT g_message = 0;

void WINAPI OnEvent(PEVENT_RECORD event) {
    if (event->EventHeader.EventDescriptor.Id != kProcessStart || event->UserDataLength < sizeof(DWORD) || !event->UserData) return;
    DWORD processId = 0;   // ProcessStart's first field, in every version of the event.
    std::memcpy(&processId, event->UserData, sizeof(processId));
    if (processId && g_window) PostMessageW(g_window, g_message, processId, 0);
}

DWORD WINAPI Pump(void*) {
    TRACEHANDLE trace = g_trace;
    ProcessTrace(&trace, 1, nullptr, nullptr);   // Returns when the session stops.
    return 0;
}

Properties MakeProperties() {
    Properties props{};
    props.p.Wnode.BufferSize = sizeof(props);
    props.p.LoggerNameOffset = offsetof(Properties, name);
    return props;
}

} // namespace

void StopLeftover() {
    Properties props = MakeProperties();
    ControlTraceW(0, kSessionName, &props.p, EVENT_TRACE_CONTROL_STOP);
}

bool Running() { return g_thread != nullptr; }

bool Start(HWND window, UINT message) {
    if (g_thread) return true;
    g_window = window;
    g_message = message;
    StopLeftover();
    // Process starts are rare: small buffers, handed over within 100 ms
    // (Windows 7 has no millisecond flush timer: one second there).
    for (const bool milliseconds : {true, false}) {
        Properties props = MakeProperties();
        props.p.Wnode.Flags = WNODE_FLAG_TRACED_GUID;
        props.p.Wnode.ClientContext = 1;   // QueryPerformanceCounter time stamps.
        props.p.LogFileMode = EVENT_TRACE_REAL_TIME_MODE | (milliseconds ? kMillisecondFlushTimer : 0);
        props.p.FlushTimer = milliseconds ? 100 : 1;
        props.p.BufferSize = 4;
        props.p.MinimumBuffers = 2;
        props.p.MaximumBuffers = 4;
        if (StartTraceW(&g_session, kSessionName, &props.p) == ERROR_SUCCESS) break;
        g_session = 0;
    }
    if (!g_session) return false;
    // Only process starts (not stops, threads or images).
    EventIdFilter ids{TRUE, 0, 1, {kProcessStart}};
    EVENT_FILTER_DESCRIPTOR descriptor{};
    descriptor.Ptr = reinterpret_cast<ULONGLONG>(&ids);
    descriptor.Size = sizeof(ids);
    descriptor.Type = kFilterTypeEventId;
    ENABLE_TRACE_PARAMETERS parameters{};
    parameters.Version = ENABLE_TRACE_PARAMETERS_VERSION_2;
    parameters.EnableFilterDesc = &descriptor;
    parameters.FilterDescCount = 1;
    ULONG enabled = EnableTraceEx2(g_session, &kKernelProcess, EVENT_CONTROL_CODE_ENABLE_PROVIDER, TRACE_LEVEL_INFORMATION,
                                   kProcessKeyword, 0, 0, &parameters);
    if (enabled != ERROR_SUCCESS)   // No event filters (older Windows): stops come too and are ignored.
        enabled = EnableTraceEx2(g_session, &kKernelProcess, EVENT_CONTROL_CODE_ENABLE_PROVIDER, TRACE_LEVEL_INFORMATION, kProcessKeyword, 0, 0, nullptr);
    if (enabled != ERROR_SUCCESS) { Stop(); return false; }
    wchar_t name[std::size(kSessionName)]{};
    std::memcpy(name, kSessionName, sizeof(kSessionName));
    EVENT_TRACE_LOGFILEW log{};
    log.LoggerName = name;
    log.ProcessTraceMode = PROCESS_TRACE_MODE_REAL_TIME | PROCESS_TRACE_MODE_EVENT_RECORD;
    log.EventRecordCallback = &OnEvent;
    g_trace = OpenTraceW(&log);
    if (g_trace == INVALID_PROCESSTRACE_HANDLE) { Stop(); return false; }
    g_thread = CreateThread(nullptr, 0, Pump, nullptr, 0, nullptr);
    if (!g_thread) { Stop(); return false; }
    return true;
}

void Stop() {
    if (g_session) {
        Properties props = MakeProperties();
        ControlTraceW(g_session, nullptr, &props.p, EVENT_TRACE_CONTROL_STOP);
        g_session = 0;
    }
    if (g_trace != INVALID_PROCESSTRACE_HANDLE) {
        CloseTrace(g_trace);
        g_trace = INVALID_PROCESSTRACE_HANDLE;
    }
    if (g_thread) {
        WaitForSingleObject(g_thread, 2000);
        CloseHandle(g_thread);
        g_thread = nullptr;
    }
    g_window = nullptr;
}

} // namespace flatline::gamestart
