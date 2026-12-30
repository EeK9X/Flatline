// "Automatically manage color for apps" (Windows 11 24H2 and later) after Windows HDR goes off (2.17). Windows can then
// show it as on without using it, so colors look wrong until it is switched off and on again. This does that.
#pragma once

namespace spikebuster::core {

struct ColorState {
    bool hdr = false;      // The display is in HDR now.
    bool managed = false;  // The setting is on.
};

// A display, or a test's stand-in.
class ColorDisplay {
public:
    virtual ~ColorDisplay() = default;
    virtual ColorState Read() = 0;
    virtual void SetManaged(bool on) = 0;   // Windows answers before the display has changed.
    virtual void Wait(int milliseconds) = 0;
};

// Call after Windows was asked to turn HDR off, for a display whose setting was on. True: it is on again. Never leaves
// the setting off while Windows still takes the change, and doesn't touch it while HDR is on or once the user turned it off.
bool ReapplyColorManagement(ColorDisplay& display);

} // namespace spikebuster::core
