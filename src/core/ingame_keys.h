// In-game shortcuts (1.81, Experimental, off by default): change the game's cap
// and pacing without leaving the game, with a message on the overlay. Pure
// rules and text; no Windows headers. Held only while a game is in front, like
// the overlay shortcut (core/shortcut_defaults.h lists the keys other tools use).
#pragma once

#include "core/limiter_store.h"

#include <string>

namespace spikebuster::core {

constexpr const wchar_t* kCapUpShortcut = L"Alt+Plus";       // The = / + key.
constexpr const wchar_t* kCapDownShortcut = L"Alt+Minus";
constexpr const wchar_t* kCapToggleShortcut = L"Alt+0";
constexpr const wchar_t* kPacingShortcut = L"Alt+P";
constexpr int kCapStepFps = 1;
constexpr int kMinCapFps = 20, kMaxCapFps = 500;   // As the Overview's cap field.

struct CapChange {
    LimiterMode mode = LimiterMode::Off;
    int manualFps = 0;
};

// One step up or down (`step` fps, negative for down) from the cap in use now
// (`currentFps`; 0 when off, then from the recommended cap, or 120 while the
// display is unknown). The result is always a cap of the user's own (Manual).
CapChange StepCap(int currentFps, int recommendedFps, int step);

// Off when a cap is on (the chosen fps is kept for later); when off, back to
// the game's own number if it has one, else the recommended cap.
CapChange ToggleCap(const GameRule& rule);

// The overlay message. `fps`: the cap now in use (0 for off). `driverCap`: the
// NVIDIA driver applies the cap, which some games read only as they start.
std::wstring CapShortcutText(LimiterMode mode, int fps, bool driverCap);

// The overlay message for the pacing shortcut (PacingPoint: 0 Smooth, 1 Low latency).
std::wstring PacingShortcutText(int pacing, bool liveLimiter);

} // namespace spikebuster::core
