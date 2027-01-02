#include "sensors.h"

#include "cpu_temp_reader.h"
#include "pawnio_device.h"

#include <nvapi.h>
#include <pdh.h>
#include <pdhmsg.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <mutex>
#include <thread>
#include <vector>

namespace spikebuster::sensors {
namespace {

std::mutex g_mutex;
std::condition_variable g_wake;
std::thread g_thread;
bool g_stop = false;
bool g_changed = false;   // The request asks for something new: read at once.
Request g_request;
Values g_latest;

// ---------------------------------------------------------------------------
// NVIDIA: NVAPI public queries, NVML for memory and (opt-in) power.
// ---------------------------------------------------------------------------

struct NvmlMemory { unsigned long long total, free, used; };
using NvmlDevice = void*;
using NvmlInitFn = int (*)();
using NvmlShutdownFn = int (*)();
using NvmlHandleFn = int (*)(unsigned int, NvmlDevice*);
using NvmlMemoryFn = int (*)(NvmlDevice, NvmlMemory*);
using NvmlPowerFn = int (*)(NvmlDevice, unsigned int*);
using NvmlFanCountFn = int (*)(NvmlDevice, unsigned int*);
using NvmlFanPercentFn = int (*)(NvmlDevice, unsigned int, unsigned int*);
struct NvmlFanSpeedInfo { unsigned int version, fan, speed; };   // nvmlFanSpeedInfo_v1_t
using NvmlFanRpmFn = int (*)(NvmlDevice, NvmlFanSpeedInfo*);

// NVAPI's voltage-rail status. Not in the public header; MSI Afterburner and
// LibreHardwareMonitor read the core voltage through it. Opt-in only.
struct NvVoltageStatus {
    NvU32 version;
    NvU32 flags;
    NvU32 reserved1[8];
    NvU32 valueMicrovolts;
    NvU32 reserved2[8];
};
static_assert(sizeof(NvVoltageStatus) == 76, "NVAPI voltage status layout");
using NvVoltageFn = NvAPI_Status (*)(NvPhysicalGpuHandle, NvVoltageStatus*);
using NvQueryInterfaceFn = void* (*)(unsigned int);
constexpr unsigned int kVoltageQueryId = 0x465F9BCF;

struct Gpu {
    bool tried = false;
    bool nvapi = false;
    NvPhysicalGpuHandle handle{};
    std::wstring name;
    std::wstring error;
    HMODULE nvml{};
    bool nvmlReady = false;
    NvmlDevice nvmlDevice{};
    NvmlShutdownFn nvmlShutdown{};
    NvmlMemoryFn nvmlMemory{};
    NvmlPowerFn nvmlPower{};
    NvmlFanCountFn nvmlFanCount{};
    NvmlFanPercentFn nvmlFanPercent{};
    NvmlFanRpmFn nvmlFanRpm{};
    NvVoltageFn voltage{};
    bool voltageTried = false;
};
Gpu g_gpu;

void OpenGpu() {
    if (g_gpu.tried) return;
    g_gpu.tried = true;
    if (NvAPI_Initialize() != NVAPI_OK) { g_gpu.error = L"No NVIDIA driver found"; return; }
    NvPhysicalGpuHandle handles[NVAPI_MAX_PHYSICAL_GPUS]{};
    NvU32 count = 0;
    if (NvAPI_EnumPhysicalGPUs(handles, &count) != NVAPI_OK || count == 0) { g_gpu.error = L"No NVIDIA GPU found"; return; }
    g_gpu.handle = handles[0];
    g_gpu.nvapi = true;
    NvAPI_ShortString name{};
    if (NvAPI_GPU_GetFullName(g_gpu.handle, name) == NVAPI_OK)
        for (const char* p = name; *p; ++p) g_gpu.name += static_cast<wchar_t>(static_cast<unsigned char>(*p));
    // NVML ships with the driver in System32 (older drivers: NVSMI folder).
    g_gpu.nvml = LoadLibraryExW(L"nvml.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!g_gpu.nvml) g_gpu.nvml = LoadLibraryW(L"C:\\Program Files\\NVIDIA Corporation\\NVSMI\\nvml.dll");
    if (g_gpu.nvml) {
        auto init = reinterpret_cast<NvmlInitFn>(GetProcAddress(g_gpu.nvml, "nvmlInit_v2"));
        auto handle = reinterpret_cast<NvmlHandleFn>(GetProcAddress(g_gpu.nvml, "nvmlDeviceGetHandleByIndex_v2"));
        g_gpu.nvmlShutdown = reinterpret_cast<NvmlShutdownFn>(GetProcAddress(g_gpu.nvml, "nvmlShutdown"));
        g_gpu.nvmlMemory = reinterpret_cast<NvmlMemoryFn>(GetProcAddress(g_gpu.nvml, "nvmlDeviceGetMemoryInfo"));
        g_gpu.nvmlPower = reinterpret_cast<NvmlPowerFn>(GetProcAddress(g_gpu.nvml, "nvmlDeviceGetPowerUsage"));
        g_gpu.nvmlFanCount = reinterpret_cast<NvmlFanCountFn>(GetProcAddress(g_gpu.nvml, "nvmlDeviceGetNumFans"));
        g_gpu.nvmlFanPercent = reinterpret_cast<NvmlFanPercentFn>(GetProcAddress(g_gpu.nvml, "nvmlDeviceGetFanSpeed_v2"));
        g_gpu.nvmlFanRpm = reinterpret_cast<NvmlFanRpmFn>(GetProcAddress(g_gpu.nvml, "nvmlDeviceGetFanSpeedRPM"));
        if (init && handle && init() == 0 && handle(0, &g_gpu.nvmlDevice) == 0) g_gpu.nvmlReady = true;
    }
}

void CloseGpu() {
    if (g_gpu.nvmlReady && g_gpu.nvmlShutdown) g_gpu.nvmlShutdown();
    if (g_gpu.nvml) FreeLibrary(g_gpu.nvml);
    if (g_gpu.nvapi) NvAPI_Unload();
    g_gpu = {};
}

void ReadGpu(const Request& request, Values& v) {
    OpenGpu();
    v.gpuName = g_gpu.name;
    v.gpuError = g_gpu.error;
    if (!g_gpu.nvapi) return;
    v.gpuAvailable = true;
    NV_GPU_THERMAL_SETTINGS thermal{};
    thermal.version = NV_GPU_THERMAL_SETTINGS_VER;
    if (NvAPI_GPU_GetThermalSettings(g_gpu.handle, NVAPI_THERMAL_TARGET_ALL, &thermal) == NVAPI_OK) {
        for (NvU32 i = 0; i < thermal.count && i < NVAPI_MAX_THERMAL_SENSORS_PER_GPU; ++i)
            if (thermal.sensor[i].target == NVAPI_THERMAL_TARGET_GPU) { v.gpuTempC = thermal.sensor[i].currentTemp; break; }
    }
    NV_GPU_DYNAMIC_PSTATES_INFO_EX load{};
    load.version = NV_GPU_DYNAMIC_PSTATES_INFO_EX_VER;
    if (NvAPI_GPU_GetDynamicPstatesInfoEx(g_gpu.handle, &load) == NVAPI_OK && load.utilization[0].bIsPresent)
        v.gpuUsagePct = static_cast<int>(load.utilization[0].percentage);
    NV_GPU_CLOCK_FREQUENCIES clocks{};
    clocks.version = NV_GPU_CLOCK_FREQUENCIES_VER;
    clocks.ClockType = NV_GPU_CLOCK_FREQUENCIES_CURRENT_FREQ;
    if (NvAPI_GPU_GetAllClockFrequencies(g_gpu.handle, &clocks) == NVAPI_OK) {
        const auto& core = clocks.domain[NVAPI_GPU_PUBLIC_CLOCK_GRAPHICS];
        const auto& memory = clocks.domain[NVAPI_GPU_PUBLIC_CLOCK_MEMORY];
        if (core.bIsPresent) v.gpuClockMhz = static_cast<int>(core.frequency / 1000);
        if (memory.bIsPresent) v.memClockMhz = static_cast<int>(memory.frequency / 1000);
    }
    NvU32 rpm = 0;
    if (NvAPI_GPU_GetTachReading(g_gpu.handle, &rpm) == NVAPI_OK) v.fanRpm = static_cast<int>(rpm);
    // RTX 30 and newer often don't answer the NVAPI tach call: ask NVML (fan 0's RPM,
    // or the highest fan's duty in percent).
    if (v.fanRpm < 0 && g_gpu.nvmlReady) {
        unsigned int fans = 1;
        if (g_gpu.nvmlFanCount && g_gpu.nvmlFanCount(g_gpu.nvmlDevice, &fans) != 0) fans = 1;
        if (g_gpu.nvmlFanRpm) {
            NvmlFanSpeedInfo info{static_cast<unsigned int>(sizeof(NvmlFanSpeedInfo) | (1u << 24)), 0, 0};
            if (g_gpu.nvmlFanRpm(g_gpu.nvmlDevice, &info) == 0) v.fanRpm = static_cast<int>(info.speed);
        }
        if (v.fanRpm < 0 && g_gpu.nvmlFanPercent) {
            for (unsigned int fan = 0; fan < std::min(fans, 8u); ++fan) {
                unsigned int percent = 0;
                if (g_gpu.nvmlFanPercent(g_gpu.nvmlDevice, fan, &percent) == 0) v.fanPct = std::max(v.fanPct, static_cast<int>(percent));
            }
        }
    }
    if (g_gpu.nvmlReady && g_gpu.nvmlMemory) {
        NvmlMemory memory{};
        if (g_gpu.nvmlMemory(g_gpu.nvmlDevice, &memory) == 0) {
            v.vramUsedMb = static_cast<double>(memory.used) / (1024.0 * 1024.0);
            v.vramTotalMb = static_cast<double>(memory.total) / (1024.0 * 1024.0);
        }
    }
    if (request.gpuPower && g_gpu.nvmlReady && g_gpu.nvmlPower) {
        unsigned int milliwatts = 0;
        if (g_gpu.nvmlPower(g_gpu.nvmlDevice, &milliwatts) == 0) v.powerW = milliwatts / 1000.0;
    }
    if (request.gpuVoltage) {
        if (!g_gpu.voltageTried) {
            g_gpu.voltageTried = true;
            HMODULE nvapi = GetModuleHandleW(L"nvapi64.dll");
            auto query = nvapi ? reinterpret_cast<NvQueryInterfaceFn>(GetProcAddress(nvapi, "nvapi_QueryInterface")) : nullptr;
            if (query) g_gpu.voltage = reinterpret_cast<NvVoltageFn>(query(kVoltageQueryId));
        }
        if (g_gpu.voltage) {
            NvVoltageStatus status{};
            status.version = static_cast<NvU32>(sizeof(status) | (1u << 16));
            if (g_gpu.voltage(g_gpu.handle, &status) == NVAPI_OK && status.valueMicrovolts > 0) v.voltageMv = status.valueMicrovolts / 1000.0;
        }
    }
}

// ---------------------------------------------------------------------------
// CPU and RAM: Windows' own counters.
// ---------------------------------------------------------------------------

struct CorePerformance {
    LARGE_INTEGER idle, kernel, user, dpc, interrupt;
    ULONG interruptCount;
};
using NtQuerySystemInformationFn = LONG (WINAPI*)(ULONG, PVOID, ULONG, PULONG);
constexpr ULONG kSystemProcessorPerformanceInformation = 8;

struct Cpu {
    bool tried = false;
    NtQuerySystemInformationFn query{};
    std::vector<CorePerformance> previousCores;
    ULONGLONG previousIdle = 0, previousTotal = 0;
    PDH_HQUERY pdh{};
    PDH_HCOUNTER performance{}, frequency{};
    // ACPI thermal zones (no driver needed). Often the CPU package sensor; on some
    // boards a fixed motherboard value.
    bool thermalTried = false;
    PDH_HQUERY thermal{};
    PDH_HCOUNTER zones{};
};
Cpu g_cpu;

ULONGLONG FileTimeValue(const FILETIME& t) { return (static_cast<ULONGLONG>(t.dwHighDateTime) << 32) | t.dwLowDateTime; }

void OpenCpu() {
    if (g_cpu.tried) return;
    g_cpu.tried = true;
    g_cpu.query = reinterpret_cast<NtQuerySystemInformationFn>(GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "NtQuerySystemInformation"));
    if (PdhOpenQueryW(nullptr, 0, &g_cpu.pdh) == ERROR_SUCCESS) {
        const bool ok = PdhAddEnglishCounterW(g_cpu.pdh, L"\\Processor Information(_Total)\\% Processor Performance", 0, &g_cpu.performance) == ERROR_SUCCESS &&
            PdhAddEnglishCounterW(g_cpu.pdh, L"\\Processor Information(_Total)\\Processor Frequency", 0, &g_cpu.frequency) == ERROR_SUCCESS;
        if (!ok) { PdhCloseQuery(g_cpu.pdh); g_cpu.pdh = nullptr; }
        // No sample here: ReadCpu takes the first one, and the clock shows from the second, a second later.
    }
}

void CloseCpu() {
    if (g_cpu.pdh) PdhCloseQuery(g_cpu.pdh);
    if (g_cpu.thermal) PdhCloseQuery(g_cpu.thermal);
    g_cpu = {};
}

void ReadCpu(Values& v) {
    OpenCpu();
    FILETIME idleTime{}, kernelTime{}, userTime{};
    if (GetSystemTimes(&idleTime, &kernelTime, &userTime)) {
        const ULONGLONG idle = FileTimeValue(idleTime);
        const ULONGLONG total = FileTimeValue(kernelTime) + FileTimeValue(userTime);   // Kernel time includes idle.
        if (g_cpu.previousTotal && total > g_cpu.previousTotal) {
            const double busy = 1.0 - static_cast<double>(idle - g_cpu.previousIdle) / static_cast<double>(total - g_cpu.previousTotal);
            v.cpuUsagePct = static_cast<int>(std::lround(std::clamp(busy, 0.0, 1.0) * 100.0));
        }
        g_cpu.previousIdle = idle;
        g_cpu.previousTotal = total;
    }
    if (g_cpu.query) {
        std::vector<CorePerformance> cores(256);
        ULONG bytes = 0;
        if (g_cpu.query(kSystemProcessorPerformanceInformation, cores.data(), static_cast<ULONG>(cores.size() * sizeof(CorePerformance)), &bytes) >= 0) {
            cores.resize(bytes / sizeof(CorePerformance));
            if (g_cpu.previousCores.size() == cores.size()) {
                double busiest = 0;
                for (size_t i = 0; i < cores.size(); ++i) {
                    const auto& a = g_cpu.previousCores[i];
                    const auto& b = cores[i];
                    const double total = static_cast<double>((b.kernel.QuadPart + b.user.QuadPart) - (a.kernel.QuadPart + a.user.QuadPart));
                    const double idle = static_cast<double>(b.idle.QuadPart - a.idle.QuadPart);
                    if (total > 0) busiest = std::max(busiest, 1.0 - idle / total);
                }
                v.cpuBusiestCorePct = static_cast<int>(std::lround(std::clamp(busiest, 0.0, 1.0) * 100.0));
            }
            g_cpu.previousCores = std::move(cores);
        }
    }
    if (g_cpu.pdh && PdhCollectQueryData(g_cpu.pdh) == ERROR_SUCCESS) {
        PDH_FMT_COUNTERVALUE performance{}, frequency{};
        if (PdhGetFormattedCounterValue(g_cpu.performance, PDH_FMT_DOUBLE, nullptr, &performance) == ERROR_SUCCESS &&
            PdhGetFormattedCounterValue(g_cpu.frequency, PDH_FMT_DOUBLE, nullptr, &frequency) == ERROR_SUCCESS &&
            frequency.doubleValue > 0)
            v.cpuClockMhz = static_cast<int>(std::lround(frequency.doubleValue * performance.doubleValue / 100.0));
    }
    MEMORYSTATUSEX memory{sizeof(memory)};
    if (GlobalMemoryStatusEx(&memory)) {
        v.ramTotalGb = static_cast<double>(memory.ullTotalPhys) / (1024.0 * 1024.0 * 1024.0);
        v.ramUsedGb = static_cast<double>(memory.ullTotalPhys - memory.ullAvailPhys) / (1024.0 * 1024.0 * 1024.0);
    }
}

// Hottest ACPI thermal zone, in tenths of a kelvin. -1 without one; values outside 1..125 °C are ignored.
int ReadThermalZone() {
    if (!g_cpu.thermalTried) {
        g_cpu.thermalTried = true;
        if (PdhOpenQueryW(nullptr, 0, &g_cpu.thermal) == ERROR_SUCCESS &&
            PdhAddEnglishCounterW(g_cpu.thermal, L"\\Thermal Zone Information(*)\\High Precision Temperature", 0, &g_cpu.zones) != ERROR_SUCCESS) {
            PdhCloseQuery(g_cpu.thermal);
            g_cpu.thermal = nullptr;
        }
    }
    DWORD bytes = 0, count = 0;
    if (!g_cpu.thermal || PdhCollectQueryData(g_cpu.thermal) != ERROR_SUCCESS ||
        PdhGetFormattedCounterArrayW(g_cpu.zones, PDH_FMT_DOUBLE, &bytes, &count, nullptr) != PDH_MORE_DATA || !bytes) return -1;
    std::vector<BYTE> buffer(bytes);
    auto* items = reinterpret_cast<PDH_FMT_COUNTERVALUE_ITEM_W*>(buffer.data());
    if (PdhGetFormattedCounterArrayW(g_cpu.zones, PDH_FMT_DOUBLE, &bytes, &count, items) != ERROR_SUCCESS) return -1;
    double hottest = -1;
    for (DWORD i = 0; i < count; ++i) {
        const double c = items[i].FmtValue.doubleValue / 10.0 - 273.15;
        if (items[i].FmtValue.CStatus == ERROR_SUCCESS && c > 1 && c < 125) hottest = std::max(hottest, c);
    }
    return static_cast<int>(std::lround(hottest));
}

void Worker() {
    std::unique_lock lock(g_mutex);
    while (!g_stop) {
        const Request request = g_request;
        g_changed = false;
        if (!request.cpuTemp || !request.cpuTempDriver) ClosePawnIo();
        if (request.gpu || request.gpuPower || request.gpuVoltage || request.cpu || request.cpuTemp) {
            lock.unlock();
            Values v;
            if (request.gpu || request.gpuPower || request.gpuVoltage) ReadGpu(request, v);
            if (request.cpu) ReadCpu(v);
            if (request.cpuTemp) {
                CpuTempReading reading;
                if (request.cpuTempDriver) {
                    reading = {core::CpuTempTool::PawnIo, ReadPawnIoCpuTemp()};
                    v.pawnIo = PawnIoReadingState();
                }
                if (reading.celsius <= 0) reading = request.cpuTempTools ? ReadCpuTemp() : CpuTempReading{};
                v.cpuTempTool = reading.tool;
                v.cpuTempC = reading.celsius > 0 ? static_cast<int>(std::lround(reading.celsius)) : ReadThermalZone();
                v.cpuTempRead = true;
                v.cpuTempToolsAsked = request.cpuTempTools;
            }
            v.tick = GetTickCount64();
            lock.lock();
            g_latest = std::move(v);
            g_wake.wait_for(lock, std::chrono::milliseconds(1000), [] { return g_stop || g_changed; });
        } else {
            g_wake.wait(lock, [] { return g_stop || g_changed; });   // Nothing shown: sleep until the overlay asks for readings.
        }
    }
    lock.unlock();
    CloseGpu();
    CloseCpu();
    ClosePawnIo();
}

} // namespace

void Start() {
    std::lock_guard lock(g_mutex);
    if (g_thread.joinable()) return;
    g_stop = false;
    g_thread = std::thread(Worker);
}

void Stop() {
    {
        std::lock_guard lock(g_mutex);
        g_stop = true;
    }
    g_wake.notify_all();
    if (g_thread.joinable()) g_thread.join();
}

void SetRequest(const Request& request) {
    bool wake = false;
    {
        std::lock_guard lock(g_mutex);
        const bool before = g_request.gpu || g_request.gpuPower || g_request.gpuVoltage || g_request.cpu || g_request.cpuTemp;
        wake = !before || g_request.cpuTemp != request.cpuTemp || g_request.cpuTempTools != request.cpuTempTools || g_request.cpuTempDriver != request.cpuTempDriver || g_request.gpuPower != request.gpuPower || g_request.gpuVoltage != request.gpuVoltage;
        g_request = request;
        g_changed = g_changed || wake;
    }
    if (wake) g_wake.notify_all();
}

uint64_t CpuTime() {
    std::lock_guard lock(g_mutex);
    if (!g_thread.joinable()) return 0;
    FILETIME created{}, exited{}, kernel{}, user{};
    if (!GetThreadTimes(g_thread.native_handle(), &created, &exited, &kernel, &user)) return 0;
    return ((static_cast<uint64_t>(kernel.dwHighDateTime) << 32) | kernel.dwLowDateTime) +
           ((static_cast<uint64_t>(user.dwHighDateTime) << 32) | user.dwLowDateTime);
}

Values Latest() {
    std::lock_guard lock(g_mutex);
    return g_latest;
}

} // namespace spikebuster::sensors
