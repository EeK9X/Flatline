#include "upscaler.h"

#include <cwchar>
#include <utility>

#include "game_filter.h"
#include "limiter_store.h"   // LowerName

namespace spikebuster::core {
namespace {

std::wstring FileName(const std::wstring& path) {
    const auto slash = path.find_last_of(L"\\/");
    return LowerName(slash == std::wstring::npos ? path : path.substr(slash + 1));
}

bool Starts(const std::wstring& text, const wchar_t* prefix) { return text.rfind(prefix, 0) == 0; }

} // namespace

DriverDlss DriverDlssFeature(const std::wstring& path) {
    const auto lower = LowerName(path);
    auto has = [&](const std::wstring& part) { return lower.find(part) != std::wstring::npos; };
    // Either slash; the feature folder is followed by a slash, so "dlss" never matches "dlssd".
    for (const wchar_t* sep : {L"\\", L"/"}) {
        const std::wstring base = std::wstring(L"ngx") + sep + L"models" + sep;
        if (has(base + L"dlssd" + sep)) return DriverDlss::RayReconstruction;
        if (has(base + L"dlssg" + sep)) return DriverDlss::FrameGeneration;
        if (has(base + L"dlss" + sep)) return DriverDlss::SuperResolution;
    }
    return DriverDlss::None;
}

unsigned DriverDlssFolderNumber(const std::wstring& folderName) {
    if (folderName.empty() || folderName.size() > 9) return 0;
    unsigned value = 0;
    for (wchar_t c : folderName) {
        if (c < L'0' || c > L'9') return 0;
        value = value * 10 + static_cast<unsigned>(c - L'0');
    }
    return value;
}

std::wstring DriverDlssFolderVersion(const std::wstring& path) {
    const auto lower = LowerName(path);
    for (const wchar_t* marker : {L"\\versions\\", L"/versions/"}) {
        const auto at = lower.find(marker);
        if (at == std::wstring::npos) continue;
        const auto start = at + std::wcslen(marker);
        const auto end = lower.find_first_of(L"\\/", start);
        const unsigned n = DriverDlssFolderNumber(lower.substr(start, end == std::wstring::npos ? std::wstring::npos : end - start));
        if (!n || (n >> 16) == 0) return {};
        return std::to_wstring(n >> 16) + L"." + std::to_wstring((n >> 8) & 0xFF) + L"." + std::to_wstring(n & 0xFF);
    }
    return {};
}

UpscalerModules DetectUpscaler(const std::vector<std::wstring>& modules) {
    UpscalerModules dlss, xess, fsr;
    for (const auto& path : modules) {
        const auto name = FileName(path);
        const auto driver = DriverDlssFeature(path);
        if (driver == DriverDlss::SuperResolution) { dlss.name = L"DLSS"; dlss.superResolution = true; dlss.driverModulePath = path; continue; }
        if (driver == DriverDlss::RayReconstruction) { dlss.rayReconstruction = true; continue; }
        if (driver == DriverDlss::FrameGeneration) { dlss.frameGeneration = true; continue; }
        if (name == L"nvngx_dlss.dll") { dlss.name = L"DLSS"; dlss.superResolution = true; dlss.modulePath = path; }
        else if (name == L"nvngx_dlssg.dll") dlss.frameGeneration = true;
        else if (name == L"nvngx_dlssd.dll") { dlss.rayReconstruction = true; if (dlss.modulePath.empty()) dlss.modulePath = path; }
        else if (Starts(name, L"libxess")) { xess.name = L"XeSS"; if (xess.modulePath.empty()) xess.modulePath = path; }
        else if (Starts(name, L"amd_fidelityfx") || Starts(name, L"ffx_fsr")) {
            fsr.name = L"FSR";
            if (fsr.modulePath.empty()) fsr.modulePath = path;
            if (name.find(L"framegeneration") != std::wstring::npos) fsr.frameGeneration = true;
        }
    }
    if (dlss.name.empty() && dlss.rayReconstruction) dlss.name = L"DLSS";
    if (!dlss.name.empty()) return dlss;
    if (!xess.name.empty()) return xess;
    if (!fsr.name.empty()) return fsr;
    UpscalerModules none;
    none.frameGeneration = dlss.frameGeneration;
    return none;
}

std::wstring UpscalerQualityName(int quality, bool dlss) {
    switch (quality) {
    case 1: return dlss ? L"DLAA" : L"Native AA";
    case 2: return L"Ultra quality+";
    case 3: return L"Ultra quality";
    case 4: return L"Quality";
    case 5: return L"Balanced";
    case 6: return L"Performance";
    case 7: return L"Ultra perf";
    default: return {};
    }
}

std::wstring DlssPresetName(int preset) {
    if (preset == 0 || preset == 0xFFFFFE) return L"Default";
    if (preset == 0xFFFFFF) return L"Latest";
    if (preset >= 1 && preset <= 26) return std::wstring(1, static_cast<wchar_t>(L'A' + preset - 1));
    return {};
}

int DlssEffectivePreset(const DlssPresetSource& source) {
    if (source.applied > 0) return source.applied;
    if (source.forced > 0 && source.forced != 0xFFFFFE) return source.forced;
    if (source.game >= 0) return source.game;
    if (source.forced == 0xFFFFFE) return source.forced;
    return -1;
}

std::wstring DlssPresetSummary(const DlssPresetSource& sr, const DlssPresetSource& rr, const DlssPresetSource& fg) {
    const std::pair<const wchar_t*, const DlssPresetSource*> parts[] = {{L"SR", &sr}, {L"RR", &rr}, {L"FG", &fg}};
    int used = 0;
    bool known = false;
    for (const auto& [label, source] : parts) {
        if (!source->used) continue;
        ++used;
        if (!DlssPresetName(DlssEffectivePreset(*source)).empty()) known = true;
    }
    if (!used || !known) return {};
    if (used == 1 && sr.used) return DlssPresetName(DlssEffectivePreset(sr));
    std::wstring out;
    for (const auto& [label, source] : parts) {
        if (!source->used) continue;
        auto name = DlssPresetName(DlssEffectivePreset(*source));
        if (name.empty()) name = L"\u2014";
        if (!out.empty()) out += L" \u00B7 ";
        out += std::wstring(label) + L"\u00A0" + name;   // Never wrap between a part and its preset.
    }
    return out;
}

std::wstring UpscalerDetail(const std::wstring& quality, const std::wstring& preset, const std::wstring& extras) {
    std::wstring out;
    for (const auto* part : {&quality, &preset, &extras}) {
        if (part->empty()) continue;
        if (!out.empty()) out += L" \u00B7 ";
        out += *part;
    }
    return out;
}

} // namespace spikebuster::core
