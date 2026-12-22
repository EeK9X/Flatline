// SpikeBuster core: presentation-path grading and text formatting.
// Pure logic moved out of the Win32 UI so it can be unit tested. Behavior is
// unchanged from ResID 0.12.0 buildfix1.
#pragma once

#include <cstdint>

#include <optional>
#include <string>
#include <vector>

namespace spikebuster::core {

enum class PresentationGrade { Best, Good, Poor, Unavailable };

// What the formatting functions need to know about the current game.
struct PresentationInfo {
    bool valid = false;               // A game is being tracked.
    std::wstring presentationModel;   // e.g. "Hardware: Independent Flip"
    bool likelyExclusive = false;     // Window classified as likely exclusive fullscreen.
    bool mpoReported = false;
    bool mpoActive = false;
    std::wstring mpoOffSetting;       // Registry setting that turns MPO off (MpoOffSetting); empty: none.
    std::wstring presentRuntime;      // e.g. "DXGI"
    std::wstring collector;           // Short collector state, e.g. "ETW"
};

PresentationGrade GradePresentation(const std::wstring& model, bool likelyExclusive);
const wchar_t* PresentationGradeName(PresentationGrade grade);
std::wstring ShortPresentationModel(const std::wstring& model);

// Row of the presentation reference table that matches the model, or -1.
int PresentationReferenceIndex(const std::wstring& model);

// Short context shown after the grade, e.g. "direct flip". Empty when unknown.
std::wstring PresentationContextShort(const std::wstring& model, bool likelyExclusive);

std::wstring PresentationModelDisplay(const std::wstring& model, bool likelyExclusive);
std::wstring PresentationHeading(const PresentationInfo& info);
std::wstring PresentationSummary(const PresentationInfo& info);

// The game's graphics API for the overlay, like RTSS shows it: "DX12", "DX11", "DX10",
// "DX9", "DX8", "Vulkan" or "OpenGL", plus " (DXVK)" for DirectX translated to Vulkan.
// presentApi is what Flatline's limiter DLL saw the game present with (PacerBlock::
// presentApi; 0 when it isn't in the game), and is exact. Otherwise from the DLLs
// loaded in the game (full paths or file names) and PresentMon's runtime ("DXGI",
// "Direct3D 9", anything else for Vulkan and OpenGL; empty when not known yet).
// windowsDir ("C:\Windows") tells Windows' own DirectX DLLs from wrappers such as
// DXVK; empty means any folder named Windows. Empty when nothing points to an API.
std::wstring GraphicsApiLabel(const std::vector<std::wstring>& modules, const std::wstring& runtime, uint32_t presentApi = 0,
                              const std::wstring& windowsDir = L"");

// The registry settings that turn MPO (the hardware overlay path) off, by name: "DisableOverlays",
// "OverlayTestMode", or both; empty when neither does. Guides and tools set them against flicker.
// nullopt: the value isn't there. OverlayTestMode turns MPO off only at 5; DisableOverlays at anything but 0.
std::wstring MpoOffSetting(std::optional<uint32_t> disableOverlays, std::optional<uint32_t> overlayTestMode);

// The Analyzer's "MPO policy" value. mpoActive: Windows shows the game through MPO all the same.
std::wstring MpoPolicyText(const std::wstring& offSetting, bool mpoActive);

// The overlay "PATH" line.
std::wstring PresentationPathText(const PresentationInfo& info);

// Same rounding as Win32 MulDiv (half away from zero). Returns -1 when
// denominator is 0 or the result does not fit in an int, like MulDiv.
int MulDivRound(int number, int numerator, int denominator);

// Derives a render dimension from a present dimension and a known render scale
// in percent. Never returns less than 1.
int DeriveScaledDimension(int presentDimension, int scalePercent);

} // namespace spikebuster::core
