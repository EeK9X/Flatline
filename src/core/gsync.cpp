#include "core/gsync.h"

#include <algorithm>
#include <cmath>

namespace spikebuster::core {

const std::array<GsyncTweak, kGsyncTweakCount>& GsyncTweaks() {
    static const std::array<GsyncTweak, kGsyncTweakCount> tweaks{{
        {GsyncTweakId::FrameDoubling, L"vrrFrameSplitBehavior", kFrameSplitDefault, L"Frame doubling",
         L"Shows frames twice at low fps. Only when needed: less flicker.",
         {{L"NVIDIA default", std::nullopt}, {L"Only when needed (less flicker)", kFrameSplitLowest}}},
        {GsyncTweakId::Smoothing, L"enableVrrFrameSmoothing", 3, L"Frame smoothing",
         L"On: less flicker. Off: lowest latency.",
         {{L"On (NVIDIA default)", std::nullopt}, {L"Off", 0u}}},
        {GsyncTweakId::SmoothingMax, L"vrrDeflickerMaxUs", 3000, L"Limit",
         L"Max frame delay. Higher: steadier, more latency.",
         {{L"3 ms (NVIDIA default)", std::nullopt}, {L"1 ms", 1000u}, {L"2 ms", 2000u}, {L"5 ms", 5000u}, {L"8 ms", 8000u}}},
        {GsyncTweakId::SmoothingStrength, L"vrrMonAdj", 50, L"Strength",
         L"How strongly uneven frames are evened.",
         {{L"50% (NVIDIA default)", std::nullopt}, {L"25%", 25u}, {L"75%", 75u}, {L"100%", 100u}}},
        {GsyncTweakId::CursorRate, L"minVrrCursorFPS", 30, L"Cursor refresh rate",
         L"Cursor redraws during stalls. Lower: less flicker, choppier cursor.",
         {{L"30 per second (NVIDIA default)", std::nullopt}, {L"10 per second", 10u}, {L"15 per second", 15u}, {L"20 per second", 20u},
          {L"60 per second", 60u}}},
    }};
    return tweaks;
}

const GsyncTweak& GsyncTweakFor(GsyncTweakId id) { return GsyncTweaks()[static_cast<size_t>(id)]; }

bool IsGsyncTweakValue(const std::wstring& valueName) {
    return std::any_of(GsyncTweaks().begin(), GsyncTweaks().end(), [&](const GsyncTweak& t) { return valueName == t.valueName; });
}

const std::vector<GsyncWatched>& GsyncWatchedValues() {
    static const std::vector<GsyncWatched> watched{
        {L"VRRAlwaysOn", 0, L"VRR stays on outside games (a common cause of desktop flicker)"},
        {L"forceVrrTearingMode", 0, L"tearing behavior overridden"},
        {L"vrrMaxRRx1k", 0, L"VRR top refresh capped"},
        {L"disableOSVRR", 0, L"Windows VRR support turned off"},
        {L"vrrSmartDetection", 0, L"smart detection, which turns G-SYNC off during stutters and loading screens: less flicker, but choppier and more lag"},
        {L"vrrDecayCoefficient", 30, L"frame-time estimate speed"},
        {L"anomalousFrametimeDetectionCooldown", 10, L"hitch filter"},
        {L"enableVrrFlipMetering", 3, L"frame-generation flip metering"},
        {L"enableVrrCursorRelease", 1, L"cursor refreshes while a game stalls"},
        {L"vrrCursorMarginUs", 1500, L"cursor refresh guard time"},
        {L"vrrDeflickerMaxPulsar", 60, L"smoothing limit on Pulsar panels"},
    };
    return watched;
}

int GsyncUpgradeSavedChoice(GsyncTweakId id, int saved, int listVersion) {
    // List 2 (1.61): Cursor refresh rate gained "10 per second" at index 1.
    if (listVersion < 2 && id == GsyncTweakId::CursorRate && saved >= 1) return saved + 1;
    return saved;
}

int GsyncChoiceFor(const GsyncTweak& tweak, const std::optional<uint32_t>& registry) {
    if (!registry) return 0;
    for (size_t i = 1; i < tweak.choices.size(); ++i)
        if (tweak.choices[i].value == registry) return static_cast<int>(i);
    // The driver default written out explicitly behaves like no value.
    if (*registry == tweak.driverDefault) return 0;
    return -1;
}

uint32_t GsyncEffective(const GsyncTweak& tweak, const std::optional<uint32_t>& registry) {
    return registry ? *registry : tweak.driverDefault;
}

int LfcChoose(double frameMs, int current, double minFrameMs, double maxFrameMs, uint32_t frameSplit) {
    if (!(frameMs > 0) || !(minFrameMs > 0) || !(maxFrameMs > minFrameMs)) return 1;
    const bool lowestFit = (frameSplit & kFrameSplitLowestBit) != 0;
    const bool sticky = (frameSplit & kFrameSplitNoStickyBit) == 0;
    const double stickiness = static_cast<double>(frameSplit & 0xFF) / 100.0;
    const double middle = (minFrameMs + maxFrameMs) / 2.0;
    double best = 0;
    int chosen = 0;
    for (int n = 1; n < 64; ++n) {
        const double part = frameMs / n;
        if (part < minFrameMs) break;       // Faster than the panel can go: higher n only gets faster.
        if (part > maxFrameMs) continue;    // Still slower than the VRR minimum.
        if (lowestFit) return n;
        double distance = std::fabs(part - middle);
        if (n == current && sticky) distance *= stickiness;
        if (!chosen || distance < best) { best = distance; chosen = n; }
    }
    if (chosen) return chosen;
    // Nothing fits (faster than the top refresh, or a window narrower than 2:1):
    // the smallest multiplier that is not slower than the VRR minimum.
    return std::max(1, static_cast<int>(std::ceil(frameMs / maxFrameMs)));
}

int LfcMultiplierAt(double fps, double maxHz, double vrrMinHz, uint32_t frameSplit) {
    if (!(fps > 0) || !(maxHz > vrrMinHz) || !(vrrMinHz > 0)) return 1;
    return LfcChoose(1000.0 / fps, 1, 1000.0 / maxHz, 1000.0 / vrrMinHz, frameSplit);
}

LfcThresholds LfcDoubling(double maxHz, double vrrMinHz, uint32_t frameSplit) {
    LfcThresholds t;
    if (!(vrrMinHz > 0) || !(maxHz > vrrMinHz * 1.05)) return t;
    const double minMs = 1000.0 / maxHz, maxMs = 1000.0 / vrrMinHz;
    constexpr double kStep = 0.01;
    // Coming down from 1x: the highest rate at which the driver no longer keeps 1x.
    for (double fps = maxHz; fps > 1.0; fps -= kStep)
        if (LfcChoose(1000.0 / fps, 1, minMs, maxMs, frameSplit) != 1) { t.onFps = fps; break; }
    // Coming up from 2x: the lowest rate at which it goes back to 1x.
    for (double fps = std::max(1.0, t.onFps); fps <= maxHz; fps += kStep)
        if (LfcChoose(1000.0 / fps, 2, minMs, maxMs, frameSplit) == 1) { t.offFps = fps; break; }
    t.onFps = std::round(t.onFps * 10.0) / 10.0;
    t.offFps = std::round(t.offFps * 10.0) / 10.0;
    return t;
}

std::wstring FormatFps(double fps) {
    const double rounded = std::round(fps * 10.0) / 10.0;
    if (std::fabs(rounded - std::round(rounded)) < 0.05) return std::to_wstring(static_cast<long long>(std::llround(rounded)));
    const long long tenths = std::llround(rounded * 10.0);
    return std::to_wstring(tenths / 10) + L"." + std::to_wstring(tenths % 10);
}

std::wstring LfcCapAdvice(double capFps, double maxHz, double vrrMinHz, uint32_t frameSplit) {
    if ((frameSplit & kFrameSplitLowestBit) || !(capFps > 0) || capFps < vrrMinHz) return {};
    const auto t = LfcDoubling(maxHz, vrrMinHz, frameSplit);
    if (!(t.onFps > 0)) return {};
    const std::wstring cap = FormatFps(capFps);
    const std::wstring doubled = FormatFps(capFps * LfcMultiplierAt(capFps, maxHz, vrrMinHz, frameSplit));
    if (capFps < t.onFps)
        return L"At " + cap + L" FPS, NVIDIA shows each frame twice, so the screen runs at " + doubled +
               L" Hz and jumps when the game dips. Fix: G-SYNC tab > Frame doubling > Only when needed.";
    if (capFps < t.offFps)
        return L"At " + cap + L" FPS, NVIDIA can switch frame doubling on and off, so the screen may jump to " + FormatFps(capFps * 2) +
               L" Hz. Fix: G-SYNC tab > Frame doubling > Only when needed.";
    return {};
}

const wchar_t* PresentMethodName(int value) {
    switch (value) {
    case static_cast<int>(PresentMethod::Native): return L"Prefer native";
    case static_cast<int>(PresentMethod::Layered): return L"Prefer layered on DXGI swapchain";
    case static_cast<int>(PresentMethod::Auto): return L"Auto";
    default: return L"Unknown";
    }
}

std::wstring PresentMethodStatus(int value) {
    if (value < 0) return L"Needs an NVIDIA driver";
    return value == static_cast<int>(PresentMethod::Layered) ? std::wstring(L"Already set to Prefer layered on DXGI swapchain, the best setting, so there's no switch") : std::wstring();   // Else the switch shows.
}

std::wstring FrameDoublingTip(double hz, double minHz, uint32_t split) {
    if (hz <= minHz * 1.05) return GsyncTweakFor(GsyncTweakId::FrameDoubling).tip;
    const auto below = [&](uint32_t value) { return FormatFps(LfcDoubling(hz, minHz, value).onFps) + L" FPS"; };
    std::wstring text = L"On your " + FormatFps(hz) + L" Hz display it starts below " + below(kFrameSplitDefault) + L" (NVIDIA default) or " + below(kFrameSplitLowest) + L" (Only when needed).";
    if (split != kFrameSplitDefault && split != kFrameSplitLowest) text += L" Now: " + below(split) + L".";   // Set by another tool.
    return text;
}

const wchar_t* PresentMethodTip() {
    return L"Vulkan/OpenGL: less latency, G-SYNC in borderless.";
}

} // namespace spikebuster::core
