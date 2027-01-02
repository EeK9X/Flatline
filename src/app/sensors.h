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
// Flatline does not install: power is not offered. The temperature is Windows'
// ACPI thermal zone, often not the CPU's, or in the Experimental build the value
// of a monitoring tool when one runs (cpu_temp_reader.h), or of the PawnIO
// driver when the user installed it and picked it (pawnio_device.h).
//
// One background thread reads once a second, and only the groups the overlay
// shows. Nothing runs while nothing is requested.
#pragma once

#include "core/cpu_temp.h"
#include "core/pawnio.h"

#include <windows.h>
#include <cstdint>
#include <string>

namespace spikebuster::sensors {

struct Request {
    bool gpu = false;        // Temperature, usage, clocks, fan, VRAM.
    bool gpuPower = false;   // Opt-in.
    bool gpuVoltage = false; // Opt-in.
    bool cpu = false;        // Usage, clock, RAM.
    bool cpuTemp = false;       // Also without the rest of the CPU readings.
    bool cpuTempTools = false;  // From a monitoring tool when one runs, else from Windows.
    bool cpuTempDriver = false; // From the PawnIO driver first (core/pawnio.h). Off: the driver is let go at once.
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
    int cpuTempC = -1;       // -1 when neither a tool nor Windows gives one.
    core::CpuTempTool cpuTempTool = core::CpuTempTool::None;   // None: Windows' ACPI thermal zone.
    bool cpuTempRead = false;         // Asked for this time,
    bool cpuTempToolsAsked = false;   // the tools too,
    core::PawnIoState pawnIo = core::PawnIoState::Closed;   // and how it went with PawnIO.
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
