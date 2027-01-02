// The PawnIO driver's device, and the reading made with it (core/pawnio.h). Used by the sensor thread only.
#pragma once

#include "core/pawnio.h"

namespace spikebuster::sensors {

double ReadPawnIoCpuTemp();      // -1 without a reading.
core::PawnIoState PawnIoReadingState();
void ClosePawnIo();              // Lets go of the driver at once.

} // namespace spikebuster::sensors
