#include "core/other_gpu.h"

#include <algorithm>
#include <cmath>
#include <iterator>

namespace spikebuster::core {

const wchar_t* VrrTabLabel(OtherVendor vendor) {
    switch (vendor) {
    case OtherVendor::Amd: return L"FreeSync";
    case OtherVendor::Intel: return L"VRR";
    default: return L"G-SYNC";
    }
}

LfcThresholds AmdDoubling(double minHz, double maxHz) {
    if (minHz <= 0 || maxHz < 2 * minHz) return {};
    const double longest = 1e6 / minHz, shortest = 1e6 / maxHz;            // Frame times, in microseconds.
    const double margin = std::min(2500.0, longest - 2 * shortest);
    const double enter = longest - margin;
    return {1e6 / (enter + margin / 2), 1e6 / (enter - margin / 2)};
}

const wchar_t* ArcSyncProfileName(int profile) {
    constexpr const wchar_t* kNames[] = {L"not read", L"Recommended", L"Excellent", L"Good", L"Compatible", L"Off", L"VESA", L"Custom"};
    return profile >= 0 && profile < static_cast<int>(std::size(kNames)) ? kNames[profile] : L"unknown";
}

std::wstring OtherGpuHint(OtherVendor vendor) {
    if (vendor == OtherVendor::Amd)
        return L"What your AMD driver does with FreeSync, the usual cause of OLED flicker.\n\n"
               L"AMD has no settings for frame doubling or smoothing, so the lists NVIDIA cards get here aren't shown.";
    return L"What your Intel driver does with variable refresh, the usual cause of OLED flicker.\n\nFlatline only reads these values.";
}

namespace {

std::wstring Range(const OtherDisplay& d) { return FormatFps(d.minHz) + L" to " + FormatFps(d.maxHz) + L" Hz"; }

}  // namespace

std::wstring OtherGpuStatus(const OtherGpu& gpu, int vrrMinHz) {
    const bool amd = gpu.vendor == OtherVendor::Amd;
    const std::wstring feature = amd ? L"FreeSync" : L"Variable refresh";
    std::wstring text = gpu.name;
    int shown = 0;
    double minHz = 0;
    for (const auto& d : gpu.displays) {
        if (!d.supported) continue;
        const std::wstring which = gpu.displays.size() > 1 ? L" on display " + std::to_wstring(&d - gpu.displays.data() + 1) : L"";
        text += L"\n\u2022 " + feature + which + (d.on ? L": on" : L": off");
        if (d.maxHz > 0) text += L", " + Range(d);
        if (!amd && d.arcProfile > 0 && d.on) text += std::wstring(L", ") + ArcSyncProfileName(d.arcProfile) + L" profile";
        if (d.on) {
            if (minHz <= 0) minHz = d.minHz;
            const auto doubling = amd ? AmdDoubling(d.minHz, d.maxHz) : LfcThresholds{};
            if (doubling.onFps > 0)
                text += L"\n\u2022 Frame doubling starts below about " + std::to_wstring(std::lround(doubling.onFps)) + L" FPS and stops above "
                      + std::to_wstring(std::lround(doubling.offFps)) + L" FPS (estimate from AMD's Linux driver)";
        }
        ++shown;
    }
    if (!shown) text += L"\n\u2022 No " + std::wstring(amd ? L"FreeSync" : L"variable refresh") + L" display found. If yours has it, turn it on in the screen's own menu.";
    if (minHz > 0 && std::abs(minHz - vrrMinHz) >= 1)
        text += L"\n\u2022 Flatline counts doubled frames from " + std::to_wstring(vrrMinHz) + L" Hz. Set " + std::to_wstring(std::lround(minHz)) + L" in Settings > Display.";
    if (amd)
        text += L"\n\nLess flicker, by hand:\n"
                L"\u2022 Keep games well above the doubling range: a steady cap helps most.\n"
                L"\u2022 One game still flickers: AMD Software > Gaming > pick the game > turn off AMD FreeSync.\n"
                L"\u2022 A cap from the driver: turn on Radeon Chill there, with both limits at the same number.";
    else
        text += L"\n\nLess flicker, by hand:\n"
                L"\u2022 Keep games well above the lowest rate of the range: a steady cap helps most.\n"
                L"\u2022 Intel Graphics Software > Display: turn variable refresh off if a game still flickers.";
    return text;
}

std::wstring OtherGpuReport(const OtherGpu& gpu) {
    if (gpu.vendor == OtherVendor::None) return {};
    const bool amd = gpu.vendor == OtherVendor::Amd;
    std::wstring text = L"Card: " + gpu.name + L"\n";
    for (size_t i = 0; i < gpu.displays.size(); ++i) {
        const auto& d = gpu.displays[i];
        text += (amd ? L"FreeSync, display " : L"Arc Sync, display ") + std::to_wstring(i + 1) + L": ";
        if (!d.supported) { text += L"not supported\n"; continue; }
        text += (d.on ? L"on, " : L"off, ") + Range(d);
        if (!amd) text += std::wstring(L", profile ") + ArcSyncProfileName(d.arcProfile);
        const auto doubling = amd ? AmdDoubling(d.minHz, d.maxHz) : LfcThresholds{};
        if (doubling.onFps > 0) text += L", doubling estimate on " + FormatFps(doubling.onFps) + L" / off " + FormatFps(doubling.offFps) + L" FPS";
        text += L"\n";
    }
    if (amd) text += L"Radeon Chill: " + (gpu.chillMax <= 0 ? std::wstring(L"not read") : (gpu.chillOn ? L"on, " : L"off, ") + std::to_wstring(gpu.chillMin) + L" to " + std::to_wstring(gpu.chillMax) + L" FPS") + L"\n";
    return text;
}

unsigned FreeSyncSwitchDelay(const std::wstring& offOn, const std::wstring& wanted) {
    if (offOn == wanted) return 0;
    return wanted.empty() ? kFreeSyncOnDelayMs : kFreeSyncOffDelayMs;
}

}  // namespace spikebuster::core
