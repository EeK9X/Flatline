// Flatline core: working with a display's own strobing (1.99).
//
// Some displays shorten the time each picture is lit by themselves: a backlight that
// flashes once per refresh (ULMB, ULMB 2, ELMB, DyAc, PureXP), once per frame of the
// game at a variable rate (G-SYNC Pulsar), or black frames in a TV or an OLED monitor.
// Movement is only sharp then if every flash shows a picture of its own; the same
// picture flashed twice is seen twice, side by side. So:
//
//   Fixed rate   Flatline hands the display a new picture for every refresh, moved on
//                to it (Steady motion), whatever the game's own frame rate is.
//   Pulsar       the display follows the game's frames, so Flatline shows nothing of
//                its own; it says when the game leaves the range Pulsar works in.
//
// No interface tells a PC if a display strobes right now (NVAPI, DDC/CI and the EDID
// don't), so the user picks the kind and a test picture proves it. docs/MOTION_CLARITY.md
// has the sources. No Windows headers.
#pragma once

#include <string>
#include <vector>

#include "core/pacer_protocol.h"

namespace spikebuster::core {

enum class DisplayStrobeKind { None = 0, Backlight = 1, Pulsar = 2, BlackFrames = 3 };

// What the test proved for one display: `hz` is the refresh rate it ran at.
struct DisplayStrobe {
    DisplayStrobeKind kind = DisplayStrobeKind::None;
    int hz = 0;
};

// The setting: "GSM5B09:1:120, AUS27F1:2:360" (the display's model code, kind, refresh rate).
DisplayStrobe DisplayStrobeFor(const std::wstring& saved, const std::wstring& model);
std::wstring WithDisplayStrobe(const std::wstring& saved, const std::wstring& model, const DisplayStrobe& strobe);
// "MONITOR\GSM5B09\{4d36e96e-...}\0001", as Windows names a display, to "GSM5B09". Empty when it isn't one.
std::wstring DisplayModelCode(const std::wstring& deviceId);

// What FlatlinePacer.dll runs in a game with MotionMode::Display.
constexpr MotionMode DisplayStrobePresents(DisplayStrobeKind kind) {
    return kind == DisplayStrobeKind::Backlight || kind == DisplayStrobeKind::BlackFrames ? MotionMode::Steady : MotionMode::Off;
}

// Pulsar turns itself off below this frame rate. The monitor's menu can lower it to 75.
constexpr int kPulsarLowFps = 90;
// Up to here a game is taken for one locked to 60 fps, which Pulsar monitors can flash for at a fixed 60 Hz instead
// (ULMB2 60 Hz, since firmware 1.1.4: NVIDIA support answer 5803).
constexpr double kUlmb60Fps = 62;

// A display's own black frames leave each picture lit for about half the time (as the reviews measured);
// without them a picture is lit for one whole refresh, at up to `topHz`. True when Steady motion at `topHz` smears no more than they do at `flashHz`.
constexpr bool SteadyAsSharpAsBlackFrames(double flashHz, double topHz) { return flashHz > 0 && topHz >= 2 * flashHz * 0.98; }

// The test picture: thin lines moving evenly. The upper row moves on every refresh, the lower one on every
// second. A display that flashes shows each lower line twice, side by side; one that doesn't smears it into a wide one.
struct StrobeTestShape { int step = 0, line = 0, spacing = 0; };   // Pixels: moved per refresh, a line's width, from line to line.
StrobeTestShape StrobeTestFor(int width, double hz);
constexpr long long StrobeTestAt(const StrobeTestShape& shape, bool lower, long long refresh) { return (lower ? refresh / 2 * 2 : refresh) * shape.step; }

const wchar_t* DisplayStrobeName(DisplayStrobeKind kind);
// What to switch on before the test, and what to know. `hz` now, `topHz` the most this display offers.
std::wstring DisplayStrobeSetupText(DisplayStrobeKind kind, double hz, double topHz);
// The Motion tab's line about this display.
std::wstring DisplayStrobeLine(const DisplayStrobe& strobe);
// Empty, or that the display no longer runs at the rate it was tested at.
std::wstring DisplayStrobeRateNote(const DisplayStrobe& strobe, double hz);
// The mode's status with Pulsar. `fps`: the game's now, 0 when not known yet.
std::wstring PulsarStatusText(double fps, double hz);
// Pulsar needs G-SYNC in the game. `fixed`: it is off there (fixed refresh in the game's NVIDIA profile).
std::wstring PulsarDriverText(bool nvidia, bool fixed);

} // namespace spikebuster::core
