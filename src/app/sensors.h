// GPU and CPU readings for the overlay, from low-overhead sources only.
//
// GPU (NVIDIA): temperature, usage, core and memory clock and fan speed come
// from NVAPI's public queries, the same ones the NVIDIA overlay and MSI
// Afterburner's default sensors use. VRAM comes from NVML (nvml.dll, part of
// the driver). Power (NVML) and voltage (NVAPI) are read only when the user
// turns them on: on some drivers these queries make the driver stall briefly,
// which shows up as stutter (the MSI Afterburner "power percent" issue).
//
// CPU: total and busiest-core usage from Windows' own counters
// (GetSystemTimes, NtQuerySystemInformation), effective clock from the
// "% Processor Performance" counter that Task Manager uses, RAM from
// GlobalMemoryStatusEx. CPU temperature and power need a kernel driver, which
// Flatline does not install: power is not offered, and the Experimental build
// reads the temperature from a monitoring tool (cpu_temp_reader.h). The Stable
// build still shows Windows' ACPI thermal zone.
//
// One background thread reads once a second, and only the groups the overlay
// shows. Nothing runs while nothing is requested.
#pragma once

#include "core/cpu_temp.h"

#include <windows.h>
#include <cstdint>
#include <string>

namespace spikebuster::sensors {

struct Request {
    bool gpu = false;        // Temperature, usage, clocks, fan, VRAM.
    bool gpuPower = false;   // Opt-in.
    bool gpuVoltage = false; // Opt-in.
    bool cpu = false;        // Usage, clock, RAM.
    bool cpuTemp = false;    // From a monitoring tool; also without the rest of the CPU readings.
};

struct Values {
    bool gpuAvailable = false;
    std::wstring gpuName;
    std::wstring gpuError;   // Why GPU readings are missing.
    int gpuTempC = -1;
    int gpuUsagePct = -1;
    int gpuClockMhz = -1;
    int memClockMhz = -1;
    int fanRpm = -1;
    int fanPct = -1;         // Fan duty when the driver gives no RPM.
    double vramUsedMb = -1;
    double vramTotalMb = -1;
    double powerW = -1;
    double voltageMv = -1;

    int cpuUsagePct = -1;
    int cpuBusiestCorePct = -1;
    int cpuClockMhz = -1;
    int cpuTempC = -1;       // -1 without a tool that gives one (Stable: when Windows exposes no thermal zone).
    core::CpuTempTool cpuTempTool = core::CpuTempTool::None;
    bool cpuTempRead = false;   // The tools were asked this time.
    double ramUsedGb = -1;
    double ramTotalGb = -1;

    ULONGLONG tick = 0;      // GetTickCount64 of the last reading; 0 = none yet.
};

void Start();
void Stop();
void SetRequest(const Request& request);
Values Latest();

// CPU time (100 ns units) the reading thread has used.
uint64_t CpuTime();

} // namespace spikebuster::sensors
