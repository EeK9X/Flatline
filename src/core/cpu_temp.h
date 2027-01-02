// CPU temperature from a monitoring tool the user runs (2.24, Experimental).
// Windows has no CPU temperature of its own: it takes a driver, and Flatline
// installs none. These tools have one and share what they read. Flatline only
// reads the copies given here, so every size and number in them is checked.
// The layouts come from Core Temp's developer page, AIDA64's manual and, for
// the others, published readers of the same data. No Windows headers.
#pragma once

#include <cstddef>
#include <cstdint>
#include <string_view>

namespace spikebuster::core {

enum class CpuTempTool { None, CoreTemp, HwInfo, Afterburner, Aida64, LibreHardwareMonitor, GpuZ };
const wchar_t* CpuTempToolName(CpuTempTool tool);

// Each returns degrees Celsius, or -1 without a usable reading.
// `unixNow`: seconds since 1970. A tool that stopped updating (closed, its memory
// kept open by another reader) gives no reading.
double CoreTempCpu(const uint8_t* data, size_t size);
double HwInfoCpu(const uint8_t* data, size_t size, int64_t unixNow);
double AfterburnerCpu(const uint8_t* data, size_t size, int64_t unixNow);
double Aida64Cpu(std::string_view tags);
double LibreHardwareMonitorCpu(std::string_view json);
double GpuZCpu(const uint8_t* data, size_t size);

} // namespace spikebuster::core
