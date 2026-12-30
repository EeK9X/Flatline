#include "check.h"

#include "core/color_management.h"

#include <string>

using namespace spikebuster::core;

namespace {

// A display that takes `delayMs` for each change. `changes` lists what it was asked, in order.
struct FakeDisplay : ColorDisplay {
    ColorState now{true, true};
    int hdrOffAt = 200, delayMs = 0, ignored = 0, clock = 0, changeAt = -1;
    bool next = false;
    std::string changes;
    ColorState Read() override {
        if (hdrOffAt >= 0 && clock >= hdrOffAt) now.hdr = false;
        if (changeAt >= 0 && clock >= changeAt) { now.managed = next; changeAt = -1; }
        return now;
    }
    void SetManaged(bool on) override {
        changes += Read().hdr ? 'h' : on ? '1' : '0';
        if (on && ignored > 0) { --ignored; return; }
        if (changeAt >= 0 && next == on) return;   // Already on its way.
        next = on;
        changeAt = clock + delayMs;
    }
    void Wait(int milliseconds) override { clock += milliseconds; }
};

} // namespace

TEST(ColorManagementIsSwitchedOffAndOnAfterHdr) {
    FakeDisplay display;
    CHECK(ReapplyColorManagement(display));
    CHECK(display.changes == "01");
    CHECK(display.Read().managed);
    FakeDisplay slow;
    slow.hdrOffAt = 3000;
    slow.delayMs = 1500;
    CHECK(ReapplyColorManagement(slow));
    CHECK(slow.changes == "01");
    CHECK(slow.Read().managed);
}

TEST(ColorManagementIsLeftAloneWhenOffOrInHdr) {
    FakeDisplay off;
    off.now.managed = false;
    CHECK(!ReapplyColorManagement(off));
    CHECK(off.changes.empty());
    FakeDisplay hdr;
    hdr.hdrOffAt = -1;   // Windows never turned HDR off.
    CHECK(!ReapplyColorManagement(hdr));
    CHECK(hdr.changes.empty());
}

TEST(ColorManagementIsNeverLeftOff) {
    FakeDisplay refuses;
    refuses.ignored = 2;   // Windows ignores "on" twice.
    CHECK(ReapplyColorManagement(refuses));
    CHECK(refuses.changes == "0111");
    CHECK(refuses.Read().managed);
    FakeDisplay late;
    late.delayMs = 3300;   // "Off" arrives after Flatline stopped waiting for it.
    CHECK(ReapplyColorManagement(late));
    late.Wait(10000);
    CHECK(late.Read().managed);
}
