#include "core/ingame_keys.h"

#include <algorithm>

namespace spikebuster::core {

CapChange StepCap(int currentFps, int recommendedFps, int step) {
    const int from = currentFps > 0 ? currentFps : recommendedFps > 0 ? recommendedFps : 120;
    return {LimiterMode::Manual, std::clamp(from + step, kMinCapFps, kMaxCapFps)};
}

CapChange ToggleCap(const GameRule& rule) {
    // Off from the recommended cap forgets an older number of the user's own, so
    // the cap comes back as it was: recommended.
    if (rule.mode != LimiterMode::Off) return {LimiterMode::Off, rule.mode == LimiterMode::Manual ? rule.manualFps : 0};
    return {rule.manualFps > 0 ? LimiterMode::Manual : LimiterMode::Recommended, rule.manualFps};
}

std::wstring CapShortcutText(LimiterMode mode, int fps, bool driverCap) {
    std::wstring text = mode == LimiterMode::Off || fps <= 0 ? std::wstring(L"Cap off")
                      : L"Cap " + std::to_wstring(fps) + L" fps" + (mode == LimiterMode::Recommended ? L" (recommended)" : L"");
    text += L" · saved for this game";
    if (driverCap && mode != LimiterMode::Off) text += L" · driver cap: some games need a restart";
    return text;
}

std::wstring PacingShortcutText(int pacing, bool liveLimiter) {
    std::wstring text = pacing == 1 ? L"Pacing: Low latency" : pacing == 2 ? L"Pacing: NVIDIA" : pacing == 0 ? L"Pacing: Smooth" : L"Pacing: Auto";
    text += L" · saved for this game";
    if (!liveLimiter) text += L" · used with Flatline's own limiter";
    return text;
}

int FunctionKeyNumber(const std::wstring& lowerToken) {
    if (lowerToken.size() < 2 || lowerToken.size() > 3 || lowerToken[0] != L'f') return 0;
    int number = 0;
    for (const wchar_t c : lowerToken.substr(1)) {
        if (c < L'0' || c > L'9') return 0;
        number = number * 10 + (c - L'0');
    }
    return number <= 24 ? number : 0;
}

} // namespace spikebuster::core
