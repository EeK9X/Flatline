#include "core/color_management.h"

namespace spikebuster::core {

namespace {

constexpr int kStepMs = 50, kHdrOffMs = 5000, kSettleMs = 500, kChangeMs = 3000, kTries = 3;

template <class Done> bool WaitFor(ColorDisplay& display, int limitMs, Done done) {
    for (int waited = 0;; waited += kStepMs) {
        if (done(display.Read())) return true;
        if (waited >= limitMs) return false;
        display.Wait(kStepMs);
    }
}

} // namespace

bool ReapplyColorManagement(ColorDisplay& display) {
    if (!WaitFor(display, kHdrOffMs, [](ColorState s) { return !s.hdr; })) return false;
    display.Wait(kSettleMs);
    if (const auto now = display.Read(); now.hdr || !now.managed) return false;
    display.SetManaged(false);
    WaitFor(display, kChangeMs, [](ColorState s) { return !s.managed; });
    display.Wait(kSettleMs);
    // On again whatever happened above: a late "off" must not be what stays.
    for (int i = 0; i < kTries; ++i) {
        display.SetManaged(true);
        if (WaitFor(display, kChangeMs, [](ColorState s) { return s.managed; })) return true;
    }
    return false;
}

} // namespace spikebuster::core
