#include "cpu_temp_reader.h"

#include <windows.h>
#include <tlhelp32.h>
#include <winhttp.h>

#include <algorithm>
#include <cstring>
#include <ctime>
#include <string>
#include <vector>

namespace spikebuster::sensors {
namespace {

using core::CpuTempTool;
constexpr size_t kMaxBytes = 4u << 20;   // The largest of these, with every sensor of a big PC, stays well under 1 MB.

// A copy, so the tool can't change it while it is checked. Opened anew each time: an open mapping would outlive its tool.
std::vector<uint8_t> SharedMemory(const wchar_t* name) {
    std::vector<uint8_t> copy;
    HANDLE mapping = OpenFileMappingW(FILE_MAP_READ, FALSE, name);
    if (!mapping) return copy;
    if (const void* view = MapViewOfFile(mapping, FILE_MAP_READ, 0, 0, 0)) {
        MEMORY_BASIC_INFORMATION info{};
        if (VirtualQuery(view, &info, sizeof(info)) && info.State == MEM_COMMIT) {
            copy.resize((std::min)(static_cast<size_t>(info.RegionSize), kMaxBytes));
            std::memcpy(copy.data(), view, copy.size());
        }
        UnmapViewOfFile(view);
    }
    CloseHandle(mapping);
    return copy;
}

bool LibreHardwareMonitorRuns() {
    HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snapshot == INVALID_HANDLE_VALUE) return false;
    PROCESSENTRY32W entry{sizeof(entry)};
    bool found = false;
    for (BOOL more = Process32FirstW(snapshot, &entry); more && !found; more = Process32NextW(snapshot, &entry))
        found = _wcsicmp(entry.szExeFile, L"LibreHardwareMonitor.exe") == 0;
    CloseHandle(snapshot);
    return found;
}

// Its web server's page with every sensor, on this PC only: no proxy, no redirects.
std::string LibreHardwareMonitorPage() {
    std::string body;
    HINTERNET session = WinHttpOpen(L"Flatline", WINHTTP_ACCESS_TYPE_NO_PROXY, WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (!session) return body;
    WinHttpSetTimeouts(session, 300, 300, 300, 300);
    HINTERNET connection = WinHttpConnect(session, L"127.0.0.1", 8085, 0);
    HINTERNET request = connection ? WinHttpOpenRequest(connection, L"GET", L"/data.json", nullptr, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, 0) : nullptr;
    DWORD policy = WINHTTP_OPTION_REDIRECT_POLICY_NEVER;
    if (request && WinHttpSetOption(request, WINHTTP_OPTION_REDIRECT_POLICY, &policy, sizeof(policy)) &&
        WinHttpSendRequest(request, WINHTTP_NO_ADDITIONAL_HEADERS, 0, WINHTTP_NO_REQUEST_DATA, 0, 0, 0) && WinHttpReceiveResponse(request, nullptr)) {
        char part[16384];
        for (DWORD read = 0; body.size() < kMaxBytes && WinHttpReadData(request, part, sizeof(part), &read) && read;) body.append(part, read);
    }
    if (request) WinHttpCloseHandle(request);
    if (connection) WinHttpCloseHandle(connection);
    WinHttpCloseHandle(session);
    return body;
}

// Asked every 2 s at most, and only while it runs (looked up every 5 s): a request takes longer than reading memory.
double LibreHardwareMonitor() {
    static ULONGLONG lookedUp = 0, asked = 0, answered = 0;
    static bool runs = false;
    static double celsius = -1;
    const ULONGLONG now = GetTickCount64();
    if (!lookedUp || now - lookedUp >= 5000) { lookedUp = now; runs = LibreHardwareMonitorRuns(); }
    if (!runs) return celsius = -1;
    if (!asked || now - asked >= 1900) {
        asked = now;
        const double c = core::LibreHardwareMonitorCpu(LibreHardwareMonitorPage());
        // A busy PC can make it miss an answer: the last value stands for a few seconds.
        if (c > 0 || now - answered > 7000) { celsius = c; answered = now; }
    }
    return celsius;
}

} // namespace

CpuTempReading ReadCpuTemp() {
    static core::FrozenData coreTemp, aida64, gpuZ;
    const int64_t now = std::time(nullptr);
    const ULONGLONG tick = GetTickCount64();
    std::vector<uint8_t> data = SharedMemory(L"Global\\HWiNFO_SENS_SM2");
    if (const double c = core::HwInfoCpu(data.data(), data.size(), now); c > 0) return {CpuTempTool::HwInfo, c};
    data = SharedMemory(L"CoreTempMappingObjectEx");
    if (const double c = core::CoreTempCpu(data.data(), data.size()); c > 0 && !coreTemp.Frozen(data.data(), data.size(), tick)) return {CpuTempTool::CoreTemp, c};
    data = SharedMemory(L"MAHMSharedMemory");
    if (const double c = core::AfterburnerCpu(data.data(), data.size(), now); c > 0) return {CpuTempTool::Afterburner, c};
    data = SharedMemory(L"AIDA64_SensorValues");
    const char* tags = reinterpret_cast<const char*>(data.data());
    if (const double c = core::Aida64Cpu({tags, static_cast<size_t>(std::find(tags, tags + data.size(), '\0') - tags)}); c > 0 && !aida64.Frozen(data.data(), data.size(), tick)) return {CpuTempTool::Aida64, c};
    if (const double c = LibreHardwareMonitor(); c > 0) return {CpuTempTool::LibreHardwareMonitor, c};
    data = SharedMemory(L"GPUZShMem");
    if (const double c = core::GpuZCpu(data.data(), data.size()); c > 0 && !gpuZ.Frozen(data.data(), data.size(), tick)) return {CpuTempTool::GpuZ, c};
    return {};
}

} // namespace spikebuster::sensors
