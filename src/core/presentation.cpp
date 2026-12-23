#include "presentation.h"

#include "text.h"

#include <algorithm>
#include <climits>
#include <cstdint>
#include <sstream>

namespace spikebuster::core {
namespace {

bool Has(const std::wstring& haystack, const wchar_t* needle) {
    return haystack.find(needle) != std::wstring::npos;
}

bool IsHcif(const std::wstring& lower) {
    return Has(lower, L"hardware composed") && Has(lower, L"independent flip");
}

} // namespace

PresentationGrade GradePresentation(const std::wstring& model, bool likelyExclusive) {
    const auto lower = Lower(model);
    if (lower.empty()) return PresentationGrade::Unavailable;
    if (IsHcif(lower)) return PresentationGrade::Best;
    if (Has(lower, L"independent flip")) return PresentationGrade::Best;
    if (Has(lower, L"legacy flip")) return likelyExclusive ? PresentationGrade::Best : PresentationGrade::Good;
    if (Has(lower, L"composed: flip") || lower == L"composed flip" || Has(lower, L"legacy copy")) return PresentationGrade::Good;
    if (Has(lower, L"copy with") || Has(lower, L"gdi")) return PresentationGrade::Poor;
    return PresentationGrade::Unavailable;
}

const wchar_t* PresentationGradeName(PresentationGrade grade) {
    switch (grade) {
    case PresentationGrade::Best: return L"BEST";
    case PresentationGrade::Good: return L"GOOD";
    case PresentationGrade::Poor: return L"POOR";
    default: return L"UNAVAILABLE";
    }
}

std::wstring ShortPresentationModel(const std::wstring& model) {
    const auto lower = Lower(model);
    if (IsHcif(lower)) return L"HCIF";
    if (Has(lower, L"independent flip")) return L"Independent Flip";
    if (Has(lower, L"legacy flip")) return L"Legacy Flip";
    if (Has(lower, L"composed") && Has(lower, L"flip")) return L"Composed Flip";
    if (Has(lower, L"legacy copy")) return L"Legacy Copy";
    if (Has(lower, L"gdi") || Has(lower, L"copy with")) return L"GDI Copy";
    return model.empty() ? L"Unknown model" : model;
}

int PresentationReferenceIndex(const std::wstring& model) {
    const auto lower = Lower(model);
    if (IsHcif(lower)) return 1;
    if (Has(lower, L"independent flip")) return 0;
    if (Has(lower, L"legacy flip")) return 2;
    if (Has(lower, L"composed") && Has(lower, L"flip")) return 3;
    if (Has(lower, L"legacy copy")) return 4;
    if (Has(lower, L"gdi") || Has(lower, L"copy with")) return 5;
    return -1;
}

std::wstring PresentationContextShort(const std::wstring& model, bool likelyExclusive) {
    const auto lower = Lower(model);
    if (IsHcif(lower)) return L"hardware overlay plane";
    if (Has(lower, L"independent flip")) return L"direct flip";
    if (Has(lower, L"legacy flip")) return likelyExclusive ? L"likely FSE" : L"FSE unconfirmed";
    if (Has(lower, L"composed") && Has(lower, L"flip")) return L"DWM composed";
    if (Has(lower, L"legacy copy")) return L"front-buffer copy";
    if (Has(lower, L"gdi") || Has(lower, L"copy with")) return L"legacy copy";
    return L"";
}

std::wstring PresentationModelDisplay(const std::wstring& model, bool likelyExclusive) {
    if (model.empty()) return L"Unavailable";
    std::wstring value = model;
    if (Has(Lower(model), L"legacy flip")) {
        value += likelyExclusive
            ? L" — likely exclusive fullscreen confirmed"
            : L" — exclusive fullscreen not confirmed";
    }
    return value;
}

std::wstring PresentationHeading(const PresentationInfo& info) {
    const auto grade = GradePresentation(info.presentationModel, info.likelyExclusive);
    if (grade == PresentationGrade::Unavailable) return L"WAITING FOR PRESENTATION TELEMETRY";
    std::wstring heading = PresentationGradeName(grade);
    heading += L" — ";
    heading += ShortPresentationModel(info.presentationModel);
    const auto context = PresentationContextShort(info.presentationModel, info.likelyExclusive);
    if (!context.empty()) { heading += L" · "; heading += context; }
    return heading;
}

std::wstring MpoOffSetting(std::optional<uint32_t> disableOverlays, std::optional<uint32_t> overlayTestMode) {
    const bool overlays = disableOverlays.value_or(0) != 0, testMode = overlayTestMode.value_or(0) == 5;
    if (overlays && testMode) return L"DisableOverlays and OverlayTestMode";
    return overlays ? L"DisableOverlays" : testMode ? L"OverlayTestMode" : L"";
}

std::wstring MpoPolicyText(const std::wstring& offSetting, bool mpoActive) {
    if (offSetting.empty()) return L"Driver controlled";
    return mpoActive ? L"On (Windows ignores " + offSetting + L")" : L"Off in the registry (" + offSetting + L")";
}

// One more step for a composed path: the registry setting that turns MPO off, and where it is.
static std::wstring MpoOffAdvice(const std::wstring& offSetting) {
    if (offSetting.empty()) return {};
    std::wstring text = L"\n\u2022 MPO, another way to skip the copy, is turned off in the registry. A guide or tool may have set that to stop flicker. "
                        L"If you don't need it, delete it in Registry Editor and restart the PC:";
    if (Has(offSetting, L"DisableOverlays")) text += L"\nDisableOverlays in HKLM > SYSTEM > CurrentControlSet > Control > GraphicsDrivers";
    if (Has(offSetting, L"OverlayTestMode")) text += L"\nOverlayTestMode in HKLM > SOFTWARE > Microsoft > Windows > Dwm";
    return text;
}

std::wstring PresentationSummary(const PresentationInfo& info) {
    if (!info.valid) return L"Start a game to see how its frames reach the screen.";
    if (info.presentationModel.empty()) return L"Game found. Waiting for Windows to report how it shows frames.";
    const auto lower = Lower(info.presentationModel);
    if (IsHcif(lower))
        return L"Best path: frames go straight to a hardware overlay plane (MPO), with no extra copy.";
    if (Has(lower, L"independent flip"))
        return L"Best path for windowed and borderless games: frames go straight to the screen, with no extra copy. MPO isn't needed.";
    if (Has(lower, L"legacy flip")) {
        if (info.likelyExclusive)
            return L"Best path: the game looks like exclusive fullscreen, so frames go straight to the screen.";
        return L"Graded GOOD, not BEST: Legacy Flip is only the best path in exclusive fullscreen, and Flatline can't confirm that here.";
    }
    if (Has(lower, L"composed") && Has(lower, L"flip"))
        return std::wstring(L"Works, but Windows (DWM) copies each frame into the desktop first. That adds a little GPU work and up to one frame of delay.\n\n"
               L"Independent Flip skips that copy. To get it:\n"
               L"\u2022 Play fullscreen or borderless at your screen's native resolution\n"
               L"\u2022 Keep other windows and pop-ups (Discord, Steam, Game Bar, notifications) off the game\n"
               L"\u2022 DirectX 10 and 11 games: Windows Settings > System > Display > Graphics > turn on Optimizations for windowed games") +
               MpoOffAdvice(info.mpoOffSetting);
    if (Has(lower, L"legacy copy"))
        return L"Works, but each frame is copied through an old, slower path. A flip path is better. To get one:\n"
               L"\u2022 Play fullscreen or borderless\n"
               L"\u2022 DirectX 10 and 11 games: Windows Settings > System > Display > Graphics > turn on Optimizations for windowed games";
    if (Has(lower, L"gdi") || Has(lower, L"copy with"))
        return L"GDI copy: the slowest way to show frames. To fix it:\n"
               L"\u2022 Play fullscreen or borderless\n"
               L"\u2022 Windows Settings > System > Display > Graphics > turn on Optimizations for windowed games";
    return L"Windows reported a path Flatline can't grade yet.";
}

namespace {
std::wstring BaseName(const std::wstring& path) {
    const size_t slash = path.find_last_of(L"\\/");
    return Lower(slash == std::wstring::npos ? path : path.substr(slash + 1));
}

bool HasModule(const std::vector<std::wstring>& modules, const wchar_t* name) {
    for (const auto& path : modules) if (BaseName(path) == name) return true;
    return false;
}

bool StartsWith(const std::wstring& text, const wchar_t* prefix) { return text.rfind(prefix, 0) == 0; }

// Drivers load only while their API is in use (the Vulkan loader frees them with the
// last VkInstance; OpenGL loads them with the first pixel format), so they tell an
// API in use from one merely linked. NVIDIA's nvoglv serves both Vulkan and OpenGL.
bool IsVulkanDriver(const std::wstring& base) {
    return StartsWith(base, L"nvoglv") || StartsWith(base, L"amdvlk") || StartsWith(base, L"igvk") || StartsWith(base, L"vulkan_");
}
bool IsOpenGlDriver(const std::wstring& base) {
    return StartsWith(base, L"nvoglv") || StartsWith(base, L"atio6axx") || StartsWith(base, L"atioglxx") || StartsWith(base, L"amdogl") ||
           (StartsWith(base, L"ig") && base.find(L"icd") != std::wstring::npos);
}

// A DirectX DLL from outside Windows' folder: a wrapper such as DXVK (DirectX on
// Vulkan), d3d8to9 or dgVoodoo2. Returns the DirectX version it stands in for.
const wchar_t* WrappedDirectX(const std::vector<std::wstring>& modules, const std::wstring& windowsDir) {
    const auto windows = Lower(windowsDir);
    const wchar_t* found = nullptr;
    int rank = 0;
    for (const auto& path : modules) {
        const size_t slash = path.find_last_of(L"\\/");
        if (slash == std::wstring::npos) continue;   // No folder: can't tell where it came from.
        const auto lower = Lower(path);
        if (windows.empty() ? lower.find(L"\\windows\\") != std::wstring::npos : StartsWith(lower, windows.c_str())) continue;
        const auto base = BaseName(path);
        struct Wrap { const wchar_t* dll; const wchar_t* label; int rank; };
        static const Wrap kWraps[] = {{L"d3d8.dll", L"DX8", 5}, {L"ddraw.dll", L"DX7", 4}, {L"d3d9.dll", L"DX9", 3},
                                      {L"d3d10core.dll", L"DX10", 2}, {L"d3d11.dll", L"DX11", 1}, {L"dxgi.dll", L"DX11", 1}};
        for (const auto& wrap : kWraps)
            if (base == wrap.dll && wrap.rank > rank) { found = wrap.label; rank = wrap.rank; }   // Oldest wins: d3d8 wraps onto d3d9.
    }
    return found;
}

const wchar_t* PresentApiLabel(uint32_t api, bool d3d8) {
    switch (api) {
    case 9: return d3d8 ? L"DX8" : L"DX9";
    case 10: return L"DX10";
    case 11: return L"DX11";
    case 12: return L"DX12";
    case 20: return L"Vulkan";
    case 30: return L"OpenGL";
    default: return nullptr;
    }
}
} // namespace

std::wstring GraphicsApiLabel(const std::vector<std::wstring>& modules, const std::wstring& runtime, uint32_t presentApi,
                              const std::wstring& windowsDir) {
    const auto has = [&](const wchar_t* name) { return HasModule(modules, name); };
    bool vulkanDriver = false, openGlDriver = false;
    for (const auto& path : modules) {
        const auto base = BaseName(path);
        vulkanDriver = vulkanDriver || IsVulkanDriver(base);
        openGlDriver = openGlDriver || IsOpenGlDriver(base);
    }
    const bool vulkan = has(L"vulkan-1.dll") && vulkanDriver;
    const bool openGl = has(L"opengl32.dll") && openGlDriver;
    const wchar_t* wrapped = WrappedDirectX(modules, windowsDir);
    // A DirectX game on DXVK presents with Vulkan underneath: "DX11 (DXVK)".
    const auto translated = [&](const wchar_t* api) {
        std::wstring label = api;
        if (wrapped && vulkan && label == wrapped) label += L" (DXVK)";
        return label;
    };

    // Seen from inside the game (Flatline's limiter DLL): exact.
    if (const wchar_t* exact = PresentApiLabel(presentApi, has(L"d3d8.dll"))) {
        std::wstring label = exact;
        if (label == L"DX9" && wrapped && std::wstring(wrapped) == L"DX8") label = L"DX8";
        return translated(label.c_str());
    }

    // From outside: the DLLs loaded and PresentMon's runtime. NVIDIA's driver shows
    // Vulkan and OpenGL games through a DXGI swap chain ("Layered on DXGI swapchain"),
    // which loads Direct3D 12 and makes PresentMon say DXGI, so a Vulkan or OpenGL
    // driver in use outranks the DirectX DLLs.
    const auto rt = Lower(runtime);
    if (wrapped && (vulkan || (has(L"vulkan-1.dll") && rt != L"dxgi" && rt != L"direct3d 9" && rt != L"d3d9" && !rt.empty())))
        return std::wstring(wrapped) + L" (DXVK)";
    if (rt == L"direct3d 9" || rt == L"d3d9") return has(L"d3d8.dll") ? L"DX8" : L"DX9";
    const bool dxgi = rt == L"dxgi";
    if (!dxgi && !rt.empty()) {
        // Presented without DXGI or Direct3D 9: Vulkan or OpenGL.
        if (has(L"vulkan-1.dll") && (vulkan || !openGl)) return L"Vulkan";
        if (has(L"opengl32.dll")) return L"OpenGL";
    }
    if (vulkan) return L"Vulkan";
    if (openGl) return L"OpenGL";
    if (wrapped) return wrapped;   // dgVoodoo2 or d3d8to9 on Windows' Direct3D.
    if (has(L"d3d12core.dll")) return L"DX12";   // Loaded with a Direct3D 12 device, not just d3d12.dll being linked.
    if (has(L"d3d11.dll") && !has(L"d3d12.dll")) return L"DX11";
    if (has(L"d3d12.dll")) return L"DX12";
    if (has(L"d3d11.dll")) return L"DX11";
    if (has(L"d3d10_1.dll") || has(L"d3d10.dll")) return L"DX10";
    if (has(L"vulkan-1.dll")) return L"Vulkan";
    if (has(L"opengl32.dll")) return L"OpenGL";
    if (has(L"d3d9.dll")) return L"DX9";
    if (has(L"d3d8.dll")) return L"DX8";
    return dxgi ? L"DXGI" : L"";
}

std::wstring PresentationPathText(const PresentationInfo& info) {
    const auto grade = GradePresentation(info.presentationModel, info.likelyExclusive);
    std::wstringstream out;
    out << L"PATH     " << PresentationGradeName(grade);
    if (!info.presentationModel.empty()) out << L" — " << ShortPresentationModel(info.presentationModel);
    else out << L" — awaiting presentation model";
    const auto context = PresentationContextShort(info.presentationModel, info.likelyExclusive);
    if (!context.empty()) out << L" · " << context;
    out << L" · MPO " << (info.mpoReported ? (info.mpoActive ? L"ON" : L"OFF") : L"?");
    if (!info.mpoOffSetting.empty()) out << L" · MPO POLICY OFF";
    if (!info.presentRuntime.empty()) out << L" · " << info.presentRuntime;
    out << L" · " << info.collector;
    return out.str();
}

int MulDivRound(int number, int numerator, int denominator) {
    if (denominator == 0) return -1;
    const int64_t product = static_cast<int64_t>(number) * numerator;
    const bool negative = (product < 0) != (denominator < 0);
    const uint64_t absProduct = product < 0 ? static_cast<uint64_t>(-product) : static_cast<uint64_t>(product);
    const uint64_t absDenominator = denominator < 0 ? static_cast<uint64_t>(-static_cast<int64_t>(denominator)) : static_cast<uint64_t>(denominator);
    const uint64_t magnitude = (absProduct + absDenominator / 2) / absDenominator;
    if (magnitude > static_cast<uint64_t>(INT_MAX)) return -1;
    const int value = static_cast<int>(magnitude);
    return negative ? -value : value;
}

int DeriveScaledDimension(int presentDimension, int scalePercent) {
    return std::max(1, MulDivRound(presentDimension, scalePercent, 100));
}

} // namespace spikebuster::core
