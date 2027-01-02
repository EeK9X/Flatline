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

enum class CpuTempTool { None, CoreTemp, HwInfo, Afterburner, Aida64, LibreHardwareMonitor, GpuZ, PawnIo };
const wchar_t* CpuTempToolName(CpuTempTool tool);

// Each returns degrees Celsius, or -1 without a usable reading.
// `unixNow`: seconds since 1970. HWiNFO and Afterburner say when they last wrote: a tool
// that stopped (its memory kept open by another reader) gives no reading.
double CoreTempCpu(const uint8_t* data, size_t size);
double HwInfoCpu(const uint8_t* data, size_t size, int64_t unixNow);
double AfterburnerCpu(const uint8_t* data, size_t size, int64_t unixNow);
double Aida64Cpu(std::string_view tags);
double LibreHardwareMonitorCpu(std::string_view json);
double GpuZCpu(const uint8_t* data, size_t size);

// The others don't say when in a form known for sure: data that hasn't changed at all for 5 minutes is a stopped tool's.
class FrozenData {
public:
    bool Frozen(const uint8_t* data, size_t size, uint64_t nowMs);
private:
    uint64_t m_hash = 0, m_since = 0;
};

} // namespace spikebuster::core
