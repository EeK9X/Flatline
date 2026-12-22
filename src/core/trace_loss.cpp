#include "trace_loss.h"

namespace spikebuster::core {

TraceLoss TraceLossCounter::Update(uint32_t events, uint32_t buffers) {
    // Unsigned 32-bit differences stay right when Windows' counters wrap.
    const TraceLoss added{static_cast<uint32_t>(events - events_), static_cast<uint32_t>(buffers - buffers_), true};
    events_ = events;
    buffers_ = buffers;
    return added;
}

std::wstring TraceLossWarning(const TraceLoss& loss) {
    if (!loss.Any()) return {};
    const uint64_t count = loss.events ? loss.events : loss.buffers;
    const std::wstring what = std::wstring(loss.events ? L" frame event" : L" block") + (count == 1 ? L"" : L"s") +
                              (loss.events ? L"" : L" of frame events");
    return L"Windows dropped " + std::to_wstring(count) + what +
           L" in this session, usually because the PC was too busy. Some spikes may be gaps in the data, not stutter.";
}

std::wstring TraceLossReport(const TraceLoss& loss) {
    if (!loss.read) return L"Dropped by Windows: not read";
    return L"Dropped by Windows: " + std::to_wstring(loss.events) + L" events, " + std::to_wstring(loss.buffers) + L" buffers";
}

} // namespace spikebuster::core
