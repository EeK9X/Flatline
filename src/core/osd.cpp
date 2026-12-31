#include "osd.h"

#include "frame_analysis.h"

#include <algorithm>
#include <cmath>

namespace spikebuster::core {

const wchar_t* OsdItemName(OsdItem item) {
    switch (item) {
    case OsdItem::Fps: return L"FPS";
    case OsdItem::Low1: return L"1% low";
    case OsdItem::FrameTime: return L"Frame time";
    case OsdItem::Graph: return L"Frame time graph";
    case OsdItem::Cap: return L"Frame cap";
    case OsdItem::Flatness: return L"Flatness, spikes";
    case OsdItem::Flicker: return L"Flicker, LFC";
    case OsdItem::Path: return L"Presentation path";
    case OsdItem::Display: return L"Display mode";
    case OsdItem::Present: return L"Present size";
    case OsdItem::Render: return L"Render size";
    case OsdItem::Output: return L"Output size";
    case OsdItem::Upscaler: return L"Upscaler";
    case OsdItem::Client: return L"Window size";
    case OsdItem::Game: return L"Game and mode";
    case OsdItem::Warnings: return L"Warnings";
    case OsdItem::Notices: return L"Report saved notice";
    case OsdItem::GpuUsage: return L"GPU usage";
    case OsdItem::GpuTemp: return L"GPU temperature";
    case OsdItem::GpuClock: return L"GPU clock";
    case OsdItem::GpuFan: return L"GPU fan";
    case OsdItem::GpuPower: return L"GPU power ⚠";
    case OsdItem::GpuVoltage: return L"GPU voltage ⚠";
    case OsdItem::Vram: return L"VRAM used";
    case OsdItem::MemClock: return L"Memory clock";
    case OsdItem::CpuUsage: return L"CPU usage";
    case OsdItem::CpuClock: return L"CPU clock";
    case OsdItem::Ram: return L"RAM used (system)";
    case OsdItem::Clock: return L"Time";
    case OsdItem::CpuMaxCore: return L"Max core";
    case OsdItem::CpuTemp: return L"System temp (ACPI)";
    case OsdItem::Latency: return L"Latency";
    case OsdItem::Api: return L"Graphics API";
    case OsdItem::Motion: return L"Motion clarity";
    case OsdItem::GameRam: return L"Game RAM";
    case OsdItem::RealFps: return L"Real and generated FPS";
    case OsdItem::Pacing: return L"Pacing";
    default: return L"";
    }
}

const wchar_t* OsdPresetName(OsdPreset preset) {
    switch (preset) {
    case OsdPreset::FpsOnly: return L"FPS only";
    case OsdPreset::Standard: return L"Standard";
    default: return L"Detailed";
    }
}

int OsdStyleSlot(OsdMask mask) {
    for (int i = 0; i < kOsdPresetCount; ++i)
        if (mask == OsdPresetMask(static_cast<OsdPreset>(i))) return i;
    return kOsdPresetCount;
}

OsdMask OsdPresetMask(OsdPreset preset) {
    switch (preset) {
    case OsdPreset::FpsOnly: return kOsdPresetFpsOnly;
    case OsdPreset::Standard: return kOsdPresetStandard;
    default: return kOsdPresetDetailed;
    }
}

OsdMask OsdGroupAllMask(OsdGroup group, bool motion) {
    OsdMask mask = 0;
    for (const auto item : OsdGroupItems(group, motion)) mask |= OsdBit(item);
    return group == OsdGroup::Gpu ? mask & ~kOsdRiskyItems : mask;
}

const wchar_t* OsdGroupName(OsdGroup group) {
    switch (group) {
    case OsdGroup::Frames: return L"Frames";
    case OsdGroup::Gpu: return L"GPU";
    case OsdGroup::Cpu: return L"CPU";
    case OsdGroup::Game: return L"Game and display";
    default: return L"Status and time";
    }
}

// Items in the order the overlay shows them.
std::vector<OsdItem> OsdGroupItems(OsdGroup group, bool motion) {
    switch (group) {
    case OsdGroup::Frames:
        if (!motion) return {OsdItem::Fps, OsdItem::RealFps, OsdItem::Low1, OsdItem::FrameTime, OsdItem::Latency, OsdItem::Api, OsdItem::Path, OsdItem::Cap, OsdItem::Pacing, OsdItem::Flatness, OsdItem::Flicker, OsdItem::Graph};
        return {OsdItem::Fps, OsdItem::RealFps, OsdItem::Low1, OsdItem::FrameTime, OsdItem::Latency, OsdItem::Api, OsdItem::Path, OsdItem::Cap, OsdItem::Pacing, OsdItem::Motion, OsdItem::Flatness, OsdItem::Flicker, OsdItem::Graph};
    case OsdGroup::Gpu:
        return {OsdItem::GpuUsage, OsdItem::GpuTemp, OsdItem::GpuClock, OsdItem::GpuFan, OsdItem::Vram, OsdItem::MemClock,
                OsdItem::GpuPower, OsdItem::GpuVoltage};
    case OsdGroup::Cpu:
        return {OsdItem::CpuUsage, OsdItem::CpuMaxCore, OsdItem::CpuClock, OsdItem::Ram, OsdItem::GameRam, OsdItem::CpuTemp};
    case OsdGroup::Game:
        return {OsdItem::Game, OsdItem::Display, OsdItem::Client, OsdItem::Present, OsdItem::Render, OsdItem::Output, OsdItem::Upscaler};
    default:
        return {OsdItem::Notices, OsdItem::Warnings, OsdItem::Clock};   // Overlay order.
    }
}

const wchar_t* OsdItemLabel(OsdItem item) {
    switch (item) {
    case OsdItem::Fps: return L"FPS";
    case OsdItem::Low1: return L"1% LOW";
    case OsdItem::FrameTime: return L"FRAME TIME";
    case OsdItem::Clock: return L"TIME";
    case OsdItem::Cap: return L"CAP";
    case OsdItem::Flatness: return L"FLAT";
    case OsdItem::Flicker: return L"FLICKER";
    case OsdItem::Path: return L"PATH";
    case OsdItem::Display: return L"DISPLAY";
    case OsdItem::Present: return L"PRESENT";
    case OsdItem::Render: return L"RENDER";
    case OsdItem::Output: return L"OUTPUT";
    case OsdItem::Upscaler: return L"UPSCALER";
    case OsdItem::Client: return L"WINDOW";
    case OsdItem::Game: return L"PROCESS";
    case OsdItem::Notices: return L"REPORT";
    // GPU and CPU rows sit under a GPU or CPU title, so their labels drop the prefix.
    case OsdItem::GpuUsage: case OsdItem::CpuUsage: return L"USAGE";
    case OsdItem::GpuTemp: return L"TEMP";
    case OsdItem::CpuTemp: return L"SYS TEMP";
    case OsdItem::Latency: return L"LATENCY";
    case OsdItem::GpuClock: case OsdItem::CpuClock: return L"CLOCK";
    case OsdItem::GpuFan: return L"FAN";
    case OsdItem::GpuPower: return L"POWER";
    case OsdItem::GpuVoltage: return L"VOLTAGE";
    case OsdItem::Vram: return L"VRAM";
    case OsdItem::MemClock: return L"MEM CLOCK";
    case OsdItem::CpuMaxCore: return L"MAX CORE";
    case OsdItem::Ram: return L"RAM";
    case OsdItem::GameRam: return L"GAME RAM";
    case OsdItem::Api: return L"API";
    case OsdItem::Motion: return L"MOTION";
    case OsdItem::RealFps: return L"REAL FPS";   // The second row's label is GENERATED.
    case OsdItem::Pacing: return L"PACING";
    default: return L"";
    }
}

std::vector<double> MaxPerColumn(const std::vector<GraphSample>& samples, double spanSeconds, int columns) {
    std::vector<double> out(static_cast<size_t>(std::max(0, columns)), -1.0);
    if (columns <= 0 || spanSeconds <= 0) return out;
    for (const auto& s : samples) {
        if (s.ms <= 0 || s.ageSeconds < 0 || s.ageSeconds > spanSeconds) continue;
        // Newest at the right edge.
        int column = columns - 1 - static_cast<int>(std::floor(s.ageSeconds / spanSeconds * columns));
        column = std::clamp(column, 0, columns - 1);
        auto& cell = out[static_cast<size_t>(column)];
        cell = std::max(cell, s.ms);
    }
    return out;
}

std::vector<GraphSample> StutterSamples(const std::vector<GraphSample>& samples) {
    const AnalyzerConfig config;
    std::vector<GraphSample> out;
    std::vector<double> sorted;   // The last referenceFrames frame times before the sample, in order of length.
    size_t first = 0;             // The oldest of them.
    for (size_t i = 0; i < samples.size(); ++i) {
        const double ms = samples[i].ms;
        if (ms >= config.pauseMs) {   // A pause (loading), not a stutter: start over, as the Analyzer does.
            sorted.clear();
            first = i + 1;
            continue;
        }
        const size_t n = sorted.size();
        if (n >= config.minReferenceFrames && IsSpike(ms, n % 2 ? sorted[n / 2] : 0.5 * (sorted[n / 2 - 1] + sorted[n / 2]), config)) out.push_back(samples[i]);
        if (n == config.referenceFrames) sorted.erase(std::lower_bound(sorted.begin(), sorted.end(), samples[first++].ms));
        sorted.insert(std::upper_bound(sorted.begin(), sorted.end(), ms), ms);
    }
    return out;
}

double GraphTargetMs(int capFps, double medianMs) {
    return capFps > 0 ? 1000.0 / capFps : medianMs > 0 ? medianMs : 1000.0 / 60.0;
}

double GraphTopMs(int capFps, double medianMs) {
    const double pace = std::max(GraphTargetMs(capFps, medianMs), medianMs);
    return std::max(pace * 2.0, medianMs > 0 ? SpikeLimitMs(medianMs) * 1.1 : 0.0);
}

} // namespace spikebuster::core

namespace spikebuster::core {

OsdMask OsdTieMotion(OsdMask mask) {
    constexpr OsdMask motion = OsdBit(OsdItem::Motion);
    const OsdMask rest = mask & kOsdAllItems & ~motion;
    return rest != 0 && rest != kOsdPresetFpsOnly ? rest | motion : rest;
}

OsdMask MigrateOsdMask(OsdMask mask, int version) {
    constexpr OsdMask motion = OsdBit(OsdItem::Motion);
    constexpr OsdMask standard161 = kOsdPresetStandard & ~motion;                        // Standard up to 1.61.
    constexpr OsdMask detailed121 = kOsdPresetDetailed & ~OsdBit(OsdItem::Latency) & ~motion;   // Detailed up to 1.21.
    if (version < 4) mask &= ~motion;   // No such item then.
    if (version < 2) {
        // 1.7's Standard and Detailed included the cap: keep them on their preset.
        const OsdMask cap = OsdBit(OsdItem::Cap);
        if (mask == (standard161 | cap)) return kOsdPresetStandard;
        if (mask == ((detailed121 & ~OsdBit(OsdItem::CpuMaxCore)) | cap)) return kOsdPresetDetailed;
        if (OsdShows(mask, OsdItem::CpuUsage)) mask |= OsdBit(OsdItem::CpuMaxCore);
    }
    // 1.22: Detailed gained latency; a saved Detailed stays on the preset.
    if (version < 3 && mask == detailed121) return kOsdPresetDetailed;
    // 1.63: the Motion clarity row joins every saved set but FPS only (the number alone stays alone).
    if (version < 4) return OsdTieMotion(mask);
    return mask & kOsdAllItems;
}

namespace {

std::wstring Collapse(std::wstring text) {
    std::wstring out;
    for (wchar_t ch : text) {
        if (ch == L' ' && (out.empty() || out.back() == L' ')) continue;
        out += ch;
    }
    while (!out.empty() && out.back() == L' ') out.pop_back();
    return out;
}

void Erase(std::wstring& text, const std::wstring& part) {
    for (size_t at = text.find(part); at != std::wstring::npos; at = text.find(part)) text.erase(at, part.size());
}

} // namespace

std::wstring ShortGpuName(const std::wstring& name) {
    std::wstring out = L" " + name + L" ";
    for (const auto* part : {L"(R)", L"(TM)", L"(tm)", L"NVIDIA ", L"GeForce ", L"AMD ", L"Radeon ", L"Intel ", L"Graphics "}) Erase(out, part);
    // Keep "RX 7900 XTX" readable when "Radeon" was dropped.
    return Collapse(out.substr(out.find_first_not_of(L' ') == std::wstring::npos ? out.size() : out.find_first_not_of(L' ')));
}

std::wstring ShortCpuName(const std::wstring& name) {
    std::wstring out = L" " + name + L" ";
    for (const auto* part : {L"(R)", L"(TM)", L"(tm)"}) Erase(out, part);
    // Drop the trailing "8-Core Processor", "with Radeon Graphics" and "CPU @ 3.60GHz" parts.
    for (const auto* tail : {L" with ", L" CPU @", L" @ "}) {
        const auto at = out.find(tail);
        if (at != std::wstring::npos) out.erase(at);
    }
    for (size_t at = out.find(L"-Core"); at != std::wstring::npos; at = out.find(L"-Core")) {
        size_t start = at;
        while (start > 0 && out[start - 1] >= L'0' && out[start - 1] <= L'9') --start;
        out.erase(start, at + 5 - start);
    }
    for (const auto* part : {L"AMD ", L"Intel ", L"Core ", L"Processor"}) Erase(out, part);
    // "14th Gen Intel Core i9-14900K": drop the generation prefix.
    for (size_t at = out.find(L" Gen "); at != std::wstring::npos; at = out.find(L" Gen ")) {
        size_t start = at;
        while (start > 0 && out[start - 1] != L' ') --start;
        out.erase(start, at + 5 - start);
    }
    for (int tier : {9, 7, 5, 3}) {
        const std::wstring ryzen = L"Ryzen " + std::to_wstring(tier) + L" ";
        const auto at = out.find(ryzen);
        if (at != std::wstring::npos) out.replace(at, ryzen.size(), L"R" + std::to_wstring(tier) + L" ");
    }
    Erase(out, L"Ryzen ");
    const auto first = out.find_first_not_of(L' ');
    return first == std::wstring::npos ? std::wstring() : Collapse(out.substr(first));
}

const wchar_t* OsdHwTitleName(OsdHwTitle title) {
    switch (title) {
    case OsdHwTitle::Type: return L"GPU / CPU";
    case OsdHwTitle::TypeAndModel: return L"GPU / CPU and model";
    case OsdHwTitle::Model: return L"Model only";
    default: return L"Automatic";
    }
}

std::wstring OsdHwTitleText(OsdHwTitle title, const std::wstring& type, const std::wstring& model, bool automaticShowsModel, bool automaticShowsType) {
    bool showType = true, showModel = false;
    switch (title) {
    case OsdHwTitle::Type: break;
    case OsdHwTitle::TypeAndModel: showModel = true; break;
    case OsdHwTitle::Model: showType = false; showModel = true; break;
    default: showType = automaticShowsType || !automaticShowsModel; showModel = automaticShowsModel; break;
    }
    if (model.empty()) return type;   // Unknown model: the type, whatever the choice.
    if (showType && showModel) return type + L" \u00B7 " + model;
    return showModel ? model : type;
}

HwVendor HwVendorOf(const std::wstring& name) {
    std::wstring lower;
    for (wchar_t ch : name) lower += static_cast<wchar_t>(ch >= L'A' && ch <= L'Z' ? ch - L'A' + L'a' : ch);
    auto has = [&](const wchar_t* part) { return lower.find(part) != std::wstring::npos; };
    if (has(L"nvidia") || has(L"geforce") || has(L"quadro") || has(L"rtx ") || has(L"gtx ")) return HwVendor::Nvidia;
    if (has(L"amd") || has(L"radeon") || has(L"ryzen") || has(L"threadripper") || has(L"athlon")) return HwVendor::Amd;
    if (has(L"intel") || has(L"core(tm)") || has(L"arc ") || has(L"xeon")) return HwVendor::Intel;
    return HwVendor::Unknown;
}

uint32_t HwVendorColor(HwVendor vendor) {
    switch (vendor) {
    case HwVendor::Nvidia: return 0x76B900u;   // NVIDIA green.
    case HwVendor::Amd: return 0xF0464Bu;      // AMD red, lifted a little to read on dark cards.
    case HwVendor::Intel: return 0x3D9BFFu;    // Intel blue, lifted from 0x0071C5 for the same reason.
    default: return 0;
    }
}

// "4,3,1,2,0" -> that order, if it names every group once; otherwise the default.
std::array<OsdGroup, kOsdGroupCount> ParseOsdGroupOrder(const std::wstring& text) {
    std::array<OsdGroup, kOsdGroupCount> order = kOsdDefaultGroupOrder;
    std::array<bool, kOsdGroupCount> seen{};
    size_t count = 0, start = 0;
    while (start <= text.size() && count < kOsdGroupCount) {
        const size_t comma = text.find(L',', start);
        const std::wstring part = text.substr(start, comma == std::wstring::npos ? std::wstring::npos : comma - start);
        if (part.size() != 1 || part[0] < L'0' || part[0] >= L'0' + kOsdGroupCount) return kOsdDefaultGroupOrder;
        const int g = part[0] - L'0';
        if (seen[static_cast<size_t>(g)]) return kOsdDefaultGroupOrder;
        seen[static_cast<size_t>(g)] = true;
        order[count++] = static_cast<OsdGroup>(g);
        if (comma == std::wstring::npos) break;
        start = comma + 1;
    }
    return count == kOsdGroupCount ? order : kOsdDefaultGroupOrder;
}

std::wstring FormatOsdGroupOrder(const std::array<OsdGroup, kOsdGroupCount>& order) {
    std::wstring text;
    for (size_t i = 0; i < order.size(); ++i) {
        if (i) text += L',';
        text += static_cast<wchar_t>(L'0' + static_cast<int>(order[i]));
    }
    return text;
}

// --- 1.15 ---

const wchar_t* OsdThemeName(OsdTheme theme) {
    switch (theme) {
    case OsdTheme::Flatline: return L"Flatline";
    case OsdTheme::GeForce: return L"Green";
    case OsdTheme::Radeon: return L"Red";
    case OsdTheme::Ice: return L"Ice";
    case OsdTheme::Mono: return L"Mono";
    case OsdTheme::OledBlack: return L"OLED black";
    }
    return L"Flatline";
}

uint32_t OsdThemeAccent(OsdTheme theme) {
    switch (theme) {
    case OsdTheme::Flatline: return 0x4AA6FFu;   // The graph line's blue.
    case OsdTheme::GeForce: return 0x76B900u;
    case OsdTheme::Radeon: return 0xF0505Au;
    case OsdTheme::Ice: return 0x5EEAD4u;
    case OsdTheme::Mono: return 0xC8CED7u;
    case OsdTheme::OledBlack: return 0x4AA6FFu;
    }
    return 0x4AA6FFu;
}

uint32_t BlendRgb(uint32_t base, uint32_t accent, int percent) {
    percent = std::clamp(percent, 0, 100);
    uint32_t out = 0;
    for (int shift = 0; shift <= 16; shift += 8) {
        const int b = static_cast<int>((base >> shift) & 0xFFu), a = static_cast<int>((accent >> shift) & 0xFFu);
        out |= static_cast<uint32_t>((b * (100 - percent) + a * percent + 50) / 100) << shift;
    }
    return out;
}

int OsdRateTicks(int rateIndex) {
    static constexpr int ticks[kOsdRateCount] = {1, 2, 5, 10};
    return ticks[std::clamp(rateIndex, 0, kOsdRateCount - 1)];
}

const wchar_t* OsdRateName(int rateIndex) {
    static const wchar_t* const names[kOsdRateCount] = {L"10/s", L"5/s", L"2/s", L"1/s"};
    return names[std::clamp(rateIndex, 0, kOsdRateCount - 1)];
}

PixelOffset PixelOrbitOffset(int intervalSeconds, int radius, uint64_t timeMs) {
    const int side = std::clamp(radius, 1, 32) + 1;
    const uint64_t interval = static_cast<uint64_t>(std::clamp(intervalSeconds, 10, 3600)) * 1000u;
    const uint64_t step = timeMs / interval;
    const int index = static_cast<int>(step % static_cast<uint64_t>(side * side));
    const int row = index / side;
    int column = index % side;
    if (row % 2 == 1) column = side - 1 - column;   // Every other row runs back: steps stay one pixel apart.
    return {column, row};
}

} // namespace spikebuster::core
