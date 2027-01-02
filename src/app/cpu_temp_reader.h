// CPU temperature from the monitoring tool that is running (core/cpu_temp.h). Read by the
// sensor thread, once a second and only while the overlay shows it.
#pragma once

#include "core/cpu_temp.h"

namespace spikebuster::sensors {

struct CpuTempReading {
    core::CpuTempTool tool = core::CpuTempTool::None;
    double celsius = -1;
};
CpuTempReading ReadCpuTemp();

} // namespace spikebuster::sensors
