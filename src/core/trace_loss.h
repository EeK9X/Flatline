// Flatline core: frame events Windows dropped before Flatline could read them (1.87).
//
// Windows' event trace has a fixed amount of memory. On a very busy PC it can drop events, and the
// gap then looks like a long frame. Windows counts what it dropped since the trace started.
// No Windows headers.
#pragma once

#include <cstdint>
#include <string>

namespace spikebuster::core {

struct TraceLoss {
    uint64_t events = 0;    // Single events dropped.
    uint64_t buffers = 0;   // Whole buffers (many events each) dropped.
    bool read = false;      // Windows gave the count at least once; without it, 0 proves nothing.
    bool Any() const { return events || buffers; }
    void Add(const TraceLoss& more) { events += more.events; buffers += more.buffers; read = read || more.read; }
};

// Turns the trace's running totals into what is new since the last reading.
class TraceLossCounter {
public:
    void Restart() { events_ = buffers_ = 0; }   // A new trace counts from 0 again.
    TraceLoss Update(uint32_t events, uint32_t buffers);

private:
    uint32_t events_ = 0, buffers_ = 0;
};

// "Windows dropped 12 frame events in this session..." for the Analyzer; empty when nothing was dropped.
std::wstring TraceLossWarning(const TraceLoss& loss);
// The report's line; says 0 or "not read" too, so it always shows whether the measurement is complete.
std::wstring TraceLossReport(const TraceLoss& loss);

} // namespace spikebuster::core
